"""Reduce independent Linux load runs. Reject incomplete evidence before publication."""
import argparse
from collections import Counter
import json
from pathlib import Path
import statistics

from run import require


BUDGET_NS = 1_000_000_000 // 60
# Session::run retains one due step and up to three late steps. Measure
# completion gaps over the same window as work, excluding startup and drain.
MAX_TICK_GAP_NS = 4 * 1_000_000_000 // 60
MAX_OVER_PERCENT = 1
MAX_USAGE_PERCENT = 80


def read(path):
    return json.loads(path.read_text())


def fields(line):
    return dict(pair.split("=", 1) for pair in line.split() if "=" in pair)


def percentile(ordered, p):
    return ordered[(len(ordered)*p+99)//100-1]


def gap_diagnostics(samples, gaps, worst):
    # Earlier recordings have timestamps but no breakdown. Never infer
    # sleep or logging time from the residual alone.
    keys = ("output_ns", "sleep_ns", "wake_late_ns")
    if not any(key in sample for sample in samples for key in keys):
        return {}
    for sample,gap in zip(samples,gaps,strict=True):
        require(all(key in sample for key in keys), "Incomplete timing breakdown")
        require(0<=sample["wake_late_ns"]<=sample["sleep_ns"], "Invalid wake delay")
        require(min(sample["output_ns"],sample["work_ns"])>=0 and
                sample["work_ns"]+sample["output_ns"]+sample["sleep_ns"]<=gap,
                "Overlapping timing intervals")
    return {"tick_gap_"+key:samples[worst][key] for key in keys}


def fragment_counts(lines, size):
    messages = {}
    for line in lines:
        if line.startswith("fragment="):
            row = fields(line)
            offset, length = int(row["offset"]), int(row["size"])
            require(0<=offset<offset+length<=size, "Invalid fragment bounds")
            messages.setdefault(row["fragment"],set()).add((offset,length))
    require(messages, "Missing GNS fragment trace")
    counts = Counter()
    for segments in messages.values():
        end = 0
        for offset,length in sorted(segments):
            require(offset>=end, "Overlapping GNS fragments")
            if offset!=end:
                break
            end += length
        counts[len(segments) if end==size else 0] += 1
    require(sum(counts.values())>counts[0], "No complete snapshots")
    return counts


def replication_window(start, baseline, measured, players):
    # The last tick can defer its snapshot until the result commit finishes.
    require(len(measured) >= 4, "Missing replication window")
    previous = baseline["snapshot_sends"]
    mismatches = 0
    for tick, sample in enumerate(measured[:-1], start+1):
        current = sample["snapshot_sends"]
        require(current >= previous, "Snapshot counter moved backwards")
        expected = players if tick % 3 == 0 else 0
        mismatches += current - previous != expected
        previous = current
    elapsed = measured[-2]["end_ns"] - baseline["end_ns"]
    require(elapsed > 0, "Empty snapshot interval")
    sends = previous - baseline["snapshot_sends"]
    return dict(window_snapshot_sends=sends, snapshot_mismatch_ticks=mismatches,
                snapshot_hz_per_player=round(sends * 1e9 / (players * elapsed), 4))


def reduce_match(folder, manifest, receipt):
    result = read(folder/"result.json")
    players = manifest["players"]
    duration = manifest["duration"]
    require(result["matchId"] == receipt["id"], "Unconfirmed result")
    require(len(result["players"]) == players and sum(result["scores"]) > 0, "Incomplete roster or no combat")
    require(result["endReason"] == "timeLimit" and not result["remainingTicks"], "Unexpected match end")
    samples, network = {}, []
    started = finished = None
    with (folder/"server.log").open() as log:
        for line in log:
            if line.startswith("sample="):
                sample = {k:int(v) for k,v in fields(line).items()}
                key = sample.pop("sample")
                require(key not in samples, "Duplicate sample")
                samples[key] = sample
            elif line.startswith("tick="):
                network.append({k:int(v) for k,v in fields(line.partition(" driver=")[0]).items()})
            elif line.startswith("match_started_tick="):
                started = int(fields(line)["match_started_tick"])
            elif line.startswith("match_finished_tick="):
                finished = int(fields(line)["match_finished_tick"])
    require(started is not None and finished == result["finishTick"], "Missing start or finish")
    start = started + manifest["warmup"]*60
    require(finished-start == duration*60, "Wrong number of simulated ticks")
    baseline = samples[start]
    measured = [samples[i] for i in range(start+1, finished+1)]
    ends = [baseline["end_ns"]] + [s["end_ns"] for s in measured]
    gaps = [b-a for a,b in zip(ends,ends[1:])]
    require(min(gaps)>0, "Non-monotonic time")
    worst = gaps.index(max(gaps))
    delay = receipt["ack_ns"] - ends[-1]
    require(delay > 0, "Incompatible monotonic clocks")
    burst = [s["end_ns"] for s in measured if s["segments"]]
    require(sum(s["segments"] for s in measured) == 8, "Missing destruction burst")
    work = sorted(s["work_ns"] for s in measured)
    physics = sorted(s["physics_ns"] for s in measured)
    over = sum(ns>BUDGET_NS for ns in work)
    elapsed = (ends[-1]-ends[0])/1e9
    online = [r for r in network if start <= r["tick"] < finished]
    require(online and all(r["peers"] == players for r in online), "Disconnected load client")
    peers = []
    fragments = Counter()
    for seat in range(1, players+1):
        lines = (folder/f"peer-{seat}.log").read_text().splitlines()
        peer = fields(next(line for line in reversed(lines) if line.startswith("seat=")))
        if manifest.get("trace"):
            fragments.update(fragment_counts(lines,network[-1]["snapshot_bytes"]))
        require(int(peer["seat"]) == seat and int(peer["broken"]) == 8, "Missing peer confirmation")
        peers.append(peer)
    last = network[-1]
    metrics = {k:last[k] for k in ("peak_peer_tx_Bps","peak_match_tx_Bps","peak_reliable_bytes",
        "peak_reliable_age_ms","snapshot_bytes","snapshot_sends","snapshots_over_1100",
        "overruns","rejected","input_limit_disconnects","dropped","expired")}
    metrics.update(
        revision=result["revision"], scores=result["scores"], ticks=len(work), seconds=round(elapsed,4),
        simulation_hz=round(len(work)/elapsed,3), work_p95_ns=percentile(work,95),
        work_p99_ns=percentile(work,99), work_max_ns=max(work), physics_p95_ns=percentile(physics,95),
        tick_gap_p99_ns=percentile(sorted(gaps),99), tick_gap_max_ns=gaps[worst],
        tick_gap_end_tick=start+worst+1, tick_gap_work_ns=measured[worst]["work_ns"],
        gaps_over_limit=sum(ns>MAX_TICK_GAP_NS for ns in gaps),
        gaps_over_two_ticks=sum(ns*30>1_000_000_000 for ns in gaps),
        over_budget=over, over_percent=round(100*over/len(work),4),
        payload_Bps=round((measured[-1]["tx_bytes"]-baseline["tx_bytes"])/elapsed),
        min_frames=min(int(p["frames"]) for p in peers),
        max_correction_p95_m=max(float(p["correction_p95_m"]) for p in peers),
        delivery_ms=round(delay/1e6,3), burst_ms=round((max(burst)-min(burst))/1e6,3))
    metrics.update(gap_diagnostics(measured,gaps,worst))
    metrics.update(replication_window(start, baseline, measured, players))
    metrics["simulation_drift_ns"] = abs(ends[-1] - ends[0] - duration * 1_000_000_000)
    if manifest.get("trace"):
        # Every client has installed all eight changes by this point. Use
        # the first server change for a conservative upper bound.
        observed = [int(peer["observed_ns"]) for peer in peers]
        require(min(observed)>=min(burst), "Invalid observation time")
        metrics.update(snapshot_fragments=dict(sorted(fragments.items())),
                       collision_sync_upper_ms=round((max(observed)-min(burst))/1e6,3),
                       corrections=sum(int(peer["corrections"]) for peer in peers),
                       max_peer_ping_ms=max(int(peer["ping_ms"]) for peer in peers))
    return metrics, burst, ends[0], ends[-1]


def cpu_usage(samples, keys):
    def interval(a,b):
        elapsed, idle = (sum(b["cpu"][key][i]-a["cpu"][key][i] for key in keys) for i in (0,1))
        return 100*(elapsed-idle)/elapsed
    return dict(mean=round(interval(samples[0],samples[-1]),2),
                peak=round(max(interval(a,b) for a,b in zip(samples,samples[1:])),2))


def session_gates(matches, players):
    gates = dict(
        cadence=all(m["overruns"]==0 and m["tick_gap_max_ns"]<=MAX_TICK_GAP_NS for m in matches),
        tick=all(m["work_p95_ns"]<=BUDGET_NS and m["over_budget"]*100<=MAX_OVER_PERCENT*m["ticks"]
                 for m in matches),
        peers=all(not (m["expired"] or m["input_limit_disconnects"] or m["rejected"]) for m in matches))
    # The published bandwidth and snapshot budgets describe the 16-seat profile.
    # The 32-seat stress scenario uses an intentionally different wire budget.
    if players == 16:
        gates["network"] = all(
            m["peak_peer_tx_Bps"]<=20480 and m["peak_match_tx_Bps"]<=327680
            and m["snapshot_bytes"]<=1100 and m["snapshots_over_1100"]==0
            and m["peak_reliable_bytes"]<=4096 and m["peak_reliable_age_ms"]<=500
            for m in matches)
    return gates


def scenario(folder):
    manifest = read(folder/"run.json")
    receipts = read(folder/"receipts.json")
    require(len(receipts)==manifest["matches"]==len({r["id"] for r in receipts}), "Missing or repeated receipt")
    rows = [reduce_match(folder/str(i), manifest, r) for i,r in enumerate(receipts)]
    matches, bursts, starts, ends = zip(*rows)
    all_bursts = [t for burst in bursts for t in burst]
    spread = max(all_bursts)-min(all_bursts)
    resources = [json.loads(line) for line in (folder/"resources.jsonl").read_text().splitlines()]
    samples = [s for s in resources if max(starts)<=s["ns"]<=min(ends)]
    require(len(samples) >= manifest["duration"]*0.9, "Sparse host samples")
    begin, end = samples[0], samples[-1]
    seconds = (end["ns"]-begin["ns"])/1e9
    for i,match in enumerate(matches):
        ticks = end["servers"][i][0]-begin["servers"][i][0]
        match["cpu_core_percent"] = round(100*ticks/(manifest["clk_tck"]*seconds),2)
        match["rss_peak_kib"] = max(s["servers"][i][1] for s in samples)
    host = dict(cpu_percent=cpu_usage(samples,["cpu"]),
                server_set_percent=cpu_usage(samples,[f"cpu{i}" for i in manifest["server_cpus"]]),
                memory_peak_percent=round(100*max(1-free/total for total,free in (s["memory"] for s in samples)),2),
                servers_rss_peak_kib=max(sum(rss for _,rss in s["servers"]) for s in samples),
                payload_Bps=sum(match["payload_Bps"] for match in matches))
    gates = dict(
        full_duration=manifest["warmup"]==60 and manifest["duration"]==300,
        simulation=all(m["simulation_drift_ns"] <= MAX_TICK_GAP_NS for m in matches),
        snapshots=all(m["snapshot_mismatch_ticks"] == 0 for m in matches),
        synchronized=spread<=1_000_000_000,
        headroom=max(host["cpu_percent"]["peak"],host["server_set_percent"]["peak"],
                     host["memory_peak_percent"])<=MAX_USAGE_PERCENT,
        **session_gates(matches,manifest["players"]))
    if manifest.get("trace"):
        gates["collision_sync"] = all(m["collision_sync_upper_ms"]<=500 for m in matches)
    return dict(manifest=manifest, host=host, sessions=matches, max_tick_gap_ns=MAX_TICK_GAP_NS,
                burst_spread_ms=round(spread/1e6,3),
                gates=gates, passed=all(gates.values()))


def matrix(paths):
    runs = [scenario(path) for path in paths]
    runs.sort(key=lambda r:(r["manifest"]["players"],r["manifest"]["matches"]))
    require([(r["manifest"]["players"],r["manifest"]["matches"]) for r in runs]
            ==[(16,1),(16,2),(16,4),(32,1)], "Expected matrix 1/2/4 x 16 and 1 x 32")
    for key in ("revision","cpu","os","cpus","server_cpus","memory_kib"):
        require(all(r["manifest"][key]==runs[0]["manifest"][key] for r in runs), f"Inconsistent {key}")
    for key in ("impaired","trace"):
        require(len({r["manifest"].get(key,False) for r in runs})==1, f"Mixed {key} profiles")
    baseline = statistics.mean(m["work_p95_ns"] for m in runs[0]["sessions"])
    limit = 0
    for run in runs[:3]:
        require(run["manifest"]["hashes"]==runs[0]["manifest"]["hashes"], "Mismatched binaries or content")
        run["mean_p95_ratio"] = round(statistics.mean(m["work_p95_ns"] for m in run["sessions"])/baseline,3)
        if run["passed"] and run["manifest"]["matches"] == max(1,limit*2):
            limit = run["manifest"]["matches"]
    return dict(tick_budget_ns=BUDGET_NS, max_over_percent=MAX_OVER_PERCENT, max_usage_percent=MAX_USAGE_PERCENT,
                local_limit_16=limit, runs=runs)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("paths", nargs="+", type=Path)
    paths = parser.parse_args().paths
    result = scenario(paths[0]) if len(paths)==1 else matrix(paths)
    print(json.dumps(result,indent=2,allow_nan=False))
    raise SystemExit(0 if all(r["passed"] for r in result.get("runs",[result])) else 1)

"""Local Linux load generator. Run in an empty, private directory per scenario."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import socket
import sqlite3
import subprocess as sp
import time
from concurrent.futures import ThreadPoolExecutor
from contextlib import closing, contextmanager


def client_environment():
    # Only the receiver talks to PostgreSQL. The remaining processes must
    # never inherit database connection parameters or credentials.
    return {k:v for k,v in os.environ.items() if not k.startswith("PG")}


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def digest(file):
    with file.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def cpu_snapshot():
    rows = Path("/proc/stat").read_text().splitlines()
    result = {}
    for row in rows:
        if not row.startswith("cpu"):
            break
        cpu, *values = row.split()
        counters = list(map(int, values[:8]))
        result[cpu] = (sum(counters), counters[3] + counters[4])
    return result


def memory():
    fields = {row.split(":")[0]: int(row.split()[1]) for row in Path("/proc/meminfo").read_text().splitlines()}
    return [fields["MemTotal"], fields["MemAvailable"]]


def usage(pid):
    fields = Path(f"/proc/{pid}/stat").read_text().rsplit(")", 1)[1].split()
    return [int(fields[11]) + int(fields[12]), int(fields[21]) * os.sysconf("SC_PAGE_SIZE") // 1024]


@contextmanager
def processes():
    children = []

    def launch(log, command, mask, *, receiver=False, **env):
        base = os.environ if receiver else client_environment()
        with log.open("xb") as out:
            child = sp.Popen(["taskset", "-c", ",".join(map(str,mask)), *command],
                             stdout=out, stderr=sp.STDOUT, env={**base, **env})
        children.append(child)
        return child

    try:
        yield launch
    finally:
        for process in children:
            if process.poll() is None:
                process.terminate()
        for process in children:
            try:
                process.wait(timeout=5)
            except sp.TimeoutExpired:
                process.kill()
                process.wait()


def wait_for(process, log, marker, timeout=15):
    deadline = time.monotonic() + timeout
    while marker not in log.read_text():
        require(process.poll() is None, f"Process exited. Inspect {log}")
        require(time.monotonic() < deadline, f"Missing {marker} in {log}")
        time.sleep(0.02)


def free_port():
    with socket.socket() as sock:
        sock.bind(("127.0.0.1",0))
        return sock.getsockname()[1]


def deliver(args, queue, port):
    with closing(sqlite3.connect(queue,timeout=2)) as db:
        rows = db.execute("SELECT payload FROM pending").fetchall()
        require(len(rows) == 1, "Missing durable match result")
        record = json.loads(rows[0][0])
        queue.with_suffix(".json").write_text(json.dumps(record))
    result = sp.run([args.sender, queue, f"https://localhost:{port}", args.certs/"ca.pem",
                     args.certs/"client.pem", args.certs/"client.key"], timeout=65, stdout=sp.PIPE, check=True,
                    env=client_environment())
    acknowledged = time.monotonic_ns()
    require(b"results_acknowledged=1" in result.stdout, "No backend receipt")
    return {"id":record["matchId"], "ack_ns":acknowledged}


def run(args):
    count, players = args.matches, args.players
    cpus = sorted(os.sched_getaffinity(0))
    cores = cpus[:4]
    rest = cpus[4:]
    require(len(rest) >= 1, "Provide four server CPUs plus load generator CPUs")
    server, client = args.bin/"kinetik-game-server", args.bin/"kinetik-load-client"
    require(len(json.loads((args.map/"lineup.json").read_text())["vehicles"]) == players, "Wrong depot map")
    span = args.warmup + args.duration
    manifest = dict(revision=args.revision, os=platform.platform(), cpu=next(row.split(":",1)[1].strip()
                    for row in Path("/proc/cpuinfo").read_text().splitlines() if row.startswith("model name")),
                    cpus=cpus, server_cpus=cores, clk_tck=os.sysconf("SC_CLK_TCK"), memory_kib=memory()[0],
                    matches=count, players=players, warmup=args.warmup, duration=args.duration, impaired=args.impaired,
                    trace=args.trace or args.impaired,
                    hashes={path.name:digest(path) for path in [server, client, args.sender, args.receiver,
                    args.map/"windows-client.kpak", args.map/"linux-server.kpak", args.map/"lineup.json"]})
    require(not any(Path.cwd().iterdir()), "Use an empty directory for each run")
    Path("run.json").write_text(json.dumps(manifest,indent=2))
    port = free_port()
    with processes() as launch, ThreadPoolExecutor(max_workers=count) as executor:
        receiver = launch(Path("receiver.log"), [args.receiver,"127.0.0.1", str(port), args.certs/"ca.pem",
                          args.certs/"server.pem", args.certs/"server.key"], rest, receiver=True)
        wait_for(receiver, Path("receiver.log"), "listening_https=")
        servers, clients, logs, queues, endpoints = [], [], [], [], []
        for index in range(count):
            folder = Path(str(index))
            folder.mkdir()
            logs.append(folder/"server.log")
            queues.append(folder/"result.sqlite")
            endpoints.append(f"127.0.0.1:{args.port+index}")
            servers.append(launch(logs[index], [server,"--map",args.map/"linux-server.kpak","--lineup",
                args.map/"lineup.json","--listen-test",endpoints[index],"--result-db",queues[index],
                "--tdm",f"{span},1000,2"],cores,KINETIK_TICK_SAMPLES="1"))
        for server_process, log in zip(servers, logs):
            wait_for(server_process,log,"listening_udp=")
        profile = ["impaired"] if args.impaired else ["trace"] if args.trace else []
        for seat in range(1,players+1):
            for index, endpoint in enumerate(endpoints):
                clients.append(launch(Path(str(index))/f"peer-{seat}.log",
                                      [client,args.map,endpoint,str(seat),"start",*profile],rest))
        for server_process, log in zip(servers, logs):
            wait_for(server_process,log,"match_started_tick=",timeout=30)
        print(f"Started {count} x {players}, warmup {args.warmup}s",flush=True)
        now = time.monotonic()
        barrier, deadline = now+args.warmup, now+span+30
        delivered = {}
        readers = [log.open() for log in logs]
        pending = [""]*count
        try:
            with Path("resources.jsonl").open("x") as resources:
                next_poll = 0
                while len(delivered)<count:
                    now = time.monotonic()
                    require(now < deadline, "Simulation timeout")
                    if now>=barrier and not Path("start").exists():
                        Path("start").touch()
                        print("Barrier published",flush=True)
                    for index, reader in enumerate(readers):
                        if index in delivered:
                            continue
                        require(servers[index].poll() is None, f"Server {index} exited")
                        lines = (pending[index]+reader.read()).split("\n")
                        pending[index] = lines.pop()
                        for line in lines:
                            if line.startswith("match_finished_tick="):
                                # The commit is asynchronous and finish_tick may precede the log.
                                delivered[index] = executor.submit(deliver,args,queues[index],port)
                    if now>=next_poll:
                        snap = dict(ns=time.monotonic_ns(),cpu=cpu_snapshot(),memory=memory(),
                                    servers=[usage(proc.pid) for proc in servers])
                        resources.write(json.dumps(snap)+"\n")
                        resources.flush()
                        next_poll = now+1
                    for process in clients:
                        require(process.poll() in (None,0), f"Client {process.pid} failed, see peer logs")
                    time.sleep(0.01)
        finally:
            for reader in readers:
                reader.close()
        for process in clients:
            require(process.wait(timeout=5)==0, "Client failed at final state")
        Path("receipts.json").write_text(json.dumps([delivered[i].result() for i in range(count)],indent=2))


if __name__=="__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("bin","map","sender","receiver","certs"):
        parser.add_argument("--"+name, type=lambda path:Path(path).resolve(strict=True), required=True)
    parser.add_argument("--revision",required=True)
    parser.add_argument("--players",type=int,choices=(16,32),required=True)
    parser.add_argument("--matches",type=int,choices=(1,2,4),required=True)
    parser.add_argument("--port",type=int,default=29510)
    parser.add_argument("--warmup",type=int,default=60)
    parser.add_argument("--duration",type=int,default=300)
    parser.add_argument("--impaired",action="store_true",help="Apply the §42 GNS test profile to all load clients")
    parser.add_argument("--trace",action="store_true",help="Record GNS snapshot fragment ranges")
    args = parser.parse_args()
    require(1024<=args.port<=65532 and 2<=args.warmup<=60 and 10<=args.duration<=300,"Invalid scenario")
    os.umask(0o077)
    run(args)

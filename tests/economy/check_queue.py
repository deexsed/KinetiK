"""Check matchmaking across API and operator processes, using a disposable database."""
import json
from http.client import HTTPSConnection
import ssl
from pathlib import Path
import secrets
import subprocess
import tempfile
import sys
import os
import time
from concurrent.futures import ThreadPoolExecutor
from check_match import check, invoke, service, port

def race_endpoint(backend, config, source_match):
    # An uncommitted lease is invisible to the early endpoint check. Commit
    # only once PostgreSQL confirms the second INSERT is waiting on this one.
    endpoint = "127.0.0.1:29733"
    with ThreadPoolExecutor(1) as pool, subprocess.Popen(
        ["psql","-XqAtw","-v","ON_ERROR_STOP=1","-v","source="+source_match,"-v","endpoint="+endpoint],
        text=True, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as db:
        def sql(command):
            db.stdin.write(command+"\n")
            db.stdin.flush()
            return db.stdout.readline().strip()

        lease = sql("BEGIN; INSERT INTO economy.instances(match_id,endpoint,arena,revision,protocol,lineup) "
                    "SELECT gen_random_uuid(),:'endpoint',arena,revision,protocol,lineup "
                    "FROM economy.instances WHERE match_id=:'source' RETURNING match_id;")
        check(lease, "Missing lease fixture")
        pending = pool.submit(invoke,backend,"--allocate",body={**config,"endpoint":endpoint})
        deadline = time.monotonic()+5
        while sql("SELECT EXISTS(SELECT 1 FROM pg_locks WHERE NOT granted AND "
                  "pg_backend_pid()=ANY(pg_blocking_pids(pid)));") != "t":
            check(not pending.done() and time.monotonic()<deadline,"Endpoint conflict was not exercised")
            time.sleep(0.01)
        try:
            check(sql("COMMIT; SELECT 1;")=="1","Lease commit failed")
            check(pending.result()=={"state":"waiting"},"Concurrent endpoint claim failed")
        finally:
            invoke(backend,"--instance",body={"matchId":lease,"state":"closed"})

def test(root, backend, client, certs, arena, api):
    listen = port()
    def request(user, action, body, accepted=True):
        return invoke(client, f"https://localhost:{listen}", certs/"ca.pem", action, root/user,
                      body=body, accepted=accepted)

    with service(root/"public.log", "listening_accounts", backend, "127.0.0.1", str(listen), "--accounts",
                 certs/"server.pem", certs/"server.key", user=api):
        for user in ("one", "two", "other", "four"):
            response = invoke(client, f"https://localhost:{listen}", certs/"ca.pem", "signup",
                              body={"nickname":"Игрок"+secrets.token_hex(5),"password":secrets.token_hex(20)})
            (root/user).write_text(response["token"])
        metadata = json.loads((arena/"map.json").read_text(encoding="utf-8"))
        group = {"map":metadata["id"],"revision":metadata["revision"],"protocol":8}
        config = {**group,"endpoint":"127.0.0.1:29732",
                  "lineup":json.loads((arena/"lineup.json").read_text(encoding="utf-8"))}
        check(len(config["lineup"]["vehicles"])==2,"Test requires the two-player build")
        def join(user, pool):
            return {"ticketId":request(user,"join",pool)["ticketId"]}
        def allocate():
            return invoke(backend,"--allocate",body=config)
        def state(user, key):
            return request(user,"poll",key)["state"]

        for incompatible in (7, 9, 0xf8):
            request("one","join",{**group,"protocol":incompatible},False)
            invoke(backend,"--allocate",body={**config,"protocol":incompatible},accepted=False)
        request("one","join",{**group,"seat":1},False)
        first = join("one",group)
        stale = join("two",{**group,"revision":"0"*64})
        check(allocate()=={"state":"waiting"} and state("one",first)=="queued","Revision mismatch")
        check(state("other",first)=="expired","Cross-account ticket disclosure")
        check(not request("other","cancel",first)["ok"],"Unauthorized cancellation")
        check(request("two","cancel",stale)["ok"] and state("two",stale)=="expired","Cancel failed")
        second = join("two",group)
        # A concurrent heartbeat must not stop the slot or consume half a lobby.
        with subprocess.Popen(["psql","-XqAtw","-v","ON_ERROR_STOP=1","-v","ticket="+first["ticketId"]], text=True,
                              stdin=subprocess.PIPE, stdout=subprocess.PIPE) as db:
            try:
                db.stdin.write("BEGIN; SELECT 1 FROM economy.tickets WHERE ticket_id=:'ticket' FOR UPDATE;\n")
                db.stdin.flush()
                check(db.stdout.readline().strip()=="1","Missing queue ticket")
                check(allocate()=={"state":"waiting"},"Busy seat was assigned")
            finally:
                db.stdin.close()
                db.wait(timeout=5)
        with ThreadPoolExecutor(2) as pool:
            results = list(pool.map(lambda _:allocate(),range(2)))
        claimed = [r for r in results if "admission" in r]
        check(len(claimed)==1 and {"state":"waiting"} in results,
              f"Expected one claim and one waiter, got {len(claimed)} claims")
        match_id = claimed[0]["admission"]["matchId"]
        try:
            check(not request("one","cancel",first)["ok"],"Assigned seat was cancelled")
            check(state("one",first)=="starting","Unready endpoint disclosed")
            invoke(backend,"--instance",body={"matchId":match_id,"state":"ready"})
            for index,(user,key) in enumerate((("one",first),("two",second)),1):
                result=request(user,"poll",key)
                check(result["state"]=="ready" and result["endpoint"]==config["endpoint"] and
                      result["protocol"]==group["protocol"] and result["seat"]==index and
                      result["lineup"]==claimed[0]["lineup"] and
                      "secret" not in json.dumps(result),"Invalid assignment")
            report={"matchId":match_id,"kind":"frames","frames":4000,"p95Us":14500,"code":0}
            request("one","report",{**report,"frames":-1},False)
            request("one","report",{**report,"path":"private"},False)
            inserted={"accepted":True,"acknowledged":True}
            duplicate={"accepted":False,"acknowledged":True}
            rejected={"accepted":False,"acknowledged":False}
            request("one","report",{**report,"code":1},False)
            request("one","report",{**report,"frames":0},False)
            check(request("other","report",report)==rejected,"Unrelated account acknowledged")
            check(request("one","report",report)==inserted,"Metrics missing")
            check(request("one","report",report)==duplicate,"Duplicate metrics")
            disconnect={**report,"kind":"disconnect","frames":0,"p95Us":0}
            request("two","report",{**disconnect,"code":1},False)
            check(request("two","report",disconnect)==inserted,"Early disconnect missing")
            check(request("two","report",{**report,"kind":"disconnect"})==duplicate,"Duplicate disconnect")
            crash={**report,"kind":"crash","code":0xC0000005,"frames":0,"p95Us":0}
            request("one","report",crash,False)
            request("one","report",{**report,"seat":1},False)
            for bad_seat in (0,-1,4097,2**32+1,1.5,"1",True):
                request("one","report",{**crash,"seat":bad_seat},False)
            crash["seat"]=1
            request("one","report",{**crash,"code":2**32},False)
            request("one","report",{**crash,"dump":"private"},False)
            request("one","report",{**crash,"frames":1},False)
            request("one","report",{**crash,"p95Us":1},False)
            check(request("other","report",crash)==rejected,"Unrelated crash acknowledged")
            check(request("two","report",crash)==rejected,"Crash attributed to another participant")
            with ThreadPoolExecutor(2) as pool:
                replies=list(pool.map(lambda _:request("one","report",crash),range(2)))
            check(inserted in replies and duplicate in replies,"Concurrent crash delivery")
            check(request("one","report",crash)==duplicate,"Lost acknowledgement did not recover")
            request("one","join",group,False)
            tls=ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
            tls.load_verify_locations(cafile=certs/"ca.pem")
            connection=HTTPSConnection("localhost",listen,timeout=5,context=tls)
            try:
                connection.request("POST","/v1/join",json.dumps(group),
                                   {"Content-Type":"application/json",
                                    "Authorization":"Bearer "+(root/"one").read_text(encoding="ascii")})
                reply=connection.getresponse()
                check(reply.status==409 and json.loads(reply.read())=={"ok":False},
                      "An active assignment must not invalidate the account")
            finally:
                connection.close()
            check(state("one",first)=="ready","Second search invalidated active ticket")
            # A restarted slot may still have a live lease from its previous match.
            waiting = [("other",join("other",group)), ("four",join("four",group))]
            check(allocate()=={"state":"waiting"},"Occupied endpoint accepted a second match")
            race_endpoint(backend,config,match_id)
            check(all(state(user,key)=="queued" for user,key in waiting),"Busy endpoint consumed tickets")
            check(state("one",first)=="ready","Busy endpoint lost its existing assignment")
        finally:
            invoke(backend,"--instance",body={"matchId":match_id,"state":"closed"})
        replacement = allocate()["admission"]["matchId"]
        try:
            check(replacement!=match_id and all(state(user,key)=="starting" for user,key in waiting),
                  "Released endpoint did not accept the waiting players")
        finally:
            invoke(backend,"--instance",body={"matchId":replacement,"state":"closed"})
        check(state("one",first)=="expired","Closed assignment was returned")
        check(request("one","report",crash)==duplicate,"Crash retry after drain")
        check(request("two","report",crash)==rejected,"Wrong seat acknowledged after drain")
        check(request("two","report",{**crash,"seat":2})==inserted,"Delayed crash after drain")
        check(request("two","report",crash)==rejected,"Wrong seat acknowledged after own crash")
        again=join("one",group)
        check(state("one",again)=="queued" and request("one","cancel",again)["ok"],
              "Cannot requeue after server drain")
        print("Pool isolation, cancellation, concurrent claim, readiness, report ownership and draining passed")

if __name__=="__main__":
    os.umask(0o077)
    with tempfile.TemporaryDirectory(dir=Path.cwd()) as tmp:
        test(Path(tmp), *map(Path,sys.argv[1:5]),sys.argv[5])

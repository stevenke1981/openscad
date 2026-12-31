"""No port discovery or attached equipment required."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

app = sys.argv[1]
env = dict(os.environ, RESCUE_PYTHON=sys.executable, QT_QPA_PLATFORM="offscreen")
with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)

    def cli(action, obj=None, fail=False, flags=()):
        p = subprocess.run([app, action, json.dumps(obj or {}), *flags], env=env, cwd=root, capture_output=True)
        assert p.returncode == (2 if fail else 0), (p.stderr, p.stdout, p.returncode)
        return json.loads(p.stdout)

    assert cli("doctor")["ok"]
    assert cli("plan", {"target": "nor", "volts":"1.80"})["ok"]
    cli("backup", {"target":"nor"}, True)
    cli("plan", {"target":"esp32","volts":"1.80"}, True)
    cli("backup", {"directory":"../unsafe"}, True)
    cli("ports",fail=True)
    receipt=cli("backup")["result"]
    assert receipt["target"]=="demo-revc"
    cli("backup",fail=True)
    data=bytes(range(255,-1,-1))*32
    (root/"new.bin").write_bytes(data)
    job=dict(directory="write1", image="new.bin", id="demo-revc", original=receipt["original"],
             sha256=hashlib.sha256(data).hexdigest())
    cli("program",job,True)
    cli("program",{**job,"original":"0"*64,"directory":"bad"},True,["--allow-write"])
    assert cli("program",job,False,["--allow-write"])["result"]["verified"]==job["sha256"]
    assert (root/"write1"/"readback.bin").read_bytes()==data
    assert len(cli("history")["history"])==2
    cli("verify",dict(directory="check",image="backup-01/original.bin"))
    for mode in (["--mcp"],["--gui","--mcp"]):
        def rpc(i,method,**kw):
            return json.dumps(dict(jsonrpc="2.0",id=i,method=method,params=kw))
        lines=[rpc(1,"initialize"),'{"jsonrpc":"2.0","method":"notifications/initialized"}',
               rpc(2,"tools/list"),rpc(3,"tools/call",name="rescue_set",arguments={"directory":"sync"}),
               rpc(4,"tools/call",name="rescue_status"),rpc(5,"tools/call",name="unknown"),'not json']
        p=subprocess.run([app,*mode],cwd=root,input=("\n".join(lines)+"\n").encode(),capture_output=True,env=env,timeout=10)
        replies=[json.loads(l) for l in p.stdout.splitlines()]
        assert p.returncode==0 and len(replies)==7,(replies,p.stderr)
        assert len(replies[1]["result"]["tools"])==11
        assert replies[2]["method"]=="notifications/message"
        assert json.loads(replies[4]["result"]["content"][0]["text"])["settings"]["directory"]=="sync"
        assert replies[5]["error"]["code"]==-32602 and replies[6]["error"]["code"]==-32700
    subprocess.run([app,"--gui","--test-ui"],cwd=root,env=env,check=True,timeout=12)
    assert (root/"control.png").stat().st_size>5000
    print("PASS host round trip, write gates, CLI, MCP, GUI sync, offline operations")

#!/usr/bin/env python3
"""Host helper for the real A4000: deploy to PI0: and drive tfpi-mcp over SSH.

Works when the `amiga` MCP server is disconnected; every call goes through
`ssh mirek@raspberrypi.local tfpi-mcp call <tool> '<json>'`.

  amiga.py deploy <local-dir> <share-subdir>   copy a tree to PI0:<subdir>
  amiga.py run "<AmigaDOS command>" [-t SEC]   run, print output, exit rc
  amiga.py serial [--tail N]                   tail of the serial log
  amiga.py mem <addr> <len> [-w 1|2|4]         memory read (force)
  amiga.py status | agent-start [--readonly] | agent-stop | reboot
  amiga.py call <tool> '<json>'                raw tool call
"""
import argparse
import json
import shlex
import subprocess
import sys

PI = "mirek@raspberrypi.local"
SHARE = "/home/mirek/a314shared"
SSH = ["ssh", "-o", "BatchMode=yes", "-o", "ConnectTimeout=8", PI]


def call(tool, args=None, timeout=120):
    cmd = SSH + ["tfpi-mcp call %s %s" % (tool, shlex.quote(json.dumps(args or {})))]
    r = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout)
    out = r.stdout.strip()
    try:
        return json.loads(out)
    except ValueError:
        return {"error": (out + r.stderr).strip()}


def deploy(local, subdir):
    dest = "%s/%s" % (SHARE, subdir.strip("/"))
    subprocess.run(SSH + ["mkdir -p %s" % shlex.quote(dest)], check=True)
    subprocess.run(["scp", "-q", "-r", "-o", "BatchMode=yes"] +
                   ["%s/%s" % (local.rstrip("/"), "."), "%s:%s/" % (PI, dest)],
                   check=True)
    # sync: the Pi shares the Amiga's power socket; a hard power cycle right
    # after a deploy otherwise loses the new files from the SD write cache
    subprocess.run(SSH + ["chmod -R a+rwX %s && sync" % shlex.quote(dest)], check=True)
    print("deployed %s -> PI0:%s" % (local, subdir))


def main():
    p = argparse.ArgumentParser()
    sub = p.add_subparsers(dest="cmd", required=True)
    d = sub.add_parser("deploy"); d.add_argument("local"); d.add_argument("subdir")
    r = sub.add_parser("run"); r.add_argument("command"); r.add_argument("-t", type=float, default=60)
    s = sub.add_parser("serial"); s.add_argument("--tail", type=int, default=4000)
    m = sub.add_parser("mem"); m.add_argument("addr"); m.add_argument("length", type=int)
    m.add_argument("-w", type=int, default=4)
    sub.add_parser("status")
    a = sub.add_parser("agent-start"); a.add_argument("--readonly", action="store_true")
    sub.add_parser("agent-stop")
    sub.add_parser("reboot")
    c = sub.add_parser("call"); c.add_argument("tool"); c.add_argument("json", nargs="?", default="{}")
    o = p.parse_args()

    if o.cmd == "deploy":
        deploy(o.local, o.subdir)
        return 0
    if o.cmd == "run":
        res = call("amiga_run", {"command": o.command, "timeout": o.t}, timeout=o.t + 60)
        sys.stdout.write(res.get("output", "") or "")
        if "error" in res:
            print(res["error"])
            return 20
        rc = res.get("rc", res.get("return_code", 0)) or 0
        print("[rc=%s via=%s]" % (rc, res.get("via")))
        return min(int(rc), 255)
    if o.cmd == "serial":
        res = call("serial_read", {"tail": o.tail})
        sys.stdout.write(res.get("text", json.dumps(res)))
        return 0
    if o.cmd == "mem":
        res = call("mem_read", {"address": o.addr, "length": o.length, "width": o.w, "force": True})
        print(res.get("hex", json.dumps(res)))
        return 0
    if o.cmd == "status":
        print(json.dumps(call("amiga_status"), indent=1))
        return 0
    if o.cmd == "agent-start":
        print(json.dumps(call("agent_start", {"readonly": o.readonly, "wait": 25}), indent=1))
        return 0
    if o.cmd == "agent-stop":
        print(json.dumps(call("agent_stop"), indent=1))
        return 0
    if o.cmd == "reboot":
        print(json.dumps(call("amiga_reboot", {"confirm": True}), indent=1))
        return 0
    if o.cmd == "call":
        print(json.dumps(call(o.tool, json.loads(o.json)), indent=1))
        return 0
    return 1


if __name__ == "__main__":
    sys.exit(main())

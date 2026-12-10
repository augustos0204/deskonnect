#!/usr/bin/env python3
"""Local Docker experiment. Uses an isolated bridge, shared VM clock and disposable SRTP keys."""
import argparse
from contextlib import ExitStack
import json
import math
from pathlib import Path
import os
import shutil
import subprocess
import tempfile
import time
import uuid

here = Path(__file__).resolve().parent
root = here.parents[2]
baseline = "398a400135f17e8b9d9a7ea10a4d56ab4489446e"
image = "deskonnect-audio-comparison"

def cmd(*args, **kwargs):
    return subprocess.run(list(map(str, args)), check=True, **kwargs)

def capture(*args):
    return subprocess.check_output(list(map(str, args)), text=True).strip()

def percentile(values, fraction):
    return round(sorted(values)[math.ceil(len(values)*fraction)-1], 2) if values else None

def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--seconds", type=int, default=10)
    ap.add_argument("--repeats", type=int, default=3)
    ap.add_argument("--output", type=Path, required=True)
    ap.add_argument("--production", action="store_true", help="exercise negotiated SRTP and UDP-only interruption")
    ap.add_argument("--repair-comparison", action="store_true", help="drop every 32nd UDP audio block with repair off/on")
    opts = ap.parse_args()
    if opts.repair_comparison: opts.production = True
    if not 6 <= opts.seconds <= 300 or opts.repeats < 1:
        ap.error("use 6..300 seconds per trial and at least one repetition")
    cmd("docker", "build", "-q", "-t", image, here)
    results = []
    with tempfile.TemporaryDirectory() as tmp, ExitStack() as cleanup:
        work = Path(tmp)
        for variant in ["A","B"]:
            src = work/variant
            src.mkdir()
            names = ["AudioLink.cpp","AudioLink.h","PcmQueue.h"]
            if variant == "B": names += ["SrtpMedia.h","SrtpMedia.cpp"]
            for name in names:
                path = Path("tauri-ui/native/audio")/name
                if variant == "A" and name != "PcmQueue.h":
                    (src/name).write_bytes(subprocess.check_output(["git","show",f"{baseline}:{path}"],cwd=root))
                else:
                    shutil.copy(root/path, src/name)
        net = "dk-audio-" + uuid.uuid4().hex[:10]
        cmd("docker","network","create",net)
        cleanup.callback(subprocess.run, ["docker","network","rm",net])
        nodes = []
        for role in ["listener","sender"]:
            node = net+"-"+role
            cmd("docker","run","-d","--name",node,"--cap-add","NET_ADMIN","--network",net,
                "-v",f"{work}:/work","-v",f"{here}:/test:ro",image,"sleep","infinity")
            cleanup.callback(subprocess.run, ["docker","rm","-f",node])
            nodes.append(node)
        sink, sender = nodes
        ip = capture("docker","inspect","-f","{{range .NetworkSettings.Networks}}{{.IPAddress}}{{end}}",sink)
        cmd("docker","exec",sink,"sh","-ec", """
          for v in A B; do extra=""; if [ "$v" = B ]; then extra="-DDK_PRODUCTION /work/B/SrtpMedia.cpp"; fi; g++ -std=c++20 -O2 -I/work/$v /test/bench.cpp /work/$v/AudioLink.cpp $extra $(pkg-config --cflags --libs Qt6Network libsrtp2) -o /work/bench$v; done
          openssl req -x509 -newkey rsa:2048 -nodes -days 1 -subj /CN=test -keyout /work/key -out /work/cert 2>/dev/null
          cat /work/key /work/cert > /work/tls.pem""")
        profiles = {"clean": [], "jitter-loss":["delay","5ms","2ms","loss","1%"], "outage":["delay","2ms"]}
        if opts.production: profiles.update({"udp-outage": [], "legacy-sender": [], "legacy-receiver": []})
        if opts.repair_comparison: profiles = {"repair-off": [], "repair-on": []}
        for repeat in range(opts.repeats):
            for profile,args in profiles.items():
                for offset in range(1 if opts.production else 3):
                    variant = "D" if opts.production else "ABC"[(repeat+offset)%3]
                    trial = f"{profile}-{repeat}-{variant}"
                    folder = work/trial
                    folder.mkdir()
                    (folder/"key.bin").write_bytes(os.urandom(30))
                    shutil.copy(work/"tls.pem",folder/"tls.pem")
                    def shape(config):
                        cmd("docker","exec",sender,"tc","qdisc","replace","dev","eth0","root","netem",
                            *(config or ["delay","0ms"]), "seed",str(101+repeat))
                    shape(args)
                    if opts.repair_comparison:
                        cmd("docker","exec",sender,"tc","qdisc","add","dev","eth0","clsact")
                        # IPv4 (20 bytes), UDP (8 bytes), RTP sequence at offset 2.
                        cmd("docker","exec",sender,"tc","filter","add","dev","eth0","egress","protocol","ip",
                            "u32","match","ip","protocol","17","0xff","match","u16","0x0010","0x001f","at","30","action","drop")
                    def start(node, role):
                        old_peer = (profile,role) in {("legacy-sender","send"),("legacy-receiver","receive")}
                        binary = "A" if variant == "A" or old_peer else "B"
                        return subprocess.Popen(["docker","exec","-e","WORK=/work/"+trial,"-e",f"SECONDS_RUN={opts.seconds}",
                            "-e","BENCH_PROFILE="+profile,node,"/work/bench"+binary,variant,role,ip])
                    receiver = start(sink,"receive")
                    start_time = time.monotonic()
                    while variant != "C" and not (folder/"ticket").exists():
                        if receiver.poll() is not None or time.monotonic()-start_time > 5:
                            raise RuntimeError("listener did not start")
                        time.sleep(.02)
                    if variant=="C": time.sleep(.25)
                    source = start(sender,"send")
                    restored = None
                    if profile == "udp-outage":
                        time.sleep(2)
                        cmd("docker","exec",sender,"tc","qdisc","add","dev","eth0","clsact")
                        cmd("docker","exec",sender,"tc","filter","add","dev","eth0","egress","protocol","ip",
                            "u32","match","ip","protocol","17","0xff","action","drop")
                        time.sleep(2)
                        cmd("docker","exec",sender,"tc","qdisc","del","dev","eth0","clsact")
                    if profile=="outage":
                        time.sleep(3)
                        shape(["loss","100%"])
                        time.sleep(.3)
                        restored = int(capture("docker","exec",sender,"sh","-ec",
                            "tc qdisc replace dev eth0 root netem delay 2ms; python3 -c 'import time; print(time.monotonic_ns())'"))
                    r = receiver.wait(timeout=opts.seconds+15)
                    (folder/"done").touch()
                    source.wait(timeout=5)
                    obs = folder/"observations"
                    rows = [line.split() for line in obs.read_text().splitlines()] if obs.exists() else []
                    latency = [float(row[1]) for row in rows]
                    gaps = [(int(b[2])-int(a[2]))/1e6 for a,b in zip(rows, rows[1:])]
                    fresh = [int(row[2]) for row in rows if restored is not None and
                             int(row[2])-float(row[1])*1e6 >= restored]
                    serials = [-1, *(int(row[0]) for row in rows), opts.seconds*200]
                    result = dict(profile=profile,repeat=repeat,variant=variant,receiverExit=r,
                                  received=len(rows),expected=opts.seconds*200,
                                  lateOver50Ms=sum(v>50 for v in latency),
                                  longestMissingMs=5*max(b-a-1 for a,b in zip(serials,serials[1:])),
                                  recoveryMs=round((fresh[0]-restored)/1e6,2) if fresh else None,
                                  p50Ms=percentile(latency,.5),p95Ms=percentile(latency,.95),
                                  p99Ms=percentile(latency,.99),maxGapMs=round(max(gaps,default=0),2))
                    if opts.production:
                        trace = (folder/("path-receive" if profile == "legacy-sender" else "path-send")).read_text().splitlines()
                        result["paths"] = [p for i,p in enumerate(trace) if not i or trace[i-1] != p]
                        legacy = profile.startswith("legacy-")
                        correct = (set(trace) == {"TLS/TCP"} and len(rows) > 0) if legacy else "SRTP/UDP" in trace
                        if not correct or r or (profile == "udp-outage" and
                            "SRTP/UDP TLS/TCP SRTP/UDP" not in " ".join(result["paths"])):
                            raise RuntimeError(f"unexpected transport: {result}")
                    if opts.repair_comparison:
                        cmd("docker","exec",sender,"tc","qdisc","del","dev","eth0","clsact")
                        for role in ["send","receive"]:
                            result[role] = json.loads((folder/("stats-"+role)).read_text())
                        if profile == "repair-on" and not result["receive"].get("repairBlocksRecovered"):
                            raise RuntimeError(f"no missing blocks recovered: {result}")
                    results.append(result)
                    print(json.dumps(result),flush=True)
                    opts.output.write_text(json.dumps(results,indent=2)+"\n")

if __name__ == "__main__":
    main()

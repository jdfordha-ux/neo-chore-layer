#!/usr/bin/env python3
"""Removes one safeguard at a time and checks that the tests notice."""
import os, pathlib, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor

ROOT = pathlib.Path(__file__).resolve().parent.parent
RUNS = "4000"
D, G, B = "src/door_task.cpp", "src/guarded_motion.cpp", "src/bowl_task.cpp"
MUTATIONS = [
    ("ignore collar tags", D, "fresh && tagsOut == 0 && beamOut == 0", "fresh && beamOut == 0"),
    ("ignore doorway beam count", D, "fresh && tagsOut == 0 && beamOut == 0", "fresh && tagsOut == 0"),
    ("ignore dogs in the doorway", D, "!(allIn && doorwayClear), cfg_.closeDwell", "!allIn, cfg_.closeDwell"),
    ("skip slow-tag wait on closing", D, "!(allIn && doorwayClear), cfg_.closeDwell", "!(allIn && doorwayClear), 0.2"),
    ("trust first sensor reading", D, "heldFor(ready, readySince_, now) >= cfg_.closeDwell", "ready"),
    ("ignore armed alarm", D, "const bool ready = allIn && closed && alarmLive && !alarm.armed", "const bool ready = allIn && closed && alarmLive"),
    ("ignore alarm armed on approach", D, "(alarm.armed || !alarmFresh))", "(!alarmFresh))"),
    ("believe robot says closed", D, "            if (fresh && closed) {\n                // Wait out", "            if (fresh) {\n                // Wait out"),
    ("trust one camera only", G, "return std::min(s.robotCam.value.toRobot, s.roomCam.value.toRobot)", "return s.robotCam.value.toRobot"),
    ("never pause for dogs", G, "!camerasOk || dogNear || blocked;", "!camerasOk || blocked;"),
    ("forget a dog that drops out of view", G, " || now < lostUntil_", ""),
    ("no ledger entry before pouring", B, "if (!ledger_.set(meal_, FeedLedger::State::Started))", "if (false)"),
]
L = "src/litter_task.cpp"
MUTATIONS += [
    ("pour on top of old tank food", B, "if (s.tank.value.foodInWater)", "if (false)"),
    ("accept a photo of the wrong tank", B, "s.tank.value.tank == cfg_.station &&", ""),
    ("believe the cup emptied", B, "if (!tankSeen(s) || !s.tank.value.cupEmpty)", "if (!tankSeen(s))"),
    ("accept an unsure litter photo", L, " &&\n                        v.confidence >= cfg_.minConfidence", ""),
]
LIB = [D, G, B, L, "src/records.cpp", "sim/world.cpp"]
TESTS = ["scenarios", "fuzz"]
CXX = [os.environ.get("CXX", "g++"), "-std=c++17", "-O2", "-pthread", f"-I{ROOT/'include'}", f"-I{ROOT/'sim'}"]

def compile_(src, obj): subprocess.run(CXX + ["-c", str(src), "-o", str(obj)], check=True)
def caught_by(objs, out):
    hits = []
    for t in TESTS:
        exe = f"{out}-{t}"
        subprocess.run(CXX + [str(objs[t])] + [str(o) for k, o in objs.items() if k not in TESTS] + ["-o", exe], check=True)
        args = [exe] + ([RUNS] if t == "fuzz" else [])
        if subprocess.run(args, stdout=subprocess.DEVNULL).returncode:
            hits.append(t)
            break  # one is enough; the random sweep is the slow part
    return hits

with tempfile.TemporaryDirectory() as tmp, ThreadPoolExecutor(os.cpu_count()) as pool:
    tmp = pathlib.Path(tmp)
    base = {s: tmp / (s.replace("/", "_") + ".o") for s in LIB} | {t: tmp / f"{t}.o" for t in TESTS}
    list(pool.map(lambda kv: compile_(ROOT / (kv[0] if "/" in kv[0] else f"tests/{kv[0]}.cpp"), kv[1]), base.items()))
    if caught_by(base, tmp / "base"):
        sys.exit("The unmodified code fails its own tests, so this check would mean nothing.")
    def run(i):
        name, file, old, new = MUTATIONS[i]
        text = (ROOT / file).read_text()
        if text.count(old) != 1: return False, f"ERROR   {name}: pattern found {text.count(old)} times"
        src = tmp / f"m{i}.cpp"; src.write_text(text.replace(old, new))
        compile_(src, tmp / f"m{i}.o")
        hits = caught_by(base | {file: tmp / f"m{i}.o"}, tmp / f"m{i}")
        return bool(hits), (f"caught  {name} (by {hits[0]})" if hits else f"MISSED  {name}")
    results = list(pool.map(run, range(len(MUTATIONS))))
print("\n".join(r[1] for r in results))
sys.exit(0 if all(r[0] for r in results) else 1)

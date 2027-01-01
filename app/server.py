#!/usr/bin/env python3
"""Feeding app: a phone-friendly page plus the loop that sends NEO to feed.

    python3 app/server.py            only this computer can open it
    python3 app/server.py --lan      phones on your Wi-Fi can open it, with the key

Needs only Python 3.9+. Data stays in one file on this computer.
"""
import argparse, copy, hmac, json, os, pathlib, secrets, socket, subprocess, sys, threading, time
from datetime import datetime, timedelta
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

import planner as P

HERE = pathlib.Path(__file__).resolve().parent
RUNNER = HERE.parent / "build" / "feed_once"
AUTO_AFTER = 3  # confirmed feedings you approved one by one before NEO may feed on its own


class Refused(Exception):
    """Something the person should read."""


class App:
    def __init__(self, folder, runner=RUNNER, clock=datetime.now):
        self.dir = pathlib.Path(folder)
        self.dir.mkdir(parents=True, exist_ok=True)
        self.file, self.runner, self.clock = self.dir / "feeding.json", pathlib.Path(runner), clock
        self.lock, self.robot = threading.RLock(), threading.Lock()
        if self.file.exists():
            self.d = json.loads(self.file.read_text())
        else:
            self.d = {"key": secrets.token_urlsafe(12), "next": 1, "paused": False, "animals": {},
                      "feedings": [], "events": [], "handled": {}, "dismissed": []}
        # The app stopped while NEO was feeding: assume the food went out.
        for meal, status in self.d["handled"].items():
            if status == "running":
                a = self.d["animals"].get(meal.split()[0])
                self.d["handled"][meal] = "uncertain"
                if a:
                    self._fed(a, a["portion"], "neo", certain=False)
                    self._event(a, "alert", "The app stopped while NEO was feeding. Please check whether there is food.")
        self._save()

    # ----- storage -----
    def _save(self):
        tmp = self.file.with_suffix(".tmp")
        fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
        with os.fdopen(fd, "w") as f:
            json.dump(self.d, f)
            f.flush(); os.fsync(f.fileno())
        os.replace(tmp, self.file)

    def _now(self): return self.clock().replace(second=0, microsecond=0, tzinfo=None)
    def _id(self): self.d["next"] += 1; return f"n{self.d['next']}"
    def _event(self, a, kind, text):
        self.d["events"].append({"id": self._id(), "at": P.fmt(self._now()), "animal": a["id"], "kind": kind, "text": text})
        self.d["events"] = self.d["events"][-500:]
    def _fed(self, a, grams, by, certain=True, at=None):
        f = {"id": self._id(), "animal": a["id"], "at": at or P.fmt(self._now()), "grams": grams, "by": by,
             "certain": certain, "eaten": None}
        self.d["feedings"].append(f)
        self.d["feedings"].sort(key=lambda x: x["at"])
        return f
    def _of(self, a): return [f for f in self.d["feedings"] if f["animal"] == a["id"]]
    def _animal(self, i):
        if i not in self.d["animals"]:
            raise Refused("That animal isn't in the list any more.")
        return self.d["animals"][i]
    def _proven(self, a): return sum(f["by"] == "neo" and f["certain"] for f in self._of(a))

    # ----- what the page shows -----
    def state(self):
        with self.lock:
            now, out = self._now(), []
            for a in self.d["animals"].values():
                mine = self._of(a)
                due, _ = P.pending(a, self.d["handled"], now)
                tip = P.suggest(a, mine, now)
                if tip and tip.get("key") and f"{a['id']} {tip['key']}" in self.d["dismissed"]:
                    tip = None
                nxt = P.next_slot(a["rule"], now + timedelta(minutes=1)) if a.get("rule") else None
                out.append({**a, "describe": P.describe(a["rule"]) if a.get("rule") else None,
                            "due": P.fmt(due) if due else None, "next": P.fmt(nxt) if nxt else None,
                            "last": mine[-1] if mine else None, "why_not": P.why_not(a, mine, now),
                            "tip": tip, "proven": self._proven(a),
                            "feeding": any(s == "running" and m.split()[0] == a["id"] for m, s in self.d["handled"].items())})
            # A copy, so nothing outside can change a schedule without save_animal noticing.
            return copy.deepcopy({"now": P.fmt(now), "paused": self.d["paused"], "neo": self.runner.exists(), "auto_after": AUTO_AFTER,
                    "animals": out, "feedings": self.d["feedings"][-60:][::-1], "events": self.d["events"][-40:][::-1]})

    # ----- what the person can do -----
    def save_animal(self, r):
        with self.lock:
            old = self._animal(r["id"]) if r.get("id") else {"mode": "remind", "rule": None, "limits": None}
            a = copy.deepcopy(old)
            a.update(name=str(r.get("name") or "").strip()[:40], station=r.get("station"), portion=r.get("portion"),
                     rule=r.get("rule") or None)
            a["limits"] = r.get("limits") if a["rule"] else None
            if a["rule"] and not a["limits"] and a["portion"] is not None:
                try: a["limits"] = P.default_limits(a["rule"], a["portion"])
                except (KeyError, TypeError, ValueError, ArithmeticError): pass  # check() explains what is wrong
            a["mode"] = r.get("mode") or "remind"
            self._commit(a, old)

    def _commit(self, a, old):
        problems = P.check(a)
        if a["mode"] not in ("remind", "ask", "auto"):
            problems.append("Choose who does the feeding.")
        if a["mode"] == "auto" and (not a.get("id") or self._proven(a) < AUTO_AFTER):
            problems.append(f"NEO can feed on its own after {AUTO_AFTER} confirmed feedings that you approved one by one.")
        if problems:
            raise Refused(" ".join(problems))
        a.setdefault("id", self._id())
        if a["rule"] != old.get("rule"):
            a["since"] = P.fmt(self._now())  # never act on times from before the change
        self.d["animals"][a["id"]] = a
        self._save()

    def delete_animal(self, r):
        with self.lock:
            a = self._animal(r["id"])
            del self.d["animals"][a["id"]]
            self.d["feedings"] = [f for f in self.d["feedings"] if f["animal"] != a["id"]]
            self.d["events"] = [e for e in self.d["events"] if e["animal"] != a["id"]]
            self._save()

    def person_fed(self, r):
        with self.lock:
            a, now = self._animal(r["id"]), self._now()
            g = r.get("grams") or a.get("portion")
            if g is not None and not (P._num(g) and 0 < g <= 5000):
                raise Refused("The amount has to be a number of grams above zero.")
            try:
                at = P.ts(r["at"]).replace(second=0, microsecond=0, tzinfo=None) if r.get("at") else now
            except (TypeError, ValueError):
                raise Refused("That date and time isn't valid.")
            if at > now or at < now - timedelta(days=60):
                raise Refused("Choose a time in the last 60 days.")
            self._fed(a, g, "person", at=P.fmt(at))
            due, _ = P.pending(a, self.d["handled"], now)
            if due and abs(at - due) <= P.DUE_WINDOW:
                self.d["handled"][P.meal_id(a, due)] = "person"
            self._save()

    def undo(self, r):
        with self.lock:
            f = next((f for f in self.d["feedings"] if f["id"] == r["feeding"] and f["by"] == "person"), None)
            if not f:
                raise Refused("Only feedings a person logged can be removed.")
            self.d["feedings"].remove(f)
            self._save()

    def set_eaten(self, r):
        with self.lock:
            f = next((f for f in self.d["feedings"] if f["id"] == r["feeding"]), None)
            if not f or r.get("eaten") not in ("all", "some", "none"):
                raise Refused("Couldn't save that.")
            f["eaten"] = r["eaten"]
            self._save()

    def answer_tip(self, r):
        with self.lock:
            a = self._animal(r["id"])
            tip = P.suggest(a, self._of(a), self._now())
            # Apply only the exact suggestion the person was looking at.
            if not tip or not tip.get("key") or tip["key"] != r.get("key"):
                raise Refused("That suggestion has changed. Please look at it again.")
            if not r.get("accept"):
                self.d["dismissed"].append(f"{a['id']} {tip['key']}")
                return self._save()
            new = copy.deepcopy(a)
            new["rule"], new["portion"] = tip["rule"], tip["portion"]
            if new["portion"] is None:
                raise Refused("Add the portion in grams first, under Edit.")
            if not new["limits"]:
                new["limits"] = P.default_limits(new["rule"], new["portion"])
            if tip["kind"] == "portion":
                new["since"] = P.fmt(self._now())
            self._commit(new, a)

    def pause(self, r):
        with self.lock:
            self.d["paused"] = bool(r.get("on"))
            self._save()

    def feed_now(self, r):
        """The person tapped 'NEO, feed now'. Returns once NEO has been sent."""
        with self.lock:
            a, now = self._animal(r["id"]), self._now()
            due, _ = P.pending(a, self.d["handled"], now)
            meal = P.meal_id(a, due) if due else f"{a['id']} now-{self.clock().isoformat(timespec='seconds')}"
            self._start(a, meal)

    # ----- NEO -----
    def _start(self, a, meal):
        if self.d["paused"]:
            raise Refused("Feeding is paused.")
        if not self.runner.exists():
            raise Refused("NEO isn't connected.")
        no = P.why_not(a, self._of(a), self._now())
        if no:
            raise Refused(f"NEO won't feed {a['name']}: {no}.")
        if not self.robot.acquire(blocking=False):
            raise Refused("NEO is busy with another feeding.")
        try:
            self.d["handled"][meal] = "running"
            self._save()  # saved before NEO moves, so a crash can't cause a second meal
            t = threading.Thread(target=self._run, args=(copy.deepcopy(a), meal), daemon=True)
            t.start()
        except BaseException:
            self.robot.release()
            raise
        self.worker = t

    def _run(self, a, meal):
        try:
            try:
                p = subprocess.run([str(self.runner), a["station"], a["id"], repr(a["portion"]), meal,
                                    str(self.dir / "meals.log")], capture_output=True, text=True, timeout=1800)
                res = json.loads(p.stdout)
                ok, served, cause = res["outcome"] == "success", bool(res["may_have_served"]), str(res["cause"])
            except Exception as e:  # no clear answer from NEO: assume the food went out
                ok, served, cause = False, True, f"no clear answer from NEO ({type(e).__name__})"
            with self.lock:
                if a["id"] in self.d["animals"]:
                    if ok or served:
                        self._fed(a, a["portion"], "neo", certain=ok)
                    self._event(a, "fed" if ok else "alert",
                                f"NEO fed {a['name']} {P.grams(a['portion'])}: {cause}." if ok else
                                f"NEO needs help with {a['name']}: {cause}." + (" Food may be out, so check before feeding." if served else " No food was given."))
                self.d["handled"][meal] = "done" if ok else "uncertain" if served else "failed"
                self._save()
        finally:
            self.robot.release()

    def tick(self):
        """Called every few seconds: reports missed meals, feeds the automatic ones."""
        with self.lock:
            now, changed = self._now(), False
            for a in list(self.d["animals"].values()):
                due, missed = P.pending(a, self.d["handled"], now)
                for s in missed:
                    self.d["handled"][P.meal_id(a, s)] = "missed"
                    if not self.d["paused"]:
                        self._event(a, "alert", f"{a['name']} missed the {s:%H:%M} feeding on {s:%a %b} {s.day}. It won't be doubled up later.")
                    changed = True
                if not due or self.d["paused"]:
                    continue
                meal, no = P.meal_id(a, due), P.why_not(a, self._of(a), now)
                if no:
                    self.d["handled"][meal] = "skipped"
                    self._event(a, "note", f"Skipped {a['name']}'s {due:%H:%M} feeding: {no}.")
                    changed = True
                elif a["mode"] == "auto":
                    try:
                        self._start(a, meal)
                    except Refused:
                        pass  # busy or unplugged: try again until the window closes
            if changed:
                self._save()


ACTIONS = {"animal": App.save_animal, "delete": App.delete_animal, "fed": App.person_fed, "undo": App.undo,
           "eaten": App.set_eaten, "tip": App.answer_tip, "pause": App.pause, "feed_now": App.feed_now}


def handler(app):
    class H(BaseHTTPRequestHandler):
        def log_message(self, *a): pass
        def send(self, code, body, kind="application/json"):
            body = body if isinstance(body, bytes) else json.dumps(body).encode()
            self.send_response(code)
            for k, v in (("Content-Type", kind + "; charset=utf-8"), ("Content-Length", str(len(body))), ("Cache-Control", "no-store"),
                         ("X-Content-Type-Options", "nosniff"), ("Referrer-Policy", "no-referrer"), ("X-Frame-Options", "DENY")):
                self.send_header(k, v)
            self.end_headers()
            self.wfile.write(body)
        def allowed(self):
            return hmac.compare_digest(self.headers.get("X-Key", "").encode(), app.d["key"].encode())
        def do_GET(self):
            if self.path.split("?")[0] == "/":
                return self.send(200, (HERE / "index.html").read_bytes(), "text/html")
            if self.path != "/api/state":
                return self.send(404, {"error": "Not found"})
            if not self.allowed():
                return self.send(403, {"error": "Open the link the app printed when it started."})
            self.send(200, app.state())
        def do_POST(self):
            if not self.allowed():
                return self.send(403, {"error": "Open the link the app printed when it started."})
            act = ACTIONS.get(self.path.removeprefix("/api/"))
            try:
                n = int(self.headers.get("Content-Length", 0))
                req = json.loads(self.rfile.read(n)) if 0 < n < 20000 else None
                if not act or not isinstance(req, dict):
                    return self.send(400, {"error": "Bad request"})
                act(app, req)
                self.send(200, app.state())
            except Refused as e:
                self.send(409, {"error": str(e)})
            except (KeyError, TypeError, ValueError, AttributeError):
                self.send(400, {"error": "Bad request"})
    return H


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--lan", action="store_true", help="let phones on your Wi-Fi open it")
    ap.add_argument("--port", type=int, default=8765)
    ap.add_argument("--data", default=str(pathlib.Path.home() / ".neo-feeding"))
    a = ap.parse_args()
    app = App(a.data)
    srv = ThreadingHTTPServer(("0.0.0.0" if a.lan else "127.0.0.1", a.port), handler(app))
    def loop():
        while True:
            try: app.tick()
            except Exception as e: print("feeding loop:", repr(e), file=sys.stderr)
            time.sleep(10)
    threading.Thread(target=loop, daemon=True).start()
    host = "localhost"
    if a.lan:
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
            try: s.connect(("192.0.2.1", 9)); host = s.getsockname()[0]  # sends nothing
            except OSError: pass
    print(f"Open  http://{host}:{a.port}/#{app.d['key']}\nAnyone with this link can feed your animals, so share it only at home.")
    print("NEO:", "SIMULATED (no real robot)" if app.runner.exists() else "not connected. Build the project to use the simulated one.")
    try: srv.serve_forever()
    except KeyboardInterrupt: pass


if __name__ == "__main__":
    main()

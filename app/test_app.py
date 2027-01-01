#!/usr/bin/env python3
"""Tests for schedule learning, the safety rules and the app server."""
import json, pathlib, random, sys, tempfile, threading, unittest, urllib.error, urllib.request
from datetime import datetime, timedelta
from http.server import ThreadingHTTPServer

sys.path.insert(0, str(pathlib.Path(__file__).parent))
import planner as P, server as S

MON = datetime(2027, 3, 1)  # a Monday
def log(pairs, by="person", grams=3, **k): return [{"at": P.fmt(d), "by": by, "grams": grams, **k} for d in pairs]
def at(day, h, m=0): return MON + timedelta(days=day, hours=h, minutes=m)


class Learning(unittest.TestCase):
    def rule(self, when, now=None):
        r = P.learn(log(when), now or max(when) + timedelta(hours=3))
        self.assertIn("rule", r, r)
        return r["rule"]
    def need(self, when): self.assertIn("need", P.learn(log(when), max(when) + timedelta(hours=3)))

    def test_twice_a_day_with_human_sloppiness(self):
        rng = random.Random(1)
        r = self.rule([at(d, h, rng.randint(-25, 25) + 30) for d in range(10) for h in (7, 18)])
        self.assertEqual(r["every_days"], 1)
        self.assertEqual(len(r["times"]), 2)
        self.assertLess(abs(P.minutes(r["times"][0]) - 450), 20)
    def test_every_three_days(self):
        r = self.rule([at(d, 19) for d in range(0, 16, 3)])
        self.assertEqual((r["every_days"], r["times"]), (3, ["19:00"]))
        self.assertEqual(P.next_slot(r, at(15, 20)), at(18, 19))
    def test_mon_wed_fri(self):
        self.assertEqual(self.rule([at(d, 19) for d in (0, 2, 4, 7, 9, 11, 14, 16, 18)])["weekdays"], [0, 2, 4])
    def test_mon_wed_fri_is_not_called_every_two_days_early(self): self.need([at(d, 19) for d in (0, 2, 4, 7, 9)])
    def test_workdays_only_is_not_called_daily(self):
        self.need([at(d, 8) for d in range(5)])
        self.assertEqual(self.rule([at(d, 8) for d in range(19) if d % 7 < 5])["weekdays"], [0, 1, 2, 3, 4])
    def test_one_forgotten_log_still_learns(self): self.assertEqual(self.rule([at(d, 8) for d in range(21) if d != 9])["every_days"], 1)
    def test_two_people_logging_one_meal(self): self.assertEqual(self.rule([at(d, 8, m) for d in range(9) for m in (0, 6)])["times"], ["08:00"])
    def test_random_days_learn_nothing(self): self.need([at(d, 8) for d in (0, 1, 5, 6, 11, 13, 20)])
    def test_wild_times_learn_nothing(self): self.need([at(d, h) for d, h in enumerate((6, 21, 11, 16, 7, 22, 12, 18, 6))])
    def test_unfinished_today_is_ignored(self):
        r = P.learn(log([at(d, h) for d in range(9) for h in (8, 18)] + [at(9, 8)]), at(9, 9))
        self.assertEqual(r["rule"]["times"], ["08:00", "18:00"])


def animal(**k):
    a = {"id": "n1", "name": "Axolotl", "station": "tank", "portion": 3, "mode": "remind",
         "rule": {"times": ["18:00"], "every_days": 2, "anchor": "2027-03-01"}, "since": P.fmt(MON)}
    a.update(k)
    a.setdefault("limits", P.default_limits(a["rule"], a["portion"]))
    return a


class Suggesting(unittest.TestCase):
    def test_leftovers_suggest_less(self):
        t = P.suggest(animal(), log([at(d, 18) for d in (0, 2, 4)], eaten="some"), at(5, 9))
        self.assertEqual((t["kind"], t["portion"]), ("portion", 2.5))
    def test_clean_plates_never_suggest_more(self):
        self.assertIsNone(P.suggest(animal(), log([at(d, 18) for d in range(0, 20, 2)], eaten="all"), at(19, 9)))
    def test_untouched_food_is_a_health_warning(self):
        self.assertEqual(P.suggest(animal(), log([at(0, 18), at(2, 18)], eaten="none"), at(3, 9))["kind"], "warning")
    def test_new_habit_suggests_new_time(self):
        t = P.suggest(animal(), log([at(d, 20) for d in range(0, 20, 2)]), at(19, 9))
        self.assertEqual(t["rule"]["times"], ["20:00"])


class Safety(unittest.TestCase):
    def test_limits(self):
        a = animal()
        self.assertIn("between feedings", P.why_not(a, log([at(0, 18)]), at(0, 20)))
        self.assertIsNone(P.why_not(a, log([at(0, 18)]), at(2, 18)))
        a["limits"]["min_gap_hours"] = 1
        self.assertIn("maximum", P.why_not(a, log([at(0, 9)]), at(0, 18)))
    def test_bad_settings_rejected(self):
        for bad in ({"portion": 0}, {"portion": float("nan")}, {"portion": True}, {"rule": {"times": [], "every_days": 1, "anchor": "2027-03-01"}},
                    {"rule": {"times": ["25:00"], "weekdays": [1]}}, {"rule": {"times": ["08:00"], "every_days": 0, "anchor": "2027-03-01"}},
                    {"portion": 9}, {"name": " "}, {"station": "bowl"}):
            self.assertTrue(P.check({**animal(), **bad}), bad)
        self.assertEqual(P.check(animal()), [])


FAKE = '''#!/usr/bin/env python3
import json,sys,pathlib
log=pathlib.Path(sys.argv[5]).parent/"calls"; log.open("a").write(sys.argv[4]+"\\n")
mode=(pathlib.Path(sys.argv[5]).parent/"mode").read_text()
if mode=="crash": sys.exit(3)
print(json.dumps({"outcome":"success" if mode=="ok" else "needs_human","cause":mode,"may_have_served":mode in("ok","unsure")}))'''


class Server(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(); self.dir = pathlib.Path(self.tmp.name)
        self.now = at(0, 12); self.run = self.dir / "fake"; self.run.write_text(FAKE); self.run.chmod(0o755)
        self.mode("ok"); self.app = self.new()
        self.app.save_animal({"name": "Axolotl", "station": "tank", "portion": 3, "mode": "ask",
                              "rule": {"times": ["18:00"], "every_days": 1, "anchor": "2027-03-01"}})
        self.id = next(iter(self.app.d["animals"]))
    def tearDown(self): self.tmp.cleanup()
    def new(self): return S.App(self.dir, self.run, lambda: self.now)
    def mode(self, m): (self.dir / "mode").write_text(m)
    def calls(self): p = self.dir / "calls"; return p.read_text().split("\n")[:-1] if p.exists() else []
    def feed(self): self.app.feed_now({"id": self.id}); self.app.worker.join()
    def tick(self):  # waits for any feeding it starts, so nothing is counted too early
        self.app.tick()
        if getattr(self.app, "worker", None): self.app.worker.join()
    def a(self): return self.app.state()["animals"][0]
    def auto(self):
        for d in range(3): self.now = at(d, 18); self.feed()
        self.app.save_animal({**self.a(), "mode": "auto"})

    def test_ask_mode_never_feeds_by_itself(self):
        self.now = at(0, 18); self.tick(); self.assertEqual(self.calls(), []); self.assertTrue(self.a()["due"])
    def test_auto_has_to_be_earned(self):
        with self.assertRaises(S.Refused): self.app.save_animal({**self.a(), "mode": "auto"})
        self.auto(); self.now = at(3, 18)
        for _ in range(5): self.tick()
        self.assertEqual(len(self.calls()), 4)
    def test_person_fed_first_so_neo_skips(self):
        self.auto(); self.now = at(3, 15); self.app.person_fed({"id": self.id})
        self.now = at(3, 18); self.tick(); self.assertEqual(len(self.calls()), 3)
        self.assertIn("Skipped", self.app.d["events"][-1]["text"])
    def test_second_tap_refused(self):
        self.now = at(0, 18); self.feed()
        with self.assertRaises(S.Refused): self.feed()
    def test_unclear_result_counts_as_fed(self):
        for m in ("unsure", "crash"):
            self.mode(m); self.now += timedelta(days=1); self.now = self.now.replace(hour=18); self.feed()
            with self.assertRaises(S.Refused): self.feed()
            self.assertIn("check before feeding", self.app.d["events"][-1]["text"])
    def test_nothing_served_can_be_retried(self):
        self.mode("old food"); self.now = at(0, 18); self.feed(); self.mode("ok"); self.feed(); self.assertEqual(len(self.calls()), 2)
    def test_restart_mid_feeding_does_not_refeed(self):
        self.now = at(0, 18); self.app.d["handled"][f"{self.id} {P.fmt(self.now)}"] = "running"; self.app._save()
        self.app = self.new()
        with self.assertRaises(S.Refused): self.feed()
        self.assertEqual(self.calls(), [])
    def test_missed_meals_not_doubled(self):
        self.auto(); self.now = at(5, 12); self.tick(); self.assertEqual(len(self.calls()), 3)
        self.assertEqual(sum("missed" in e["text"] for e in self.app.d["events"]), 2)
    def test_pause(self):
        self.auto(); self.app.pause({"on": True}); self.now = at(3, 18); self.tick(); self.assertEqual(len(self.calls()), 3)
        with self.assertRaises(S.Refused): self.feed()
    def test_new_schedule_ignores_earlier_today(self):
        self.auto(); self.now = at(3, 19); a = self.a(); a["rule"]["times"] = ["18:30"]; self.app.save_animal(a)
        self.tick(); self.assertEqual(len(self.calls()), 3)
    def test_learn_then_approve(self):
        self.app.save_animal({"name": "Reef tank", "station": "tank", "portion": 2}); i = list(self.app.d["animals"])[-1]
        for d in range(0, 16, 3): self.now = at(d, 19); self.app.person_fed({"id": i})
        get = lambda: self.app.state()["animals"][-1]
        self.assertIsNone(get()["rule"]); tip = get()["tip"]
        with self.assertRaises(S.Refused): self.app.answer_tip({"id": i, "key": "something else", "accept": True})
        self.app.answer_tip({"id": i, "key": tip["key"], "accept": True})
        self.assertEqual((get()["describe"], get()["mode"]), ("Every 3 days at 19:00", "remind"))
    def test_http_needs_key_and_survives_junk(self):
        srv = ThreadingHTTPServer(("127.0.0.1", 0), S.handler(self.app)); threading.Thread(target=srv.serve_forever, daemon=True).start()
        def hit(path, body=None, key=self.app.d["key"]):
            r = urllib.request.Request(f"http://127.0.0.1:{srv.server_port}{path}", body, {"X-Key": key})
            try: return urllib.request.build_opener(urllib.request.ProxyHandler({})).open(r).status
            except urllib.error.HTTPError as e: e.close(); return e.code
        self.assertEqual([hit("/"), hit("/api/state"), hit("/api/state", key="no"), hit("/api/feed_now", b'{"id":"n2"}', key="no")], [200, 200, 403, 403])
        for junk in (b"[]", b"{", b'{"id":5}', b'{"id":["x"]}', b"{}"): self.assertIn(hit("/api/fed", junk), (400, 409))
        srv.shutdown(); srv.server_close()
    def test_real_runner_end_to_end(self):
        if not S.RUNNER.exists(): self.skipTest("C++ project not built")
        self.app.runner = S.RUNNER; self.now = at(0, 18); self.feed()
        self.assertEqual(self.a()["last"]["by"], "neo"); self.assertTrue(self.a()["last"]["certain"], self.app.d["events"][-1])


if __name__ == "__main__":
    unittest.main()

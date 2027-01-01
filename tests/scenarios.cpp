// Named situations with a known right answer.
#include <algorithm>
#include <cstdio>
#include <functional>
#include <string>

#include <unistd.h>

#include "chores/bowl_task.hpp"
#include "chores/door_task.hpp"
#include "chores/litter_task.hpp"
#include "world.hpp"

using namespace chores;
using sim::Fault;
using sim::World;

static int failures = 0, checks = 0;
static void check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) { ++failures; std::printf("    FAIL: %s\n", what.c_str()); }
}
static bool contains(const std::string& a, const std::string& b) { return a.find(b) != std::string::npos; }

template <class Task>
static Outcome run(World& w, Task& t, const std::function<void()>& each = [] {}) {
    Outcome o = Outcome::Running;
    while (o == Outcome::Running && w.now() < 3000) { each(); w.step(); o = t.tick(w.now(), w.sense()); }
    return o;
}
// Runs `f` once, the first time the log reaches a step whose label contains `label`.
static std::function<void()> at(const Attempt& a, std::string label, std::function<void()> f) {
    return [&a, label, f, done = false]() mutable {
        if (!done && !a.steps.empty() && contains(a.steps.back().second, label)) { done = true; f(); }
    };
}
static void expect(const Attempt& a, Outcome o, const std::string& cause, const World& w) {
    check(a.outcome == o, std::string("outcome ") + toString(a.outcome) + " (" + a.cause + "), wanted " + toString(o));
    check(contains(a.cause, cause), "cause was: " + a.cause);
    for (auto& v : w.violations) check(false, "safety: " + v);
    check((o == Outcome::Success) == w.messages.empty(), "owner notified exactly when needed");
}

static const std::vector<sim::Vec> kOut{{0, .6}, {0, -.6}, {0, -5}}, kIn{{0, -.6}, {0, .6}, {5, 5}};

struct Case { const char* name; std::function<void()> body; };

int main() {
    const Case cases[] = {
        {"dog goes out and comes back: door closes", [] {
            World w(1); DoorTask t(w, w);
            auto out = at(t.attempt(), "wait for dogs", [&] { w.sendDog(0, kOut); });
            run(w, t, [&] { out(); if (w.dogs[0].pos.y <= -5) w.sendDog(0, kIn); });
            expect(t.attempt(), Outcome::Success, "door closed", w);
            check(w.doorClosed() && w.petsOutside() == 0, "door really closed, dogs really in");
        }},
        {"nobody wants out: door closes again", [] {
            World w(2); DoorTask t(w, w); run(w, t);
            expect(t.attempt(), Outcome::Success, "door closed", w);
        }},
        {"dog stays out: remind, then leave door open", [] {
            World w(3); DoorTask t(w, w);
            run(w, t, at(t.attempt(), "wait for dogs", [&] { w.sendDog(0, kOut); }));
            expect(t.attempt(), Outcome::NeedsHuman, "has not come back", w);
            check(w.messages.size() == 2, "one reminder plus one alert");
            check(!w.doorClosed(), "door left open");
        }},
        {"dog stands in the doorway: never closed on", [] {
            World w(4); DoorTask t(w, w);
            run(w, t, at(t.attempt(), "wait for dogs", [&] { w.sendDog(0, {{0, .6}, {0, .1}}); }));
            expect(t.attempt(), Outcome::NeedsHuman, "never read as clear", w);
            check(w.door() > 0.99, "door fully open");
        }},
        {"dog dashes out while closing: reopen, then close", [] {
            World w(5); DoorTask t(w, w);
            w.dogs[0].pos = {-1.5, 1.5};
            bool sent = false;
            run(w, t, [&] {
                if (!sent && w.door() < 0.9 && !t.attempt().steps.empty() &&
                    t.attempt().steps.back().second == "close door") { sent = true; w.sendDog(0, {{0, .5}, {0, -3}}, 3); }
                if (w.dogs[0].pos.y <= -3 && w.door() > 0.99) w.sendDog(0, kIn);
            });
            check(sent, "dash happened");
            bool reopened = false;
            for (auto& s : t.attempt().steps) reopened |= contains(s.second, "reopen");
            check(reopened, "door was reopened");
            expect(t.attempt(), Outcome::Success, "door closed", w);
        }},
        {"collar tags stuck on 'inside': beam catches it", [] {
            World w(6); DoorTask t(w, w); w.inject(Fault::TagsFrozen, 0);
            run(w, t, at(t.attempt(), "wait for dogs", [&] { w.sendDog(0, kOut); }));
            expect(t.attempt(), Outcome::NeedsHuman, "sensors disagree", w);
            check(!w.doorClosed(), "door left open");
        }},
        {"beam frozen: collar tags catch it", [] {
            World w(7); DoorTask t(w, w); w.inject(Fault::BeamFrozen, 0);
            run(w, t, at(t.attempt(), "wait for dogs", [&] { w.sendDog(0, kOut); }));
            expect(t.attempt(), Outcome::NeedsHuman, "sensors disagree", w);
        }},
        {"door sensor stuck on 'closed': not fooled", [] {
            World w(8); DoorTask t(w, w); w.inject(Fault::DoorFrozen, 0); run(w, t);
            expect(t.attempt(), Outcome::NeedsHuman, "door sensor says it is closed", w);
        }},
        {"robot claims it closed the door but did not", [] {
            World w(9); DoorTask t(w, w);
            run(w, t, at(t.attempt(), "close door", [&] { w.inject(Fault::RobotFalseSuccess, w.now()); }));
            expect(t.attempt(), Outcome::NeedsHuman, "did not close after two tries", w);
        }},
        {"someone closes the door with a dog outside: urgent alert", [] {
            World w(10); DoorTask t(w, w);
            run(w, t, [&, out = at(t.attempt(), "wait for dogs", [&] { w.sendDog(0, kOut); })]() mutable {
                out(); if (w.dogs[0].pos.y <= -5) w.setDoor(0); });
            expect(t.attempt(), Outcome::NeedsHuman, "URGENT", w);
        }},
        {"a dog is already outside: refuse to start", [] {
            World w(11); w.dogs[0].pos = {0, -4}; DoorTask t(w, w); run(w, t);
            expect(t.attempt(), Outcome::Refused, "every dog inside", w);
            check(w.doorClosed(), "door untouched");
        }},
        {"room camera dies mid-task: robot stops, asks for help", [] {
            World w(12); DoorTask t(w, w); w.inject(Fault::RoomCamSilent, 8); run(w, t);
            expect(t.attempt(), Outcome::NeedsHuman, "camera stopped reporting", w);
        }},
        {"robot link lost with door open", [] {
            World w(13); DoorTask t(w, w);
            run(w, t, at(t.attempt(), "step aside", [&] { w.inject(Fault::RobotLinkLost, w.now() + 2); }));
            expect(t.attempt(), Outcome::NeedsHuman, "lost connection", w);
        }},
        {"dog steps into the doorway mid-close, clear of the robot: door stops", [] {
            World w(40); DoorTask t(w, w); w.dogs[0].pos = {-1.5, 1.5};
            bool sent = false; double lowest = 1; Seconds arrived = 0;
            run(w, t, [&] {
                if (!sent && w.door() < 0.8 && t.attempt().steps.size() && t.attempt().steps.back().second == "close door") {
                    sent = true; w.sendDog(0, {{-0.35, 0.05}});
                }
                if (sent && !arrived && w.dogs[0].path.empty()) arrived = w.now();
                if (arrived && w.now() < arrived + 30) lowest = std::min(lowest, w.door());
                if (arrived && w.now() > arrived + 30 && w.dogs[0].pos.y < 0.1) w.sendDog(0, {{-1.5, 1.5}});
            });
            check(arrived > 0 && lowest > 0.1, "door held open while the dog stood there");
            expect(t.attempt(), Outcome::Success, "door closed", w);
        }},
        {"beam dead, slow tags, dog bolts at the last moment: not shut out", [] {
            int bolted = 0;
            for (int i = 0; i < 24; ++i) {  // every point in the tags' reporting cycle
                World w(41); w.tagPeriod = 2.4; w.dogs[0].pos = {-0.6, 1.3};
                while (w.now() < 0.1 * i) { w.step(); w.sense(); }
                DoorTask t(w, w);
                bool sent = false;
                run(w, t, [&] {
                    if (!sent && w.door() < 0.52 && t.attempt().steps.size() && t.attempt().steps.back().second == "close door") {
                        sent = true; w.inject(Fault::BeamFrozen, w.now()); w.sendDog(0, {{-0.2, 0.35}, {-0.2, -4}}, 3);
                    }
                });
                if (!w.petsOutside()) continue;
                ++bolted;
                check(!w.doorClosed(), "door not shut behind it");
                expect(t.attempt(), Outcome::NeedsHuman, "", w);
            }
            check(bolted > 12, "dog got out in most runs");
        }},
        {"nearest pet drops out of view while another is visible: pause", [] {
            World w(42); GuardedMotion m(w, GuardConfig{}); m.begin({Action::GoTo, "bowl"}, 0);
            Sensors s; Seconds now = 0;
            auto see = [&](int count, double nearest) {
                now += 0.1; s.robotCam = s.roomCam = {{count, nearest, 9}, now}; m.tick(now, s); };
            for (int i = 0; i < 20; ++i) see(2, 1.5);
            check(w.state() == MotionState::Running, "moving with pets at 1.5 m");
            see(1, 3.0);
            check(w.state() == MotionState::Held, "paused when one vanished");
        }},
        {"alarm armed: refuse, door stays shut", [] {
            World w(14); w.alarmArmed = true; DoorTask t(w, w); run(w, t);
            expect(t.attempt(), Outcome::Refused, "alarm is armed", w);
            check(w.doorClosed() && !w.siren, "no siren");
        }},
        {"alarm armed while NEO walks to the door: stop", [] {
            World w(15); DoorTask t(w, w);
            run(w, t, at(t.attempt(), "walk to door", [&] { w.alarmArmed = true; }));
            expect(t.attempt(), Outcome::NeedsHuman, "alarm was armed", w);
            check(w.doorClosed() && !w.siren, "no siren");
        }},
        {"alarm unreachable: refuse", [] {
            World w(16); DoorTask t(w, w); w.step(); w.inject(Fault::AlarmSilent, 0);
            while (w.now() < 70) { w.step(); w.sense(); }
            run(w, t);
            expect(t.attempt(), Outcome::Refused, "cannot reach the alarm", w);
        }},
        {"alarm feed stuck: its 'closed' is not trusted", [] {
            World w(17); DoorTask t(w, w); w.inject(Fault::AlarmFrozen, 0); run(w, t);
            expect(t.attempt(), Outcome::NeedsHuman, "never saw it open", w);
            check(w.doorClosed(), "door closed anyway");
        }},
        {"another window is open: door succeeds, owner is told", [] {
            World w(18); w.otherOpen = {"kitchen_window"}; DoorTask t(w, w); run(w, t);
            check(t.attempt().outcome == Outcome::Success, t.attempt().cause);
            check(w.messages.size() == 1 && contains(w.messages[0].second, "kitchen_window"), "window named");
        }},
        {"bowl: portion poured and confirmed", [] {
            World w(20); FeedLedger l; BowlTask t(w, w, l, "mon am"); run(w, t);
            expect(t.attempt(), Outcome::Success, "confirmed", w);
            check(w.bowl > 199 && w.bowl < 201, "200 g in bowl");
        }},
        {"bowl: dog crowds the robot, robot waits", [] {
            World w(21); FeedLedger l; BowlTask t(w, w, l, "mon am");
            run(w, t, [&, go = at(t.attempt(), "walk to bowl", [&] { w.sendDog(0, {{5.8, 3.3}}, 3); }),
                       away = false]() mutable {
                go(); if (!away && t.attempt().steps.size() && w.now() > 40) { away = true; w.sendDog(0, {{1, 6}}); } });
            expect(t.attempt(), Outcome::Success, "confirmed", w);
            check(t.attempt().dogHolds > 0, "robot paused for the dog");
        }},
        {"bowl: same meal is never served twice", [] {
            World w(22); FeedLedger l;
            { BowlTask t(w, w, l, "mon am"); run(w, t); }
            w.bowl = 0;
            BowlTask t(w, w, l, "mon am"); run(w, t);
            check(t.attempt().outcome == Outcome::Refused, "second serving refused");
            check(w.poured < 201, "one portion in total");
        }},
        {"bowl: crash after pouring, restart does not refeed", [] {
            const std::string path = "/tmp/chores_ledger_" + std::to_string(getpid());
            unlink(path.c_str());
            World w(23);
            {
                FeedLedger l(path); BowlTask t(w, w, l, "mon am");
                while (w.poured < 50 && w.now() < 200) { w.step(); t.tick(w.now(), w.sense()); }
                check(w.poured >= 50, "crashed mid-pour");
            }
            w.cancel(); w.bowl = 0;
            FeedLedger l(path); BowlTask t(w, w, l, "mon am"); run(w, t);
            check(t.attempt().outcome == Outcome::Refused && contains(t.attempt().cause, "never confirmed"), t.attempt().cause);
            unlink(path.c_str());
        }},
        {"bowl: ledger can't be written, so nothing is poured", [] {
            World w(24); FeedLedger l("/no/such/dir/ledger"); BowlTask t(w, w, l, "mon am"); run(w, t);
            expect(t.attempt(), Outcome::NeedsHuman, "did not pour", w);
            check(w.poured == 0, "nothing poured");
        }},
        {"bowl: scale frozen, one pour only, asks for a check", [] {
            World w(25); FeedLedger l; BowlTask t(w, w, l, "mon am"); w.inject(Fault::ScaleFrozen, 0); run(w, t);
            expect(t.attempt(), Outcome::NeedsHuman, "0 g added", w);
            check(w.poured < 201, "one portion only");
        }},
        {"untagged cat slips out: caught, door left open", [] {
            World w(30, 2, 1); DoorTask t(w, w);
            run(w, t, at(t.attempt(), "wait for dogs", [&] { w.sendDog(2, kOut); }));
            expect(t.attempt(), Outcome::NeedsHuman, "without a working tag", w);
            check(!w.doorClosed(), "cat can still get back in");
        }},
        {"cat bowl: own station, own portion", [] {
            World w(31, 2, 4); w.cupSize = 60; FeedLedger l;
            BowlConfig c; c.station = "cat_bowl"; c.portion = 60; c.alreadyFull = 20;
            BowlTask t(w, w, l, "mon am cats", {}, c);
            for (auto& p : w.dogs) p.pos = {1, 1};
            sim::Vec pouredAt;
            run(w, t, at(t.attempt(), "pour", [&] { pouredAt = w.robotPos; }));
            expect(t.attempt(), Outcome::Success, "confirmed", w);
            check(sim::dist(pouredAt, {8, 6}) < 0.1, "poured at the cat bowl");
        }},
        {"tank: one portion, confirmed by camera", [] {
            World w(50); w.tank = "axolotl"; w.places["axolotl"] = {3, 2}; w.cupSize = 3; FeedLedger l;
            BowlConfig c; c.station = "axolotl"; c.portion = 3; c.confirm = BowlConfig::Confirm::Camera;
            { BowlTask t(w, w, l, "a1", {}, c); run(w, t); expect(t.attempt(), Outcome::Success, "cup seen empty", w); }
            BowlTask again(w, w, l, "a1", {}, c); run(w, again);
            check(again.attempt().outcome == Outcome::Refused && w.poured < 3.1, "same meal never given twice");
        }},
        {"tank: old food still there, nothing added", [] {
            World w(51); w.tank = "fish"; w.places["fish"] = {3, 2}; w.oldFoodInTank = true; FeedLedger l;
            BowlConfig c; c.station = "fish"; c.confirm = BowlConfig::Confirm::Camera;
            BowlTask t(w, w, l, "f1", {}, c); run(w, t);
            expect(t.attempt(), Outcome::NeedsHuman, "old food", w);
            check(w.poured == 0 && !t.attempt().mayHaveServed, "nothing poured, and says so");
        }},
        {"tank: unclear photo, or wrong tank: nothing added", [] {
            for (int wrong = 0; wrong < 2; ++wrong) {
                World w(52); w.tank = wrong ? "other" : "fish"; w.places["fish"] = w.places["other"] = {3, 2};
                if (!wrong) w.tankConfidence = 0.4;
                FeedLedger l; BowlConfig c; c.station = "fish"; c.confirm = BowlConfig::Confirm::Camera;
                BowlTask t(w, w, l, "f1", {}, c); run(w, t);
                expect(t.attempt(), Outcome::NeedsHuman, "did not pour", w);
                check(w.poured == 0, "nothing poured");
            }
        }},
        {"tank: cup jams, never tipped twice, owner told", [] {
            World w(53); w.tank = "fish"; w.places["fish"] = {3, 2}; w.cupJams = true; FeedLedger l;
            BowlConfig c; c.station = "fish"; c.confirm = BowlConfig::Confirm::Camera;
            BowlTask t(w, w, l, "f1", {}, c); run(w, t);
            expect(t.attempt(), Outcome::NeedsHuman, "could not confirm", w);
            check(t.attempt().mayHaveServed, "counted as possibly fed");
        }},
        {"litter: reports the dirty box only", [] {
            World w(32, 0, 0); w.litter = {{"litter_1", 0}, {"litter_2", 4}};
            LitterTask t(w, w, {"litter_1", "litter_2"}); run(w, t);
            check(t.attempt().outcome == Outcome::Success, t.attempt().cause);
            check(w.messages.size() == 1 && contains(w.messages[0].second, "scooping: litter_2."), "names box 2 only");
        }},
        {"litter: cat sits in the box, skip it, check the next", [] {
            World w(33, 0, 1); w.litter = {{"litter_1", 0}, {"litter_2", 0}}; w.dogs[0].pos = {9, 1};
            LitterTask t(w, w, {"litter_1", "litter_2"});
            run(w, t, [&] { if (w.now() > 120 && w.dogs[0].path.empty()) w.sendDog(0, {{1, 6}}); });
            using V = LitterTask::Verdict;
            check(t.verdicts() == std::vector<V>{V::Unknown, V::Clean}, "unknown, then clean");
            for (auto& v : w.violations) check(false, v);
        }},
        {"litter: unsure photo is never called clean", [] {
            World w(34, 0, 0); w.litter = {{"litter_1", 0}}; w.litterConfidence = 0.5;
            LitterTask t(w, w, {"litter_1"}); run(w, t);
            expect(t.attempt(), Outcome::NeedsHuman, "please look: litter_1", w);
        }},
        {"bowl: still has food, refuse", [] {
            World w(26); w.bowl = 150; FeedLedger l; BowlTask t(w, w, l, "mon am"); run(w, t);
            expect(t.attempt(), Outcome::Refused, "still has food", w);
        }},
    };
    for (auto& c : cases) {
        const int before = failures;
        c.body();
        std::printf("%s  %s\n", failures == before ? "ok  " : "FAIL", c.name);
    }
    std::printf("\n%d scenarios, %d checks, %d failed\n", int(std::size(cases)), checks, failures);
    return failures ? 1 : 0;
}

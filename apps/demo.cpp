// Plays one situation and prints what happened.
#include <cstdio>
#include <string>

#include "chores/bowl_task.hpp"
#include "chores/door_task.hpp"
#include "chores/litter_task.hpp"
#include "world.hpp"

using namespace chores;

template <class Task>
static void play(sim::World& w, Task& t, void (*script)(sim::World&, const Attempt&), bool json) {
    Outcome o = Outcome::Running;
    size_t shown = 0, said = 0;
    int out = 0;
    while (o == Outcome::Running && w.now() < 3000) {
        if (script) script(w, t.attempt());
        w.step();
        o = t.tick(w.now(), w.sense());
        if (json) continue;
        if (w.petsOutside() != out) {
            std::printf("%7.1fs   dog   %s\n", w.now(), w.petsOutside() > out ? "goes out" : "comes in");
            out = w.petsOutside();
        }
        for (; shown < t.attempt().steps.size(); ++shown)
            std::printf("%7.1fs  NEO    %s\n", t.attempt().steps[shown].first, t.attempt().steps[shown].second.c_str());
        for (; said < w.messages.size(); ++said)
            std::printf("%7.1fs  ALERT  %s\n", w.messages[said].first, w.messages[said].second.c_str());
    }
    if (json) std::printf("%s\n", t.attempt().toJson().c_str());
    else std::printf("          door %s, %d dog(s) outside, %.0f g in bowl, robot paused %d time(s)\n",
                     w.doorClosed() ? "closed" : "open", w.petsOutside(), w.bowl, t.attempt().dogHolds);
}

static bool on(const Attempt& a, const char* label) { return !a.steps.empty() && a.steps.back().second == label; }

// Dog 0 goes out once the robot is out of the way, then comes back.
static void outAndBack(sim::World& w, const Attempt& a) {
    auto& d = w.dogs[0];
    if (on(a, "wait for dogs") && d.pos.y > 4.9) w.sendDog(0, {{0, .6}, {0, -.6}, {0, -5}});
    if (d.pos.y <= -5) w.sendDog(0, {{0, -.6}, {0, .6}, {4, 4.5}});
}
// Goes out and stays there.
static void staysOut(sim::World& w, const Attempt& a) {
    if (on(a, "wait for dogs") && w.dogs[0].pos.y > 4.9) w.sendDog(0, {{0, .6}, {0, -.6}, {0, -5}});
}
// Same, but it bolts again while the door is closing.
static void bolts(sim::World& w, const Attempt& a) {
    auto& d = w.dogs[0];
    if (w.now() < 1) d.pos = {-1.5, 1.5};
    if (on(a, "close door") && w.door() < 0.85 && d.path.empty() && d.pos.y > 1.4 && d.pos.x < 0)
        w.sendDog(0, {{0, .5}, {0, -4}}, 3);
    if (d.pos.y <= -4 && w.door() > 0.99) w.sendDog(0, {{0, -.6}, {0, .6}, {4, 4.5}});
}

int main(int argc, char** argv) {
    const std::string which = argc > 1 ? argv[1] : "";
    const bool json = argc > 2 && std::string(argv[2]) == "--json";
    sim::World w(1);
    if (which == "bowl") {
        FeedLedger ledger;
        BowlTask t(w, w, ledger, "breakfast");
        play(w, t, nullptr, json);
        return 0;
    }
    if (which == "litter") {
        w.litter = {{"litter_1", 0}, {"litter_2", 4}};
        LitterTask t(w, w, {"litter_1", "litter_2"});
        play(w, t, nullptr, json);
        return 0;
    }
    DoorTask t(w, w);
    if (which == "door") play(w, t, outAndBack, json);
    else if (which == "bolt") play(w, t, bolts, json);
    else if (which == "stuck-tag") { w.inject(sim::Fault::TagsFrozen, 0); play(w, t, staysOut, json); }
    else { std::printf("usage: demo door|bolt|stuck-tag|bowl|litter [--json]\n"); return 2; }
    return 0;
}

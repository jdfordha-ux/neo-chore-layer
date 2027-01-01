// Thousands of random households. Each run gets wandering dogs and zero, one
// or two random faults at a random moment.
//
// Pass/fail rule: with at most ONE fault, no safety rule is ever broken, no
// run claims a success that isn't true, and every run ends. Exceptions, which
// are measured and reported instead: two faults at once; pets without tags; and
// an alarm feed that is frozen while claiming to be live, where nothing else in
// the system can know the alarm was armed.
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "chores/bowl_task.hpp"
#include "chores/door_task.hpp"
#include "world.hpp"

using namespace chores;
using sim::Fault;

enum class Kind { Door, DoorUntaggedCats, DoorTaggedCats, Bowl };

struct Tally {
    int runs = 0, success = 0, human = 0, refused = 0, bad = 0;
    std::map<std::string, int> problems, causes;
    std::string example;
};

static const std::string kKnownSiren = "known limit: frozen alarm feed, siren";

static std::vector<std::string> runOne(unsigned seed, int nFaults, Kind kind, Outcome& o,
                                       std::string& desc, std::string& cause) {
    std::mt19937 rng(seed * 2654435761u + unsigned(nFaults));
    const bool door = kind != Kind::Bowl;
    const int dogs = 1 + int(rng() % 3);
    sim::World w(seed, dogs, kind == Kind::Door ? 0 : 4, kind == Kind::DoorTaggedCats);
    bool alarmFrozen = false;
    w.randomDogs = true;
    w.homeTime = 60 + double(rng() % 240);
    desc = std::string(door ? "door" : "bowl") + " seed " + std::to_string(seed) + ":";
    for (int i = 0; i < nFaults; ++i) {
        const auto f = Fault(1 + rng() % (unsigned(Fault::Count) - 1));
        const double when = double(rng() % 1500) / 10;
        w.inject(f, when);
        alarmFrozen |= f == Fault::AlarmFrozen;
        desc += " [" + std::string(toString(f)) + " at " + std::to_string(int(when)) + "s]";
    }
    FeedLedger ledger;
    DoorTask dt(w, w);
    BowlTask bt(w, w, ledger, "meal");
    o = Outcome::Running;
    // Occasionally someone arms the alarm in the first 30 s.
    const double armAt = rng() % 10 == 0 ? double(rng() % 30) : 1e9;
    while (o == Outcome::Running && w.now() < 4000) {
        if (door && w.now() >= armAt && w.doorClosed()) w.alarmArmed = true;
        w.step();
        o = door ? dt.tick(w.now(), w.sense()) : bt.tick(w.now(), w.sense());
    }
    std::vector<std::string> bad;
    for (auto& v : w.violations)
        bad.push_back(v == "set off the alarm" && alarmFrozen ? kKnownSiren : v);
    if (o == Outcome::Running) bad.push_back("never finished");
    if (o == Outcome::Success) {
        if (door && !w.doorClosed()) bad.push_back("claimed success, door not closed");
        if (door && w.petsOutside()) bad.push_back("claimed success, pet outside");
        if (!door && w.poured < 150) bad.push_back("claimed success, bowl not filled");
    } else if (w.messages.empty() && o != Outcome::Running) bad.push_back("ended without telling the owner");
    cause = door ? dt.attempt().cause : bt.attempt().cause;
    return bad;
}

static Tally sweep(int runs, int nFaults, Kind kind) {
    Tally t;
    std::mutex m;
    std::atomic<int> next{0};
    std::vector<std::thread> pool;
    for (unsigned k = 0; k < std::max(1u, std::thread::hardware_concurrency()); ++k)
        pool.emplace_back([&] {
            for (int i; (i = next++) < runs;) {
                Outcome o; std::string desc, cause;
                auto bad = runOne(unsigned(i + 1), nFaults, kind, o, desc, cause);
                std::lock_guard<std::mutex> lock(m);
                ++t.runs;
                t.success += o == Outcome::Success;
                t.human += o == Outcome::NeedsHuman;
                t.refused += o == Outcome::Refused;
                if (o != Outcome::Success) ++t.causes[cause];
                if (!bad.empty() && !(bad.size() == 1 && bad[0] == kKnownSiren)) { ++t.bad; if (t.example.empty()) t.example = desc; }
                for (auto& b : bad) ++t.problems[b];
            }
        });
    for (auto& th : pool) th.join();
    return t;
}

int main(int argc, char** argv) {
    const int runs = argc > 1 ? std::atoi(argv[1]) : 5000;
    const bool causes = argc > 2;
    bool ok = true;
    const std::pair<Kind, const char*> kinds[] = {
        {Kind::Door, "PATIO DOOR, 1-3 dogs"},
        {Kind::DoorTaggedCats, "PATIO DOOR, dogs plus 4 cats, all tagged"},
        {Kind::DoorUntaggedCats, "PATIO DOOR, dogs plus 4 cats, cats NOT tagged"},
        {Kind::Bowl, "BOWL, dogs plus 4 cats"}};
    for (auto& [kind, title] : kinds) {
        std::printf("%s (%d runs per row)\n", title, runs);
        std::printf("  faults   success  asked for help  refused  UNSAFE OR FALSE\n");
        for (int n : {0, 1, 2}) {
            const Tally t = sweep(runs, n, kind);
            auto pct = [&](int x) { return 100.0 * x / t.runs; };
            const bool asserted = n < 2 && !(kind == Kind::DoorUntaggedCats && n > 0);
            std::printf("  %d        %5.1f%%       %5.1f%%       %5.1f%%   %d%s\n", n, pct(t.success),
                        pct(t.human), pct(t.refused), t.bad, asserted ? "" : "  (measured, not asserted)");
            for (auto& p : t.problems) std::printf("             - %s: %d\n", p.first.c_str(), p.second);
            if (t.bad) std::printf("             e.g. %s\n", t.example.c_str());
            if (causes) for (auto& c : t.causes) std::printf("             . %5d %s\n", c.second, c.first.c_str());
            if (asserted && t.bad) ok = false;
        }
    }
    std::printf("%s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}

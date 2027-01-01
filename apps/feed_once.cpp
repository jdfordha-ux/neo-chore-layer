// Serves one meal and prints the attempt as one line of JSON.
// The feeding app runs this. TODAY IT DRIVES THE SIMULATOR. To use a real robot,
// swap `World` for an SDK adapter; the app doesn't need to change.
//
//   feed_once <bowl|tank> <station> <grams> <meal id> <ledger file>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>

#include "chores/bowl_task.hpp"
#include "world.hpp"

int main(int argc, char** argv) {
    using namespace chores;
    const std::string kind = argc == 6 ? argv[1] : "";
    const double grams = argc == 6 ? std::atof(argv[3]) : 0;
    if ((kind != "bowl" && kind != "tank") || !(grams > 0)) {
        std::fprintf(stderr, "usage: feed_once <bowl|tank> <station> <grams> <meal id> <ledger file>\n");
        return 2;
    }
    BowlConfig c;
    c.station = argv[2];
    c.portion = grams;
    c.alreadyFull = std::max(10.0, grams * 0.3);
    c.stableBand = std::min(5.0, std::max(2.5, grams * 0.1));
    c.confirm = kind == "tank" ? BowlConfig::Confirm::Camera : BowlConfig::Confirm::Scale;

    sim::World w(std::random_device{}());
    w.cupSize = grams;
    w.places[c.station] = {3, 2};
    if (kind == "tank") w.tank = c.station;
    FeedLedger ledger(argv[5]);
    BowlTask task(w, w, ledger, argv[4], {}, c);
    Outcome o = Outcome::Running;
    while (o == Outcome::Running && w.now() < 3000) { w.step(); o = task.tick(w.now(), w.sense()); }
    std::printf("%s\n", task.attempt().toJson().c_str());
    return 0;
}

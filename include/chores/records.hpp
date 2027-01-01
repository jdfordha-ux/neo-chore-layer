// What a run leaves behind: a structured attempt record, and a feeding ledger
// that survives restarts so a crash can never cause a double meal.
#pragma once
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "chores/ports.hpp"

namespace chores {

enum class Outcome { Running, Success, Refused, NeedsHuman };
const char* toString(Outcome);

struct Attempt {
    std::string task, location;
    double loadGrams = 0;
    Seconds started = 0, ended = 0;
    Outcome outcome = Outcome::Running;
    std::string cause;
    int dogHolds = 0;
    bool humanNeeded = false;
    bool mayHaveServed = false;  // food may be out, even if the run failed
    std::vector<std::pair<Seconds, std::string>> steps;
    std::string toJson() const;  // one line, for a JSONL log
};

class FeedLedger {
public:
    enum class State { None, Started, Done };
    explicit FeedLedger(std::string path = "");  // empty path: memory only
    State get(const std::string& meal) const;
    // Returns false if the entry could not be saved; the caller must not pour.
    bool set(const std::string& meal, State);

private:
    std::string path_;
    std::map<std::string, State> meals_;
};

}  // namespace chores

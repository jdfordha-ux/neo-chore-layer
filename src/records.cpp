#include "chores/records.hpp"

#include <cstdio>
#include <fstream>
#include <sstream>

#include <unistd.h>

namespace chores {

const char* toString(Outcome o) {
    switch (o) {
        case Outcome::Running: return "running";
        case Outcome::Success: return "success";
        case Outcome::Refused: return "refused";
        case Outcome::NeedsHuman: return "needs_human";
    }
    return "?";
}

static std::string quote(const std::string& in) {
    std::string out = "\"";
    for (char c : in) {
        if (c == '"' || c == '\\') { out += '\\'; out += c; }
        else if (static_cast<unsigned char>(c) < 0x20) out += ' ';
        else out += c;
    }
    return out + "\"";
}

std::string Attempt::toJson() const {
    std::ostringstream o;
    o << "{\"task\":" << quote(task) << ",\"location\":" << quote(location)
      << ",\"load_g\":" << loadGrams << ",\"started_s\":" << started << ",\"ended_s\":" << ended
      << ",\"outcome\":" << quote(toString(outcome)) << ",\"cause\":" << quote(cause)
      << ",\"dog_holds\":" << dogHolds << ",\"human_needed\":" << (humanNeeded ? "true" : "false")
      << ",\"may_have_served\":" << (mayHaveServed ? "true" : "false") << ",\"steps\":[";
    for (size_t i = 0; i < steps.size(); ++i)
        o << (i ? "," : "") << "[" << steps[i].first << "," << quote(steps[i].second) << "]";
    o << "]}";
    return o.str();
}

// File format: one "<started|done> <meal id>" per line, append-only, last wins.
// Each entry starts on a new line so a half-written one cannot swallow the next.
FeedLedger::FeedLedger(std::string path) : path_(std::move(path)) {
    if (path_.empty()) return;
    std::ifstream f(path_);
    std::string word, meal;
    // A torn or unknown line still counts as "started": refuse, do not refeed.
    while (f >> word && std::getline(f >> std::ws, meal))
        meals_[meal] = word == "done" ? State::Done : State::Started;
}

FeedLedger::State FeedLedger::get(const std::string& meal) const {
    auto it = meals_.find(meal);
    return it == meals_.end() ? State::None : it->second;
}

bool FeedLedger::set(const std::string& meal, State s) {
    if (!path_.empty()) {
        std::FILE* f = std::fopen(path_.c_str(), "a");
        if (!f) return false;
        bool ok = std::fprintf(f, "\n%s %s\n", s == State::Done ? "done" : "started", meal.c_str()) > 0;
        ok = std::fflush(f) == 0 && ok;
        ok = fsync(fileno(f)) == 0 && ok;
        ok = std::fclose(f) == 0 && ok;
        if (!ok) return false;
    }
    meals_[meal] = s;
    return true;
}

}  // namespace chores

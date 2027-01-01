// Walk to each litter box, look, and report. It never touches anything, so the
// same hands can go on handling food. A blocked or unclear box is reported as
// unknown, never as clean, and doesn't stop the rest of the round.
#pragma once
#include "chores/guarded_motion.hpp"
#include "chores/records.hpp"

namespace chores {

struct LitterConfig {
    int scoopAt = 2;              // clumps
    double minConfidence = 0.8;
};

class LitterTask {
public:
    enum class Verdict { Clean, NeedsScooping, Unknown };
    LitterTask(Robot&, Notifier&, std::vector<std::string> boxes, GuardConfig = {}, LitterConfig = {});
    Outcome tick(Seconds now, const Sensors&);
    const Attempt& attempt() const { return attempt_; }
    const std::vector<Verdict>& verdicts() const { return verdicts_; }

private:
    void next(Seconds now);
    Outcome finish(Seconds now, bool linkLost);
    Robot& robot_;
    Notifier& notifier_;
    GuardedMotion motion_;
    std::vector<std::string> boxes_;
    LitterConfig cfg_;
    Attempt attempt_;
    std::vector<Verdict> verdicts_;
    bool began_ = false, looking_ = false;
    Seconds lookSince_ = 0;
};

}  // namespace chores

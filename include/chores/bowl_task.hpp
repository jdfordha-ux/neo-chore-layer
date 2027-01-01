// Carry one pre-measured cup to a bowl or aquarium, tip it in, and confirm it:
// bowls with a scale, aquariums with the camera. Hands stay out of the water.
//
// The cup is pre-measured on purpose. Pausing a robot mid-pour does not stop
// the food falling, so the most that can ever land in the bowl has to be
// limited by what the robot is carrying, not by timing.
#pragma once
#include "chores/guarded_motion.hpp"
#include "chores/records.hpp"

namespace chores {

struct BowlConfig {
    enum class Confirm { Scale, Camera } confirm = Confirm::Scale;
    double minConfidence = 0.8;     // camera only
    std::string station = "bowl";    // where to pour, for example "cat_bowl"
    std::string supply = "supply";   // where the pre-measured cup waits
    std::string item = "cup";
    double portion = 200;        // grams in the cup
    double alreadyFull = 60;     // refuse if this much is still in the bowl
    double tolerance = 0.2;      // accept within +/- 20%
    double stableBand = 5;       // scale counts as settled within this many grams...
    Seconds stableFor = 1;       // ...for this long
    Seconds scaleMaxAge = 0.5;
    Seconds scaleWait = 5;
};

class BowlTask {
public:
    // `meal` identifies one feeding, for example "2027-03-01 breakfast".
    BowlTask(Robot&, Notifier&, FeedLedger&, std::string meal, GuardConfig = {}, BowlConfig = {});
    Outcome tick(Seconds now, const Sensors&);
    const Attempt& attempt() const { return attempt_; }

private:
    enum class Step { Preflight, ToSupply, PickUp, ToBowl, LookBefore, Pour, LookAfter, Verify, ToReturn, PutBack, Finished };
    void go(Step, Seconds now, const std::string& label);
    Outcome finish(Seconds now, Outcome, const std::string& cause);
    bool tankSeen(const Sensors&) const;
    void startPour(Seconds now);
    void trackScale(Seconds now, const Sensors&);

    Notifier& notifier_;
    FeedLedger& ledger_;
    GuardedMotion motion_;
    BowlConfig cfg_;
    std::string meal_;
    Attempt attempt_;
    Step step_ = Step::Preflight;
    bool began_ = false;
    Seconds stepSince_ = 0, bandSince_ = -1;
    double band_ = 0, before_ = 0, settledPeak_ = 0;
    bool settled_ = false;
};

}  // namespace chores

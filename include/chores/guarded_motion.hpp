// Runs one robot command at a time and pauses it whenever a dog is close, a
// camera goes quiet, or the calling task says it is not safe to continue.
#pragma once
#include "chores/ports.hpp"

namespace chores {

struct GuardConfig {
    double holdRadius = 1.0;    // pause when a dog is nearer than this
    double resumeRadius = 1.3;  // resume only once every dog is beyond this...
    Seconds resumeDwell = 1.5;  // ...for this long without interruption
    Seconds maxHold = 90;       // then give up and ask a person
    Seconds maxRun = 60;        // moving time allowed per command
    Seconds cameraMaxAge = 0.5;
    // Detectors miss frames. If a pet was within `lostRadius` and the number in
    // view drops, assume the missing one is still there, maybe closer.
    double lostRadius = 2.0;
    Seconds lostHold = 1.0;
};

class GuardedMotion {
public:
    enum class Result { Running, Done, Failed, GaveUp };

    GuardedMotion(Robot& robot, GuardConfig cfg) : robot_(robot), cfg_(cfg) {}

    void begin(Command cmd, Seconds now);
    // `blocked` is the task's own veto (for example: doorway not clear).
    // `dwell` overrides resumeDwell when a longer all-clear is needed.
    Result tick(Seconds now, const Sensors& s, bool blocked = false, Seconds dwell = -1);
    void cancel();

    bool held() const { return phase_ == Phase::Held || phase_ == Phase::Waiting; }
    int holds() const { return holds_; }
    const std::string& why() const { return why_; }

private:
    enum class Phase { None, Waiting, Moving, Held };
    Robot& robot_;
    GuardConfig cfg_;
    Command cmd_{};
    Phase phase_ = Phase::None;
    Seconds heldSince_ = 0, clearSince_ = -1, lastTick_ = 0, ran_ = 0;
    int holds_ = 0;
    double lastNearest_ = kNoPet;
    int lastCount_ = 0;
    Seconds lostUntil_ = -1;
    bool waitCounted_ = false;
    std::string why_;
};

// Nearest dog according to either camera: one blind camera is not enough to
// make a dog disappear.
double nearestToRobot(const Sensors& s);
double nearestToDoorway(const Sensors& s);

}  // namespace chores

#include "chores/guarded_motion.hpp"

#include <algorithm>
#include <utility>

namespace chores {

double nearestToRobot(const Sensors& s) {
    return std::min(s.robotCam.value.toRobot, s.roomCam.value.toRobot);
}
double nearestToDoorway(const Sensors& s) {
    return std::min(s.robotCam.value.toDoorway, s.roomCam.value.toDoorway);
}

void GuardedMotion::begin(Command cmd, Seconds now) {
    cmd_ = std::move(cmd);
    phase_ = Phase::Waiting;
    heldSince_ = lastTick_ = now;
    clearSince_ = -1;
    ran_ = 0;
    waitCounted_ = false;
    why_.clear();
}

void GuardedMotion::cancel() {
    if (phase_ == Phase::Moving || phase_ == Phase::Held) robot_.cancel();
    phase_ = Phase::None;
}

GuardedMotion::Result GuardedMotion::tick(Seconds now, const Sensors& s, bool blocked,
                                          Seconds dwell) {
    if (dwell < 0) dwell = cfg_.resumeDwell;
    const Seconds dt = now - lastTick_;
    lastTick_ = now;

    if (phase_ == Phase::Moving || phase_ == Phase::Held) {
        switch (robot_.state()) {
            case MotionState::Succeeded: phase_ = Phase::None; return Result::Done;
            case MotionState::Failed:
                phase_ = Phase::None;
                why_ = "robot reported failure";
                return Result::Failed;
            case MotionState::LinkLost:
                phase_ = Phase::None;
                why_ = "lost connection to robot";
                return Result::GaveUp;
            default: break;
        }
    }

    const bool camerasOk = s.robotCam.fresh(now, cfg_.cameraMaxAge) &&
                           s.roomCam.fresh(now, cfg_.cameraMaxAge);
    const double radius = phase_ == Phase::Moving ? cfg_.holdRadius : cfg_.resumeRadius;
    const double nearest = nearestToRobot(s);
    const int inView = std::max(s.robotCam.value.count, s.roomCam.value.count);
    if (lastNearest_ < cfg_.lostRadius && inView < lastCount_) lostUntil_ = now + cfg_.lostHold;
    lastNearest_ = nearest;
    lastCount_ = inView;
    const bool dogNear = nearest < radius || now < lostUntil_;
    const bool danger = !camerasOk || dogNear || blocked;
    if (danger)
        why_ = !camerasOk ? "a camera stopped reporting"
               : dogNear  ? "a pet stayed too close to the robot"
                          : "the doorway was not confirmed clear";

    if (phase_ == Phase::Moving) {
        ran_ += dt;
        if (danger) {
            robot_.hold();
            ++holds_;
            phase_ = Phase::Held;
            heldSince_ = now;
            clearSince_ = -1;
        } else if (ran_ > cfg_.maxRun) {
            robot_.cancel();
            phase_ = Phase::None;
            why_ = "robot took too long";
            return Result::Failed;
        }
        return Result::Running;
    }

    // Waiting (not started yet) or Held (paused part-way).
    if (danger) {
        clearSince_ = -1;
        if (phase_ == Phase::Waiting && !waitCounted_) { waitCounted_ = true; ++holds_; }
    } else {
        if (clearSince_ < 0) clearSince_ = now;
        if (now - clearSince_ >= dwell) {
            if (phase_ == Phase::Waiting) robot_.start(cmd_);
            else robot_.resume();
            phase_ = Phase::Moving;
            return Result::Running;
        }
    }
    if (now - heldSince_ > cfg_.maxHold) {
        cancel();
        return Result::GaveUp;
    }
    return Result::Running;
}

}  // namespace chores

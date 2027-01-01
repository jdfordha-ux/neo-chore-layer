#include "chores/door_task.hpp"

namespace chores {

// Tracks how long a condition has held without a break.
static Seconds heldFor(bool condition, Seconds& since, Seconds now) {
    if (!condition) { since = -1; return -1; }
    if (since < 0) since = now;
    return now - since;
}

DoorTask::DoorTask(Robot& robot, Notifier& n, GuardConfig g, DoorConfig c)
    : notifier_(n), motion_(robot, g), cfg_(c) {
    attempt_.task = "let_dogs_out";
    attempt_.location = cfg_.name;
}

void DoorTask::go(Step next, Seconds now, const std::string& label) {
    step_ = next;
    stepSince_ = now;
    readySince_ = notInSince_ = doorwayBusySince_ = -1;
    attempt_.steps.emplace_back(now, label);
    switch (next) {
        case Step::Approach:
        case Step::Return: motion_.begin({Action::GoTo, "door_handle"}, now); break;
        case Step::Open: motion_.begin({Action::OpenDoor, cfg_.name}, now); break;
        case Step::StepAside: motion_.begin({Action::GoTo, "door_aside"}, now); break;
        case Step::Close: motion_.begin({Action::CloseDoor, cfg_.name}, now); break;
        default: break;
    }
}

Outcome DoorTask::finish(Seconds now, Outcome o, const std::string& cause) {
    motion_.cancel();
    step_ = Step::Finished;
    attempt_.ended = now;
    attempt_.outcome = o;
    attempt_.cause = cause;
    attempt_.dogHolds = motion_.holds();
    attempt_.humanNeeded = o != Outcome::Success;
    attempt_.steps.emplace_back(now, std::string(toString(o)) + ": " + cause);
    if (o != Outcome::Success) notifier_.notify(cfg_.name + ": " + cause);
    return o;
}

bool DoorTask::motionEnded(Seconds now, GuardedMotion::Result r, const std::string& what) {
    if (r != GuardedMotion::Result::Failed && r != GuardedMotion::Result::GaveUp) return false;
    finish(now, Outcome::NeedsHuman, "could not " + what + ": " + motion_.why());
    return true;
}

Outcome DoorTask::tick(Seconds now, const Sensors& s) {
    if (step_ == Step::Finished) return attempt_.outcome;
    if (!began_) {
        began_ = true;
        attempt_.started = now;
        go(Step::Preflight, now, "check sensors");
    }

    const bool fresh = s.door.fresh(now, cfg_.sensorMaxAge) &&
                       s.threshold.fresh(now, cfg_.sensorMaxAge) &&
                       s.tagsOutside.fresh(now, cfg_.tagMaxAge);
    const int tagsOut = s.tagsOutside.value, beamOut = s.threshold.value.netOut;
    // "Every dog is in" needs two unrelated sensors to say so.
    const bool allIn = fresh && tagsOut == 0 && beamOut == 0;
    const bool doorwayClear = fresh && !s.threshold.value.blocked &&
                              nearestToDoorway(s) > cfg_.doorwayRadius;
    const bool closed = s.door.value == Contact::Closed;

    const AlarmStatus noAlarm{};
    const AlarmStatus& alarm = cfg_.useAlarm ? s.alarm.value : noAlarm;
    const bool alarmLive = !cfg_.useAlarm || s.alarm.fresh(now, cfg_.alarmMaxAge);

    const bool alarmFresh = !cfg_.useAlarm || s.alarm.fresh(now, cfg_.alarmMaxAgeToOpen);

    if (step_ == Step::Preflight) {
        // Hold out for closeDwell: the first tag reading may predate a dog leaving.
        const bool ready = allIn && closed && alarmLive && !alarm.armed && !alarm.isOpen(cfg_.name);
        if (heldFor(ready, readySince_, now) >= cfg_.closeDwell)
            go(Step::Approach, now, "walk to door");
        else if (now - stepSince_ > cfg_.preflightWait)
            return finish(now, Outcome::Refused,
                          !alarmLive     ? "not starting: cannot reach the alarm system"
                          : alarm.armed  ? "not starting: the alarm is armed and opening the door would set it off"
                          : !fresh    ? "not starting: a door sensor is not reporting"
                          : !closed ? "not starting: the door is already open"
                          : !allIn  ? "not starting: sensors do not show every dog inside"
                                    : "not starting: the alarm says this door is open");
        return Outcome::Running;
    }

    // Anything below may find the door open, so sensor trouble means leaving
    // the door exactly as it is and getting a person.
    if (heldFor(!fresh, staleSince_, now) > cfg_.staleGrace)
        return finish(now, Outcome::NeedsHuman, "a door sensor stopped reporting");
    if (heldFor(fresh && tagsOut != beamOut, disagreeSince_, now) > cfg_.disagreeGrace)
        return finish(now, Outcome::NeedsHuman,
                      "sensors disagree: collar tags say " + std::to_string(tagsOut) +
                          " out, doorway beam says " + std::to_string(beamOut) +
                          (beamOut > tagsOut ? "; a pet without a working tag may be outside" : ""));

    // Opening for the first time is what would trip an armed alarm.
    if ((step_ == Step::Approach || step_ == Step::Open) && reopens_ == 0 && closed &&
        (alarm.armed || !alarmFresh))
        return finish(now, Outcome::NeedsHuman,
                      alarm.armed ? "the alarm was armed before the door opened; stopped"
                                  : "lost contact with the alarm before the door opened; stopped");
    if (alarmLive && alarm.isOpen(cfg_.name)) alarmSawOpen_ = true;

    using R = GuardedMotion::Result;
    switch (step_) {
        case Step::Approach: {
            const R r = motion_.tick(now, s);
            if (motionEnded(now, r, "reach the door")) break;
            if (r == R::Done) go(Step::Open, now, "open door");
            break;
        }
        case Step::Open: {
            const R r = motion_.tick(now, s);
            if (motionEnded(now, r, "open the door")) break;
            if (r == R::Done) go(Step::VerifyOpen, now, "confirm door is open");
            break;
        }
        case Step::VerifyOpen:
            if (fresh && !closed) go(Step::StepAside, now, "step aside");
            else if (now - stepSince_ > cfg_.verifyWait)
                finish(now, Outcome::NeedsHuman,
                       "robot says the door is open, door sensor says it is closed");
            break;
        case Step::StepAside: {
            const R r = motion_.tick(now, s);
            if (motionEnded(now, r, "step away from the door")) break;
            if (r == R::Done) go(Step::Watch, now, "wait for dogs");
            break;
        }
        case Step::Watch: {
            if (fresh && closed) {
                // Somebody else closed it.
                if (allIn) finish(now, Outcome::Success, "door closed by someone else, all dogs in");
                else if (now - stepSince_ > cfg_.verifyWait)
                    finish(now, Outcome::NeedsHuman, "URGENT: door is closed with a dog outside");
                break;
            }
            if (fresh && tagsOut > 0 && beamOut > 0) sawExit_ = true;
            const Seconds outFor = heldFor(!allIn, outSince_, now);
            if (outFor > cfg_.remindAfter && !reminded_) {
                reminded_ = true;
                notifier_.notify(cfg_.name + ": a dog has been outside for a while. Still waiting.");
            }
            if (outFor > cfg_.giveUpAfter) {
                finish(now, Outcome::NeedsHuman, "a dog has not come back in; door left open");
                break;
            }
            if (heldFor(allIn && !doorwayClear, doorwayBusySince_, now) > cfg_.doorwayStuckAfter) {
                finish(now, Outcome::NeedsHuman, "doorway never read as clear; door left open");
                break;
            }
            const bool finished = sawExit_ || now - stepSince_ > cfg_.noExitWait;
            if (heldFor(allIn && doorwayClear && finished, readySince_, now) >= cfg_.closeDwell)
                go(Step::Return, now, "all dogs in, walk back to door");
            break;
        }
        case Step::Return: {
            if (fresh && !allIn) {
                motion_.cancel();
                go(Step::StepAside, now, "a dog went back out, step aside");
                break;
            }
            const R r = motion_.tick(now, s);
            if (motionEnded(now, r, "walk back to the door")) break;
            if (r == R::Done) go(Step::Close, now, "close door");
            break;
        }
        case Step::Close: {
            const R r = motion_.tick(now, s, !(allIn && doorwayClear), cfg_.closeDwell);
            if (motionEnded(now, r, "close the door")) break;
            if (r == R::Done) {
                go(Step::VerifyClosed, now, "confirm door is closed");
            } else if (motion_.held() && heldFor(fresh && !allIn, notInSince_, now) > 2) {
                // A dog slipped out past a half-closed door: open it again.
                motion_.cancel();
                if (++reopens_ > cfg_.maxReopens)
                    finish(now, Outcome::NeedsHuman, "dogs keep slipping out while closing");
                else go(Step::Open, now, "a dog slipped out, reopen door");
            }
            break;
        }
        case Step::VerifyClosed:
            if (fresh && closed) {
                // Wait out the slow tags before calling it a success.
                if (now - stepSince_ < cfg_.closeDwell) break;
                if (allIn) go(Step::CheckAlarm, now, "double-check with the alarm");
                else finish(now, Outcome::NeedsHuman, "URGENT: door is closed, a dog may be outside");
            } else if (now - stepSince_ > cfg_.closeDwell + cfg_.verifyWait) {
                if (closeRetried_)
                    finish(now, Outcome::NeedsHuman, "door did not close after two tries");
                else {
                    closeRetried_ = true;
                    go(Step::Close, now, "door not closed, try again");
                }
            }
            break;
        case Step::CheckAlarm: {
            if (!cfg_.useAlarm) { finish(now, Outcome::Success, "door closed, all dogs in"); break; }
            if (alarmLive && alarmSawOpen_ && !alarm.isOpen(cfg_.name)) {
                std::string others;
                for (auto& z : alarm.open) others += (others.empty() ? "" : ", ") + z;
                if (!others.empty())
                    notifier_.notify(cfg_.name + " is closed, but the alarm shows these open: " + others);
                finish(now, Outcome::Success, "door closed, all dogs in");
            } else if (now - stepSince_ > cfg_.alarmSettle) {
                finish(now, Outcome::NeedsHuman,
                       !alarmLive       ? "door looks closed, but the alarm could not be reached to confirm"
                       : !alarmSawOpen_ ? "door looks closed, but the alarm never saw it open, so it can't confirm"
                                        : "door sensor says closed, alarm says open");
            }
            break;
        }
        default: break;
    }
    return attempt_.outcome;
}

}  // namespace chores

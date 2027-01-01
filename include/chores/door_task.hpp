// Let the dogs out, wait, and close the patio door only when it is safe.
#pragma once
#include "chores/guarded_motion.hpp"
#include "chores/records.hpp"

namespace chores {

struct DoorConfig {
    std::string name = "patio_door";  // also the alarm's name for this door
    bool useAlarm = true;
    Seconds alarmMaxAge = 60;
    Seconds alarmMaxAgeToOpen = 5;  // adapters must re-check right before opening
    Seconds alarmSettle = 60;       // time allowed for the alarm to catch up
    Seconds sensorMaxAge = 0.5;     // door contact and beam sensor
    Seconds tagMaxAge = 2.5;        // collar tags report slowly
    Seconds staleGrace = 2;         // silent for this long on top: ask a person
    Seconds disagreeGrace = 10;     // tags vs beam count may briefly differ
    double doorwayRadius = 0.8;
    // Must exceed the collar tags' worst delay. Otherwise a dog that dashes
    // out unseen by the beam could be shut out before its tag catches up.
    Seconds closeDwell = 3;
    Seconds preflightWait = 10;
    Seconds verifyWait = 3;
    Seconds noExitWait = 60;        // nobody wants out: close again
    Seconds remindAfter = 300;      // dogs out this long: tell the owner once
    Seconds giveUpAfter = 900;
    Seconds doorwayStuckAfter = 120;
    int maxReopens = 2;
};

class DoorTask {
public:
    DoorTask(Robot&, Notifier&, GuardConfig = {}, DoorConfig = {});
    Outcome tick(Seconds now, const Sensors&);
    const Attempt& attempt() const { return attempt_; }

private:
    enum class Step { Preflight, Approach, Open, VerifyOpen, StepAside, Watch, Return, Close,
                      VerifyClosed, CheckAlarm, Finished };
    void go(Step, Seconds now, const std::string& label);
    Outcome finish(Seconds now, Outcome, const std::string& cause);
    // Runs the current motion. Returns true if the task just ended.
    bool motionEnded(Seconds now, GuardedMotion::Result, const std::string& what);

    Notifier& notifier_;
    GuardedMotion motion_;
    DoorConfig cfg_;
    Attempt attempt_;
    Step step_ = Step::Preflight;
    bool began_ = false, sawExit_ = false, reminded_ = false, closeRetried_ = false,
         alarmSawOpen_ = false;
    int reopens_ = 0;
    Seconds stepSince_ = 0, staleSince_ = -1, disagreeSince_ = -1, readySince_ = -1,
            outSince_ = -1, notInSince_ = -1, doorwayBusySince_ = -1;
};

}  // namespace chores

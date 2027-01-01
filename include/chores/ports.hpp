// The boundary between the chore logic and everything outside it.
//
// `Robot` is a GUESS at what a thin adapter over the NEO SDK could look like.
// It is not 1X's API. Only an adapter implementing it should need to change
// once the real SDK headers are available.
#pragma once
#include <limits>
#include <string>
#include <vector>

namespace chores {

using Seconds = double;
constexpr double kNoPet = std::numeric_limits<double>::infinity();

template <class T>
struct Reading {
    T value{};
    Seconds stamp = -1e9;  // when it was measured, not when it was received
    bool fresh(Seconds now, Seconds maxAge) const { return now - stamp <= maxAge; }
};

enum class Contact { Closed, Open };

// Two beams across the doorway: the order they break in gives direction.
struct Threshold {
    bool blocked = false;
    int netOut = 0;  // dogs counted out minus dogs counted in
};

// Output of our own pet detector (dogs and cats) for one camera. Metres.
struct PetView {
    int count = 0;
    double toRobot = kNoPet;
    double toDoorway = kNoPet;
};

// Read-only view of the home alarm. The stamp is the last time the alarm service
// was known to be reachable. Alarm feeds go through a cloud and can lag, so they
// double-check results; they never decide whether it is safe to move the door.
struct AlarmStatus {
    bool armed = false;
    std::vector<std::string> open;  // doors and windows it reports as open
    bool isOpen(const std::string& zone) const {
        for (auto& z : open) if (z == zone) return true;
        return false;
    }
};

// What the robot's camera makes of the litter box in front of it. `box` comes
// from a printed marker on the box, so a photo can't be credited to the wrong one.
struct LitterView {
    std::string box;
    int clumps = 0;
    double confidence = 0;
};

// The camera's view of an aquarium. A scale can't weigh food in water, so a tank
// feeding is confirmed by seeing the cup empty at the right tank.
struct TankView {
    std::string tank;  // from a printed marker on the tank
    bool foodInWater = false;
    bool cupEmpty = false;
    double confidence = 0;
};

struct Sensors {
    Reading<Contact> door;
    Reading<Threshold> threshold;
    Reading<int> tagsOutside;  // collar tags currently outside (tagged pets only)
    Reading<PetView> robotCam;
    Reading<PetView> roomCam;
    Reading<double> bowlGrams;
    Reading<AlarmStatus> alarm;
    Reading<LitterView> litter;
    Reading<TankView> tank;
};

enum class Action { GoTo, OpenDoor, CloseDoor, PickUp, Pour, PutBack, LookAt };

struct Command {
    Action action;
    std::string target;
};

enum class MotionState { Idle, Running, Held, Succeeded, Failed, LinkLost };

class Robot {
public:
    virtual ~Robot() = default;
    virtual void start(const Command&) = 0;
    virtual MotionState state() const = 0;
    virtual void hold() = 0;    // stop moving, stay balanced. NOT an emergency stop.
    virtual void resume() = 0;
    virtual void cancel() = 0;  // abandon the command, stay balanced
};

class Notifier {
public:
    virtual ~Notifier() = default;
    virtual void notify(const std::string& message) = 0;
};

}  // namespace chores

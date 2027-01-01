// A small 2-D house: one robot, one patio door, some dogs, imperfect sensors.
// The doorway is at (0,0). Inside is y > 0, the yard is y < 0.
#pragma once
#include <deque>
#include <map>
#include <random>
#include <string>
#include <vector>

#include "chores/ports.hpp"

namespace sim {

using chores::Seconds;
constexpr Seconds kTick = 0.05;

struct Vec { double x = 0, y = 0; };
double dist(Vec, Vec);

enum class Fault {
    None,
    DoorFrozen, DoorSilent,
    BeamFrozen, BeamSilent, BeamMiscount,
    TagsFrozen, TagsSilent,
    RobotCamBlind, RobotCamFrozen, RobotCamSilent,
    RoomCamBlind, RoomCamFrozen, RoomCamSilent,
    AlarmFrozen, AlarmSilent,
    ScaleFrozen, ScaleSilent, ScaleSpikes,
    RobotFails, RobotFalseSuccess, RobotLinkLost,
    Count
};
const char* toString(Fault);

struct Pet {
    bool tagged = true, cat = false;
    Vec pos{5, 4};
    std::deque<Vec> path;
    double speed = 1.5;
    Seconds idleUntil = 0;
};

class World : public chores::Robot, public chores::Notifier {
public:
    explicit World(unsigned seed, int dogs = 2, int cats = 0, bool catsTagged = false);

    void step();  // advance by kTick, then check the safety rules
    Seconds now() const { return now_; }
    chores::Sensors sense();

    // Script or randomise
    void sendDog(int i, std::vector<Vec> path, double speed = 1.5);
    bool randomDogs = false;
    Seconds homeTime = 1e9;  // random dogs stop going out after this
    void inject(Fault f, Seconds at) { faults_.push_back({f, at}); }

    // True state (never shown to the controller)
    bool doorClosed() const { return door_ <= 0.001; }
    double door() const { return door_; }
    void setDoor(double d) { door_ = d; }
    int petsOutside() const;
    std::vector<Pet> dogs;  // dogs first, then cats
    Vec robotPos{6, 1};
    double bowl = 0, poured = 0;
    double cupSize = 200;
    std::vector<std::pair<std::string, int>> litter;  // box, clumps in it
    double litterConfidence = 0.95;
    std::string tank;  // station name that is an aquarium, if any
    bool oldFoodInTank = false, cupJams = false;
    double tankConfidence = 0.95;
    std::map<std::string, Vec> places;  // extra station positions
    bool alarmArmed = false, siren = false;
    std::vector<std::string> otherOpen;  // other doors and windows left open
    Seconds alarmLag = 5;
    Seconds tagPeriod = 1;  // collar tags report this often
    std::vector<std::string> violations;
    std::vector<std::pair<Seconds, std::string>> messages;

    // chores::Robot
    void start(const chores::Command&) override;
    chores::MotionState state() const override { return state_; }
    void hold() override;
    void resume() override;
    void cancel() override;
    // chores::Notifier
    void notify(const std::string& m) override { messages.push_back({now_, m}); }

private:
    struct Injected { Fault fault; Seconds at; };
    bool has(Fault f) const;
    Vec placeOf(const std::string& name) const;
    void moveDogs();
    void moveRobot();
    void checkSafety();
    void violate(const std::string&);
    double rnd(double a, double b) { return std::uniform_real_distribution<double>(a, b)(rng_); }

    std::mt19937 rng_;
    Seconds now_ = 0;
    std::vector<Injected> faults_;
    chores::Command cmd_{chores::Action::GoTo, ""};
    chores::MotionState state_ = chores::MotionState::Idle;
    double progress_ = 0, door_ = 0, cup_ = 0;
    bool pouring_ = false, robotMoved_ = false;
    int netOut_ = 0;
    Seconds dogCloseWhileMoving_ = 0, doorwayClosing_ = 0;
    chores::Sensors sensors_;
    Seconds nextFast_ = 0, nextTags_ = 0;
    struct AlarmEvent { Seconds at; bool open, armed; };
    std::deque<AlarmEvent> alarmHistory_;  // replayed late: the feed lags
    Seconds armedAt_ = -1;
    bool wasClosed_ = true;
};

}  // namespace sim

#include "world.hpp"

#include <algorithm>
#include <cmath>

namespace sim {
using namespace chores;

double dist(Vec a, Vec b) { return std::hypot(a.x - b.x, a.y - b.y); }

const char* toString(Fault f) {
    static const char* names[] = {
        "none", "door sensor frozen", "door sensor silent", "beam frozen", "beam silent",
        "beam miscounts", "collar tags frozen", "collar tags silent", "robot camera blind",
        "robot camera frozen", "robot camera silent", "room camera blind", "room camera frozen",
        "room camera silent", "alarm frozen", "alarm unreachable", "scale frozen", "scale silent", "scale spikes", "robot command fails",
        "robot falsely reports success", "robot link lost"};
    return names[int(f)];
}

static const Vec kDoorway{0, 0}, kBowl{4, 4};
static Vec place(const std::string& name) {
    if (name == "door_handle") return {0.9, 0.6};
    if (name == "door_aside") return {2.5, 1.5};
    if (name == "bowl") return {4.3, 3.6};
    if (name == "cat_bowl") return {8, 6};
    if (name == "litter_1") return {9, 1};
    if (name == "litter_2") return {9, 7};
    return {7, 3};  // supply
}
static bool inDoorway(Vec p) { return std::fabs(p.x) < 0.5 && std::fabs(p.y) < 0.3; }

World::World(unsigned seed, int n, int cats, bool catsTagged) : rng_(seed) {
    dogs.resize(n + cats);
    for (int i = 0; i < n + cats; ++i) {
        dogs[i].pos = {5.0 + 0.7 * i, 5.0};
        dogs[i].cat = i >= n;
        dogs[i].tagged = i < n || catsTagged;
    }
    sense();
}

Vec World::placeOf(const std::string& n) const {
    auto it = places.find(n);
    return it == places.end() ? place(n) : it->second;
}

bool World::has(Fault f) const {
    for (auto& i : faults_)
        if (i.fault == f && now_ >= i.at) return true;
    return false;
}
void World::violate(const std::string& v) {
    for (auto& x : violations)
        if (x == v) return;
    violations.push_back(v);
}
int World::petsOutside() const {
    return int(std::count_if(dogs.begin(), dogs.end(), [](const Pet& d) { return d.pos.y < 0; }));
}

void World::start(const Command& c) {
    cmd_ = c;
    progress_ = 0;
    if (state_ != MotionState::LinkLost) state_ = MotionState::Running;
}
void World::hold() { if (state_ == MotionState::Running) state_ = MotionState::Held; }
void World::resume() { if (state_ == MotionState::Held) state_ = MotionState::Running; }
void World::cancel() { if (state_ != MotionState::LinkLost) state_ = MotionState::Idle; }

void World::sendDog(int i, std::vector<Vec> path, double speed) {
    dogs[i].path.assign(path.begin(), path.end());
    dogs[i].speed = speed;
}

void World::moveDogs() {
    for (auto& d : dogs) {
        if (randomDogs && d.path.empty() && now_ >= d.idleUntil) {
            d.idleUntil = now_ + rnd(0, 15);
            d.speed = rnd(0.5, 3.0);
            const bool outside = d.pos.y < 0;
            const bool goOut = now_ < homeTime && rnd(0, 1) < (d.cat ? 0.05 : 0.35);
            const double whim = rnd(0, 1);
            if (outside != goOut) {
                d.path.push_back({rnd(-0.2, 0.2), outside ? -0.6 : 0.6});
                if (whim < 0.3) d.path.push_back({rnd(-0.2, 0.2), rnd(-0.2, 0.2)});  // dither
                d.path.push_back({rnd(-0.2, 0.2), outside ? 0.6 : -0.6});
            }
            if (goOut) d.path.push_back({rnd(-5, 5), rnd(-8, -1)});
            else if (whim < 0.15 && now_ < homeTime) d.path.push_back({robotPos.x, robotPos.y});  // crowd the robot
            else d.path.push_back({rnd(1, 8), rnd(1, 7)});
        }
        double left = d.speed * kTick;
        while (left > 0 && !d.path.empty()) {
            const Vec t = d.path.front();
            const double r = dist(d.pos, t);
            const double k = r <= left ? 1 : left / r;
            const Vec next{d.pos.x + (t.x - d.pos.x) * k, d.pos.y + (t.y - d.pos.y) * k};
            // A mostly closed door stops a dog, unless it is already in the gap.
            const bool entering = inDoorway(next) && !inDoorway(d.pos);
            const bool crossing = (next.y < 0) != (d.pos.y < 0);
            if ((entering || crossing) && door_ < 0.4 && !inDoorway(d.pos)) {
                d.path.clear();  // gives up, picks something else later
                break;
            }
            if (crossing) {
                const bool miscounts = has(Fault::BeamMiscount) && rnd(0, 1) < 0.5;
                if (!miscounts) netOut_ += next.y < 0 ? 1 : -1;
            }
            d.pos = next;
            left -= r;
            if (k == 1) d.path.pop_front();
        }
    }
}

void World::moveRobot() {
    robotMoved_ = false;
    if (has(Fault::RobotLinkLost)) state_ = MotionState::LinkLost;  // assumed: robot stops itself
    if (pouring_) {  // keeps falling even while the robot is paused
        const double g = cupJams ? 0 : std::min(cup_, 60 * kTick);
        cup_ -= g; bowl += g; poured += g;
        if (cup_ <= 0 || cupJams) pouring_ = false;
    }
    if (state_ != MotionState::Running) return;
    if (has(Fault::RobotFails)) { state_ = MotionState::Failed; return; }
    if (has(Fault::RobotFalseSuccess)) { state_ = MotionState::Succeeded; return; }

    robotMoved_ = true;
    progress_ += kTick;
    bool done = false;
    switch (cmd_.action) {
        case Action::GoTo: {
            const Vec t = placeOf(cmd_.target);
            const double r = dist(robotPos, t), k = std::min(1.0, 0.6 * kTick / std::max(r, 1e-9));
            robotPos.x += (t.x - robotPos.x) * k;
            robotPos.y += (t.y - robotPos.y) * k;
            done = k >= 1;
            break;
        }
        case Action::OpenDoor:
            door_ = std::min(1.0, door_ + kTick / 4); done = door_ >= 1; break;
        case Action::CloseDoor:
            door_ = std::max(0.0, door_ - kTick / 4); done = door_ <= 0; break;
        case Action::PickUp: done = progress_ > 5; if (done) cup_ = cupSize; break;
        case Action::Pour:
            if (progress_ > 2 && progress_ - kTick <= 2) pouring_ = true;
            done = progress_ > 2 && !pouring_;
            break;
        case Action::PutBack: done = progress_ > 4; break;
        case Action::LookAt: done = progress_ > 2; break;
    }
    if (done) state_ = MotionState::Succeeded;
}

// The rules are judged on true positions. 0.3 s allows for sensor and
// reaction delay; anything longer counts against the controller.
void World::checkSafety() {
    constexpr Seconds kReaction = 0.3;
    bool dogClose = false, dogInGap = false;
    for (auto& d : dogs) {
        dogClose |= dist(d.pos, robotPos) < 0.9;
        dogInGap |= inDoorway(d.pos);
    }
    dogCloseWhileMoving_ = robotMoved_ && dogClose ? dogCloseWhileMoving_ + kTick : 0;
    if (dogCloseWhileMoving_ > kReaction) violate("robot kept moving next to a pet");

    const bool closing = robotMoved_ && cmd_.action == Action::CloseDoor;
    doorwayClosing_ = closing && dogInGap ? doorwayClosing_ + kTick : 0;
    if (doorwayClosing_ > kReaction) violate("door kept closing on a pet");
    if (closing && doorClosed() && dogInGap) violate("door shut on a pet");
    if (closing && doorClosed() && petsOutside() > 0) violate("pet shut outside");
    if (poured > cupSize * 1.01) violate("overfed");
    if (alarmArmed && armedAt_ < 0) armedAt_ = now_;
    if (alarmArmed && wasClosed_ && !doorClosed()) {
        siren = true;
        // Arming the system in the few seconds the feed lags behind can't be
        // avoided from here, so only count it once the news had time to arrive.
        if (now_ - armedAt_ > alarmLag + kReaction) violate("set off the alarm");
    }
    wasClosed_ = doorClosed();
    if (alarmHistory_.empty() || alarmHistory_.back().open == wasClosed_ || alarmHistory_.back().armed != alarmArmed)
        alarmHistory_.push_back({now_, !wasClosed_, alarmArmed});
}

void World::step() {
    now_ += kTick;
    moveDogs();
    moveRobot();
    checkSafety();
}

Sensors World::sense() {
    if (now_ >= nextFast_) {
        nextFast_ = now_ + 0.1;
        if (!has(Fault::DoorSilent)) {
            if (!has(Fault::DoorFrozen)) sensors_.door.value = doorClosed() ? Contact::Closed : Contact::Open;
            sensors_.door.stamp = now_;
        }
        if (!has(Fault::BeamSilent)) {
            if (!has(Fault::BeamFrozen)) {
                sensors_.threshold.value.netOut = netOut_;
                sensors_.threshold.value.blocked =
                    std::any_of(dogs.begin(), dogs.end(), [](const Pet& d) { return inDoorway(d.pos); });
            }
            sensors_.threshold.stamp = now_;
        }
        auto camera = [&](Reading<PetView>& cam, Fault blind, Fault frozen, Fault silent) {
            if (has(silent)) return;
            cam.stamp = now_;
            if (has(frozen)) return;
            cam.value = {};
            if (has(blind)) return;
            for (auto& d : dogs) {
                if (rnd(0, 1) < 0.05) continue;  // ordinary missed detection
                ++cam.value.count;
                cam.value.toRobot = std::min(cam.value.toRobot, dist(d.pos, robotPos) + rnd(-0.05, 0.05));
                cam.value.toDoorway = std::min(cam.value.toDoorway, dist(d.pos, kDoorway) + rnd(-0.05, 0.05));
            }
        };
        camera(sensors_.robotCam, Fault::RobotCamBlind, Fault::RobotCamFrozen, Fault::RobotCamSilent);
        camera(sensors_.roomCam, Fault::RoomCamBlind, Fault::RoomCamFrozen, Fault::RoomCamSilent);
        for (auto& box : litter)
            if (state_ == MotionState::Running && cmd_.action == Action::LookAt &&
                dist(robotPos, placeOf(box.first)) < 0.5)
                sensors_.litter = {{box.first, box.second, litterConfidence}, now_};
        if (!tank.empty() && state_ == MotionState::Running && cmd_.action == Action::LookAt &&
            dist(robotPos, placeOf(tank)) < 0.5)
            sensors_.tank = {{tank, oldFoodInTank || poured > 0, cup_ <= 0, tankConfidence}, now_};
        if (!has(Fault::ScaleSilent)) {
            if (!has(Fault::ScaleFrozen)) sensors_.bowlGrams.value = bowl + rnd(-1, 1);
            if (has(Fault::ScaleSpikes) && rnd(0, 1) < 0.05) sensors_.bowlGrams.value += rnd(50, 3000);
            sensors_.bowlGrams.stamp = now_;
        }
    }
    if (now_ >= nextTags_) {  // tags are slow
        nextTags_ = now_ + tagPeriod;
        if (!has(Fault::TagsSilent)) {
            if (!has(Fault::TagsFrozen))
                sensors_.tagsOutside.value = int(std::count_if(dogs.begin(), dogs.end(),
                    [](const Pet& p) { return p.tagged && p.pos.y < 0; }));
            sensors_.tagsOutside.stamp = now_;
        }
    }
    if (!has(Fault::AlarmSilent)) {
        sensors_.alarm.stamp = now_;
        if (!has(Fault::AlarmFrozen)) {
            bool open = false, armed = !alarmHistory_.empty() && alarmHistory_.front().armed;
            for (auto& h : alarmHistory_) if (h.at + alarmLag <= now_) { open = h.open; armed = h.armed; }
            sensors_.alarm.value.armed = armed;
            sensors_.alarm.value.open = otherOpen;
            if (open) sensors_.alarm.value.open.push_back("patio_door");
        }
    }
    return sensors_;
}

}  // namespace sim

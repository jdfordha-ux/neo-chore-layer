#include "chores/bowl_task.hpp"

#include <algorithm>
#include <cmath>

namespace chores {

BowlTask::BowlTask(Robot& robot, Notifier& n, FeedLedger& l, std::string meal, GuardConfig g,
                   BowlConfig c)
    : notifier_(n), ledger_(l), motion_(robot, g), cfg_(c), meal_(std::move(meal)) {
    attempt_.task = "fill_bowl";
    attempt_.location = cfg_.station;
    attempt_.loadGrams = cfg_.portion;
}

void BowlTask::go(Step next, Seconds now, const std::string& label) {
    step_ = next;
    stepSince_ = now;
    attempt_.steps.emplace_back(now, label);
    switch (next) {
        case Step::ToSupply:
        case Step::ToReturn: motion_.begin({Action::GoTo, cfg_.supply}, now); break;
        case Step::PickUp: motion_.begin({Action::PickUp, cfg_.item}, now); break;
        case Step::ToBowl: motion_.begin({Action::GoTo, cfg_.station}, now); break;
        case Step::Pour: motion_.begin({Action::Pour, cfg_.station}, now); break;
        case Step::LookBefore:
        case Step::LookAfter: motion_.begin({Action::LookAt, cfg_.station}, now); break;
        case Step::PutBack: motion_.begin({Action::PutBack, cfg_.item}, now); break;
        default: break;
    }
}

Outcome BowlTask::finish(Seconds now, Outcome o, const std::string& cause) {
    motion_.cancel();
    step_ = Step::Finished;
    attempt_.ended = now;
    attempt_.outcome = o;
    attempt_.cause = cause;
    attempt_.dogHolds = motion_.holds();
    attempt_.humanNeeded = o != Outcome::Success;
    attempt_.steps.emplace_back(now, std::string(toString(o)) + ": " + cause);
    if (o != Outcome::Success) notifier_.notify(cfg_.station + " (" + meal_ + "): " + cause);
    return o;
}

// A usable photo is of this tank, clear enough, and taken on this visit.
bool BowlTask::tankSeen(const Sensors& s) const {
    return s.tank.stamp >= stepSince_ && s.tank.value.tank == cfg_.station &&
           s.tank.value.confidence >= cfg_.minConfidence;
}

void BowlTask::startPour(Seconds now) {
    // Written before pouring, so a crash from here on can't refeed.
    if (!ledger_.set(meal_, FeedLedger::State::Started)) {
        finish(now, Outcome::NeedsHuman, "could not record the meal; did not pour");
        return;
    }
    attempt_.mayHaveServed = true;
    go(Step::Pour, now, "pour");
}

// Only settled weights count, so a paw or nose on the bowl is ignored.
void BowlTask::trackScale(Seconds now, const Sensors& s) {
    if (!s.bowlGrams.fresh(now, cfg_.scaleMaxAge)) { settled_ = false; bandSince_ = -1; return; }
    const double g = s.bowlGrams.value;
    if (bandSince_ < 0 || std::fabs(g - band_) > cfg_.stableBand) { band_ = g; bandSince_ = now; }
    settled_ = now - bandSince_ >= cfg_.stableFor;
    if (settled_) settledPeak_ = std::max(settledPeak_, g);
}

Outcome BowlTask::tick(Seconds now, const Sensors& s) {
    if (step_ == Step::Finished) return attempt_.outcome;
    if (!began_) {
        began_ = true;
        attempt_.started = now;
        go(Step::Preflight, now, "check ledger and scale");
        switch (ledger_.get(meal_)) {
            case FeedLedger::State::Done:
                return finish(now, Outcome::Refused, "this meal was already served");
            case FeedLedger::State::Started:
                return finish(now, Outcome::Refused,
                              "this meal was started earlier and never confirmed; check the bowl");
            case FeedLedger::State::None: break;
        }
    }
    const bool scale = cfg_.confirm == BowlConfig::Confirm::Scale;
    if (scale) trackScale(now, s);

    using R = GuardedMotion::Result;
    if (step_ == Step::Preflight) {
        if (!scale) {
            go(Step::ToSupply, now, "walk to supply");
        } else if (settled_) {
            if (s.bowlGrams.value > cfg_.alreadyFull)
                return finish(now, Outcome::Refused, "bowl still has food in it");
            go(Step::ToSupply, now, "walk to supply");
        } else if (now - stepSince_ > cfg_.scaleWait) {
            return finish(now, Outcome::Refused, "bowl scale is not giving a steady reading");
        }
        return Outcome::Running;
    }

    if (step_ == Step::Verify) {
        const double added = settledPeak_ - before_;
        const double low = cfg_.portion * (1 - cfg_.tolerance);
        const double high = cfg_.portion * (1 + cfg_.tolerance);
        if (settled_ && added >= low && added <= high) {
            if (!ledger_.set(meal_, FeedLedger::State::Done))
                return finish(now, Outcome::NeedsHuman, "meal served but could not be recorded");
            go(Step::ToReturn, now, "portion confirmed, return cup");
        } else if (now - stepSince_ > cfg_.scaleWait) {
            // Never pour again: a wrong scale would turn that into overfeeding.
            return finish(now, Outcome::NeedsHuman,
                          "poured, but the scale shows " + std::to_string(int(std::lround(added))) +
                              " g added instead of " + std::to_string(int(cfg_.portion)) + " g");
        }
        return Outcome::Running;
    }

    const R r = motion_.tick(now, s);
    if (r == R::Failed || r == R::GaveUp) {
        static const char* kWhat[] = {"", "reach the supply", "pick up the cup", "reach the feeding spot",
                                      "look at the tank", "pour", "look at the tank", "", "return the cup", "put the cup away", ""};
        const std::string served =
            step_ == Step::ToReturn || step_ == Step::PutBack ? "meal served, but " : "";
        return finish(now, Outcome::NeedsHuman,
                      served + "could not " + kWhat[int(step_)] + ": " + motion_.why());
    }
    if (r != R::Done) return Outcome::Running;

    switch (step_) {
        case Step::ToSupply: go(Step::PickUp, now, "pick up cup"); break;
        case Step::PickUp: go(Step::ToBowl, now, "walk to bowl"); break;
        case Step::ToBowl:
            if (!scale) { go(Step::LookBefore, now, "check tank for old food"); break; }
            if (!settled_) {
                return finish(now, Outcome::NeedsHuman, "bowl scale is not steady; did not pour");
            }
            before_ = settledPeak_ = s.bowlGrams.value;
            startPour(now);
            break;
        case Step::LookBefore:
            if (!tankSeen(s)) return finish(now, Outcome::NeedsHuman, "could not see the tank clearly; did not pour");
            if (s.tank.value.foodInWater)
                return finish(now, Outcome::NeedsHuman, "old food is still in the tank; did not pour");
            startPour(now);
            break;
        case Step::Pour:
            if (scale) go(Step::Verify, now, "check weight");
            else go(Step::LookAfter, now, "check the cup is empty");
            break;
        case Step::LookAfter:
            // Never tip again: an unclear photo would turn that into overfeeding.
            if (!tankSeen(s) || !s.tank.value.cupEmpty)
                return finish(now, Outcome::NeedsHuman, "poured, but could not confirm it by camera");
            if (!ledger_.set(meal_, FeedLedger::State::Done))
                return finish(now, Outcome::NeedsHuman, "meal served but could not be recorded");
            go(Step::ToReturn, now, "cup is empty, return it");
            break;
        case Step::ToReturn: go(Step::PutBack, now, "put cup away"); break;
        case Step::PutBack: return finish(now, Outcome::Success,
                                          scale ? "portion confirmed by scale" : "cup seen empty at the tank");
        default: break;
    }
    return attempt_.outcome;
}

}  // namespace chores

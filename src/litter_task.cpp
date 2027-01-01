#include "chores/litter_task.hpp"

namespace chores {

LitterTask::LitterTask(Robot& r, Notifier& n, std::vector<std::string> boxes, GuardConfig g, LitterConfig c)
    : robot_(r), notifier_(n), motion_(r, g), boxes_(std::move(boxes)), cfg_(c) {
    attempt_.task = "check_litter";
    attempt_.location = "litter_boxes";
}

void LitterTask::next(Seconds now) {
    looking_ = false;
    if (verdicts_.size() == boxes_.size()) return;
    const std::string& box = boxes_[verdicts_.size()];
    attempt_.steps.emplace_back(now, "walk to " + box);
    motion_.begin({Action::GoTo, box}, now);
}

Outcome LitterTask::finish(Seconds now, bool linkLost) {
    std::string scoop, unknown;
    verdicts_.resize(boxes_.size(), Verdict::Unknown);
    for (size_t i = 0; i < boxes_.size(); ++i) {
        std::string* list = verdicts_[i] == Verdict::NeedsScooping ? &scoop
                            : verdicts_[i] == Verdict::Unknown     ? &unknown : nullptr;
        if (list) *list += (list->empty() ? "" : ", ") + boxes_[i];
    }
    std::string text = linkLost ? "lost connection to robot. " : "";
    if (!scoop.empty()) text += "needs scooping: " + scoop + ". ";
    if (!unknown.empty()) text += "couldn't tell, please look: " + unknown + ". ";
    if (!text.empty()) text.pop_back();
    attempt_.ended = now;
    attempt_.dogHolds = motion_.holds();
    attempt_.humanNeeded = !text.empty();
    attempt_.cause = text.empty() ? "all boxes clean" : text;
    // A finished round is a success even when a box is dirty: the job is to report.
    attempt_.outcome = unknown.empty() ? Outcome::Success : Outcome::NeedsHuman;
    attempt_.steps.emplace_back(now, attempt_.cause);
    if (!text.empty()) notifier_.notify("Litter check: " + text);
    return attempt_.outcome;
}

Outcome LitterTask::tick(Seconds now, const Sensors& s) {
    if (attempt_.outcome != Outcome::Running) return attempt_.outcome;
    if (!began_) { began_ = true; attempt_.started = now; next(now); }
    if (verdicts_.size() == boxes_.size()) return finish(now, false);

    using R = GuardedMotion::Result;
    const R r = motion_.tick(now, s);
    if (r == R::Running) return Outcome::Running;
    if (robot_.state() == MotionState::LinkLost) return finish(now, true);
    const std::string& box = boxes_[verdicts_.size()];
    if (r == R::Done && !looking_) {
        looking_ = true;
        lookSince_ = now;
        attempt_.steps.emplace_back(now, "look at " + box);
        motion_.begin({Action::LookAt, box}, now);
        return Outcome::Running;
    }
    // The photo must be of this box and taken on this visit.
    const LitterView& v = s.litter.value;
    const bool usable = r == R::Done && s.litter.stamp >= lookSince_ && v.box == box &&
                        v.confidence >= cfg_.minConfidence;
    verdicts_.push_back(!usable                 ? Verdict::Unknown
                        : v.clumps >= cfg_.scoopAt ? Verdict::NeedsScooping : Verdict::Clean);
    next(now);
    return Outcome::Running;
}

}  // namespace chores

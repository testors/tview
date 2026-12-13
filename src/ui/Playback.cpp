#include "Playback.h"
#include "core/Frames.h"
#include "core/Store.h"

#include <algorithm>
#include <chrono>

Playback::Playback() {
    timer_.SetOwner(this);
    Bind(wxEVT_TIMER, [this](wxTimerEvent &) {
        auto action = std::move(timerAction_);
        timerAction_ = nullptr;
        if (action) action();
    });
}

Playback::~Playback() {
    ++generation_;
    timer_.Stop();
    // Jobs post back to this handler; wait for them before it goes away.
    queue_.shutdown();
}

bool Playback::autoplay() { return Store::flag("autoPlay", true); }

int Playback::count() const { return sequence_ ? sequence_->count() : 0; }

double Playback::now() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

void Playback::cancelPending() {
    ++generation_;
    queue_.clear();
    timer_.Stop();
    timerAction_ = nullptr;
}

void Playback::select(const std::shared_ptr<FrameSequence> &sequence) {
    if (sequence_ == sequence) return;
    cancelPending();
    sequence_ = sequence;
    image_ = wxImage();
    ++version_;
    index_ = 0;
    displayedIndex_ = 0;
    completedLoops_ = 0;
    playing_ = sequence != nullptr && autoplay();
    scheduleNext(now());
}

void Playback::atDeadline(double deadline, std::function<void()> action) {
    const double remaining = deadline - now();
    if (remaining <= 0) {
        action();
        return;
    }
    timerAction_ = std::move(action);
    timer_.StartOnce(std::max(1, int(remaining * 1000 + 0.5)));
}

void Playback::scheduleNext(double frameStart) {
    if (!playing_ || !sequence_) return;
    const double deadline = std::max(now(), frameStart + sequence_->delay(index_));
    const int next = (index_ + 1) % sequence_->count();
    if (next == 0) {
        ++completedLoops_;
        if (sequence_->loops() > 0 && completedLoops_ >= sequence_->loops()) {
            const int token = generation_;
            atDeadline(deadline, [this, token] {
                if (generation_ != token) return;
                playing_ = false;
                if (changed) changed();
            });
            return;
        }
    }
    decode(next, deadline);
}

void Playback::toggle() {
    if (!sequence_) return;
    cancelPending();
    playing_ = !playing_;
    completedLoops_ = 0;
    if (playing_ && index_ == count() - 1) decode(0);
    else if (displayedIndex_ != index_) decode(index_);
    else scheduleNext(now());
    if (changed) changed();
}

void Playback::seek(int target) {
    if (count() == 0) return;
    cancelPending();
    playing_ = false;
    index_ = std::clamp(target, 0, count() - 1);
    decode(index_);
}

void Playback::decode(int target, double deadline) {
    if (!sequence_) return;
    const int token = generation_;
    std::shared_ptr<FrameSequence> sequence = sequence_;
    // The destructor waits for the queue, so `this` outlives every job.
    queue_.post([this, sequence, target, token, deadline] {
        const wxImage frame = sequence->frame(target);
        CallAfter([this, frame, target, token, deadline] {
            if (generation_ != token) return;
            atDeadline(deadline, [this, frame, target, token, deadline] {
                if (generation_ != token) return;
                image_ = frame;
                ++version_;
                index_ = target;
                displayedIndex_ = target;
                if (changed) changed();
                if (generation_ == token) scheduleNext(deadline > 0 ? deadline : now());
            });
        });
    });
}

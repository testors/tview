#pragma once

#include "core/TaskQueue.h"

#include <wx/event.h>
#include <wx/image.h>
#include <wx/timer.h>
#include <functional>
#include <memory>

class FrameSequence;

// Plays an animation. At most one upcoming frame is decoded ahead; its presentation deadline
// starts when the current frame appears, so slow decodes do not stretch every frame.
class Playback : public wxEvtHandler {
public:
    Playback();
    ~Playback() override;

    static bool autoplay();

    void select(const std::shared_ptr<FrameSequence> &sequence);
    void toggle();
    void seek(int target);

    int index() const { return index_; }
    bool playing() const { return playing_; }
    const wxImage &image() const { return image_; }
    // Changes whenever a new frame is shown, so drawing caches can tell frames apart.
    unsigned long long frameVersion() const { return version_; }
    int count() const;
    const FrameSequence *sequence() const { return sequence_.get(); }

    std::function<void()> changed;

private:
    void cancelPending();
    void atDeadline(double deadline, std::function<void()> action);
    void scheduleNext(double frameStart);
    void decode(int target, double deadline = 0);
    static double now();

    TaskQueue queue_{1};
    wxTimer timer_;
    std::function<void()> timerAction_;
    std::shared_ptr<FrameSequence> sequence_;
    int generation_ = 0;
    int completedLoops_ = 0;
    int displayedIndex_ = 0;
    int index_ = 0;
    bool playing_ = false;
    wxImage image_;
    unsigned long long version_ = 0;
};

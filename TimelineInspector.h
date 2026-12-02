#pragma once

#include "TimelineProject.h"

#include <QWidget>

#include <functional>
#include <memory>

// Inspector controls edit a copy of the selection. The workspace commits each update through undo.
class TimelineInspector final : public QWidget
{
public:
    explicit TimelineInspector(QWidget* parent = nullptr);
    ~TimelineInspector() override;

    void showClip(const TimelineProject::Clip* clip, int playhead, bool editable, double fps);

    std::function<void(const TimelineLook::Effects&)> applyEffects;
    std::function<void(int gain, int fadeIn, int fadeOut)> applyAudio;
    std::function<void(int preset)> applyTitlePreset;
    std::function<void()> editTransform, editText;
    std::function<void(int frame)> seek;

private:
    struct Controls;
    std::unique_ptr<Controls> controls;
};

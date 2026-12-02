#pragma once

#include "TimelineProject.h"

#include <optional>

class QWidget;

namespace TimelineEffectDialogs {

struct Title
{
    QString text;
    TimelineProject::TitleStyle style;
};

std::optional<Title> editTitle(QWidget& parent, const Title& current = {});
std::optional<TimelineProject::VideoTransform> editVideo(QWidget& parent, const TimelineProject::VideoTransform& current);

} // namespace TimelineEffectDialogs

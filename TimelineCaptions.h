#pragma once

#include "TimelineProject.h"

#include <optional>

namespace TimelineCaptions {

struct Cue { int start; int end; QString text; };

std::optional<QList<Cue>> readSrt(const QString& path, const TimelineProject::Format& format, QString& error);
bool writeSrt(const QString& path, const TimelineProject& project, QString& error);

} // namespace TimelineCaptions

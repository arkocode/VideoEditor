#pragma once

#include "TimelineProject.h"

#include <optional>
#include <functional>

class QWidget;

namespace TimelineExport {

struct ExportFormat
{
    const char* extension;
    const char* muxer;
    const char* videoEncoder;
    const char* audioEncoder;
    const char* videoCodec;

    bool audioOnly() const { return videoEncoder == nullptr; }
};

struct ExportSettings
{
    TimelineProject::Format output;
    ExportFormat format;
    int videoBitrate;
    int audioBitrate;
    bool markedRangeOnly;
    bool burnCaptions = true;
    bool toneMapHdr = false;
};

std::optional<ExportSettings> exportSettings(QWidget& parent, const TimelineProject::Format& timeline, bool hasRange,
                                              bool hasCaptions = false);
// Builds a private render graph. The destination appears only after the result is verified.
QString renderExport(const TimelineProject& project, const ExportSettings& settings, const QString& destination,
                     const std::function<void(int)>& progress = {});
QString renderPng(const TimelineProject& project, int frame, const QString& destination);

} // namespace TimelineExport

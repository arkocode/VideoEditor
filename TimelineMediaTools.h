#pragma once

#include <QString>

namespace TimelineMediaTools {

bool ffmpegAvailable();
// Transcodes HDR to a lossless, color-tagged SDR intermediate. SDR returns the original path.
QString toneMap(const QString& input, const QString& output, QString& error);
QString proxyPath(const QString& input);
bool makeProxy(const QString& input, const QString& output, QString& error);

} // namespace TimelineMediaTools

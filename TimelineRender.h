#pragma once

#include "TimelineProject.h"

#include <Mlt.h>
#include <QHash>
#include <QImage>
#include <QTransform>

#include <array>
#include <memory>
#include <optional>

namespace TimelineRender {

using ImageTransform = TimelineProject::ImageTransform;

// The preview passes a transient drag state through a single synchronously rendered frame.
struct ImageDraft
{
    int track;
    int clip;
    ImageTransform transform;
};

struct RenderOptions
{
    bool burnCaptions = true;
    bool allowOriginalFallback = true;
    QHash<QString, QString> media;
    bool audioOnly = false;
};

void configureProfile(Mlt::Profile& profile, const TimelineProject::Format& format);
Mlt::Producer openMedia(Mlt::Profile& profile, const QString& filename);
std::optional<TimelineProject::Format> videoFormat(Mlt::Profile& probe, const QString& filename);
bool isImageFile(const QString& path);
std::unique_ptr<Mlt::Producer> makeSequence(Mlt::Profile& profile, const TimelineProject& project,
                                            QHash<QString, QSize>* imageSizes = nullptr, const RenderOptions& options = {});
QImage previewImage(mlt_frame frame, const QSize& dimensions);
QImage renderFrame(Mlt::Producer& sequence, int position, const QSize& dimensions, ImageDraft* draft = nullptr);
std::array<float, 2> stereoPeaks(const void* data, mlt_audio_format format, int samples, int channels);
QList<float> readWaveform(const QString& path, const TimelineProject::Format& format);

QString overlayKey(const TimelineProject::Clip& clip);
QRectF imageBox(const ImageTransform& transform, const QSizeF& canvasSize);
QRectF fittedImageBox(const ImageTransform& transform, const QSize& source, const QSizeF& canvasSize);
QTransform aroundImageCenter(const QRectF& box, double rotation);

} // namespace TimelineRender

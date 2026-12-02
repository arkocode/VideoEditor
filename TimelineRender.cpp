#include "TimelineRender.h"

#include <QFileInfo>
#include <QImageReader>
#include <QPainter>
#include <QThread>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numeric>

namespace TimelineRender {

void configureProfile(Mlt::Profile& profile, const TimelineProject::Format& format)
{
    // The same explicit profile makes source lengths agree across import, playback, and export.
    profile.set_frame_rate(format.rateNumerator, format.rateDenominator);
    profile.set_width(format.width);
    profile.set_height(format.height);
    profile.set_progressive(1);
    profile.set_sample_aspect(format.sampleAspectNumerator, format.sampleAspectDenominator);
    // Display aspect includes the source's pixel shape, which can differ from its raster aspect.
    const int displayWidth = format.width * format.sampleAspectNumerator;
    const int displayHeight = format.height * format.sampleAspectDenominator;
    const int factor = std::gcd(displayWidth, displayHeight);
    profile.set_display_aspect(displayWidth / factor, displayHeight / factor);
    profile.set_colorspace(format.colorspace);
    profile.set_explicit(1);
}

Mlt::Producer openMedia(Mlt::Profile& profile, const QString& filename)
{
    // Force the file decoder while letting MLT attach its audio and video normalizers.
    const QByteArray resource = "avformat:" + filename.toUtf8();
    return Mlt::Producer(profile, "loader", resource.constData());
}

std::optional<TimelineProject::Format> videoFormat(Mlt::Profile& probe, const QString& filename)
{
    auto source = openMedia(probe, filename);
    if (!source.is_valid() || source.get_length() <= 0 || source.probe()
        || source.get_int("meta.media.width") <= 0 || source.get_int("meta.media.height") <= 0
        || source.get_int("meta.media.frame_rate_num") <= 0 || source.get_int("meta.media.frame_rate_den") <= 0
        || source.get_int("meta.media.sample_aspect_num") <= 0 || source.get_int("meta.media.sample_aspect_den") <= 0) {
        return std::nullopt;
    }

    Mlt::Profile native;
    native.from_producer(source);
    // The H.264 output uses 4:2:0, which needs even dimensions.
    const int width = native.width() + native.width() % 2;
    const int height = native.height() + native.height() % 2;
    return TimelineProject::Format{width, height, native.frame_rate_num(), native.frame_rate_den(),
                                   native.sample_aspect_num(), native.sample_aspect_den(), native.colorspace()};
}

bool isImageFile(const QString& path)
{
    const auto extension = QFileInfo(path).suffix().toLower().toLatin1();
    return QImageReader::supportedImageFormats().contains(extension);
}

using TimelineTrack = TimelineProject::Track;

using Dialogue = QList<QPair<int, int>>;

bool attachTrackAudio(Mlt::Playlist& playlist, const TimelineTrack& track, bool audible, const Dialogue& dialogue, int ramp)
{
    mlt_filter filter = mlt_filter_new();
    if (!filter)
        return false;
    auto properties = MLT_FILTER_PROPERTIES(filter);
    mlt_properties_set_int(properties, "audible", audible);
    mlt_properties_set_int(properties, "duckRamp", ramp);
    mlt_properties_set_data(properties, "dialogue", new Dialogue(track.duck ? dialogue : Dialogue{}), 0,
                            [](void* data) { delete static_cast<Dialogue*>(data); }, nullptr);
    mlt_properties_set_data(properties, "track", new TimelineTrack(track), 0,
                            [](void* data) { delete static_cast<TimelineTrack*>(data); }, nullptr);
    filter->process = [](mlt_filter self, mlt_frame frame) {
        const auto properties = MLT_FILTER_PROPERTIES(self);
        const auto& lane = *static_cast<const TimelineTrack*>(mlt_properties_get_data(properties, "track", nullptr));
        const int timelineFrame = mlt_frame_get_position(frame);
        const int index = lane.clipAt(timelineFrame);
        if (index < 0 || !lane.clips.at(index).hasAudio())
            return frame;
        const auto& clip = lane.clips.at(index);
        const auto& dialogue = *static_cast<const Dialogue*>(mlt_properties_get_data(properties, "dialogue", nullptr));
        if (mlt_properties_get_int(properties, "audible") && clip.volume == 100 && clip.fadeIn == 0 && clip.fadeOut == 0
            && lane.gain == 100 && lane.pan == 0 && dialogue.isEmpty())
            return frame;
        // An outer playlist can rewrite its own clip-position metadata during a range export.
        mlt_properties_set_int(MLT_FRAME_PROPERTIES(frame), "editor.trackAudioPosition", timelineFrame - clip.startFrame);
        mlt_frame_push_audio(frame, const_cast<TimelineProject::Clip*>(&clip));
        mlt_frame_push_audio(frame, self);
        mlt_frame_push_audio(frame, reinterpret_cast<void*>(+[](mlt_frame current, void** buffer, mlt_audio_format* format,
                                                               int* frequency, int* channels, int* count) {
            const auto filters = MLT_FILTER_PROPERTIES(static_cast<mlt_filter>(mlt_frame_pop_audio(current)));
            const auto& clip = *static_cast<const TimelineProject::Clip*>(mlt_frame_pop_audio(current));
            const auto& lane = *static_cast<const TimelineTrack*>(mlt_properties_get_data(filters, "track", nullptr));
            const auto& dialogue = *static_cast<const Dialogue*>(mlt_properties_get_data(filters, "dialogue", nullptr));
            *format = mlt_audio_f32le;
            const int error = mlt_frame_get_audio(current, buffer, format, frequency, channels, count);
            if (error || !*buffer || *format != mlt_audio_f32le || *count <= 0 || *channels <= 0)
                return error;
            const int size = mlt_audio_format_size(*format, *count, *channels);
            auto* adjusted = static_cast<float*>(mlt_pool_alloc(size));
            if (!adjusted)
                return 1;
            const auto* original = static_cast<const float*>(*buffer);
            const bool audible = mlt_properties_get_int(filters, "audible") != 0;
            const float volume = audible ? clip.volume * lane.gain / 10'000.0f : 0.0f;
            const int position = mlt_properties_get_int(MLT_FRAME_PROPERTIES(current), "editor.trackAudioPosition");
            const int timelineFrame = clip.startFrame + position;
            const auto ramp = qMax(1, mlt_properties_get_int(filters, "duckRamp"));
            // Only spans near the current frame affect gain. Transitions ramp at both boundaries.
            const auto near = [&](double time) {
                double gain = 1;
                for (const auto& range : dialogue) {
                    if (time >= range.first - ramp && time <= range.second + ramp) {
                        const double distance = qMax(0.0, qMax(range.first - time, time - range.second));
                        gain = qMin(gain, 0.35 + 0.65 * distance / ramp);
                    }
                }
                return gain;
            };
            const double duckStart = near(timelineFrame);
            const double duckEnd = near(timelineFrame + 1.0);
            const float leftPan = 1.0f - qMax(0, lane.pan) / 100.0f;
            const float rightPan = 1.0f - qMax(0, -lane.pan) / 100.0f;
            const int fadeIn = qMin(clip.fadeIn, clip.length());
            const int fadeOut = qMin(clip.fadeOut, clip.length());
            for (int sample = 0; sample < *count; ++sample) {
                // Ramp within a frame as well, so neighboring audio buffers meet smoothly.
                const double time = position + static_cast<double>(sample) / *count;
                const double leading = fadeIn > 0 ? qBound(0.0, time / fadeIn, 1.0) : 1.0;
                const double trailing = fadeOut > 0 ? qBound(0.0, (clip.length() - time) / fadeOut, 1.0) : 1.0;
                const double across = static_cast<double>(sample) / *count;
                const float gain = volume * static_cast<float>(leading * trailing * (duckStart + across * (duckEnd - duckStart)));
                for (int channel = 0; channel < *channels; ++channel) {
                    const int at = sample * *channels + channel;
                    const float pan = *channels < 2 ? 1.0f : channel == 0 ? leftPan : channel == 1 ? rightPan : 1.0f;
                    adjusted[at] = original[at] * gain * pan;
                }
            }
            mlt_frame_set_audio(current, adjusted, *format, size, mlt_pool_release);
            *buffer = adjusted;
            return 0;
        }));
        return frame;
    };
    const bool attached = mlt_service_attach(playlist.get_service(), filter) == 0;
    mlt_filter_close(filter);
    return attached;
}

QImage applyLook(QImage image, const TimelineLook::Effects& effects)
{
    if (!effects.hasColor() && !effects.hasFilters())
        return image;
    image = image.convertToFormat(QImage::Format_RGBA8888);
    const int blur = effects.filtersEnabled && effects.blurEnabled ? effects.blur : 0;
    const int sharp = effects.filtersEnabled && effects.sharpenEnabled ? effects.sharpen : 0;
    const auto soften = [&](int divisor) {
        // A downsample and smooth upscale approximates blur with bounded work per frame.
        return image.scaled(qMax(1, image.width() / divisor), qMax(1, image.height() / divisor),
                               Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
            .scaled(image.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_RGBA8888);
    };
    const QImage softened = blur ? soften(2 + blur / 8) : QImage{};
    const QImage detail = sharp ? soften(2) : QImage{};
    const double gain = effects.colorEnabled ? std::exp2(effects.exposure / 50.0) : 1;
    const double contrast = effects.colorEnabled ? 1 + effects.contrast / 100.0 : 1;
    const double saturation = effects.colorEnabled ? 1 + effects.saturation / 100.0 : 1;
    const double temperature = effects.colorEnabled ? effects.temperature * 0.6 : 0;
    const double tint = effects.colorEnabled ? effects.tint * 0.4 : 0;
    const double vignette = effects.filtersEnabled && effects.vignetteEnabled ? effects.vignette / 100.0 : 0;
    const double blurMix = blur / 100.0;
    const double sharpenMix = sharp / 100.0;
    const double xScale = 2.0 / qMax(1, image.width() - 1);
    const double yScale = 2.0 / qMax(1, image.height() - 1);
    for (int y = 0; y < image.height(); ++y) {
        auto* pixel = image.scanLine(y);
        const auto* base = softened.isNull() ? nullptr : softened.constScanLine(y);
        const auto* fine = detail.isNull() ? nullptr : detail.constScanLine(y);
        const double dy = y * yScale - 1;
        for (int x = 0; x < image.width(); ++x, pixel += 4) {
            double r = pixel[0], g = pixel[1], b = pixel[2];
            const auto filter = [&](double value, int channel) {
                const int offset = 4 * x + channel;
                return value + (base ? blurMix * (base[offset] - value) : 0) + (fine ? sharpenMix * (value - fine[offset]) : 0);
            };
            r = filter(r, 0);
            g = filter(g, 1);
            b = filter(b, 2);
            const double luminance = 0.2126 * r + 0.7152 * g + 0.0722 * b;
            const double dx = x * xScale - 1;
            const double shade = 1 - vignette * qBound(0.0, (dx * dx + dy * dy - 0.2) / 1.8, 1.0);
            const auto channel = [&](double value, double balance) {
                const double adjusted = ((luminance + (value - luminance) * saturation) * gain - 128) * contrast + 128 + balance;
                return static_cast<uchar>(qBound(0.0, adjusted * shade, 255.0));
            };
            pixel[0] = channel(r, temperature + tint / 2);
            pixel[1] = channel(g, -tint);
            pixel[2] = channel(b, -temperature + tint / 2);
        }
    }
    return image;
}

bool attachVideoTransform(Mlt::Producer& source, qreal displayAspect, qreal pixelAspect, bool fill,
                          const TimelineProject::Clip& clip)
{
    if (source.probe())
        return false;
    const auto width = source.get_int("meta.media.width");
    const auto height = source.get_int("meta.media.height");
    const auto numerator = source.get_int("meta.media.sample_aspect_num");
    const auto denominator = source.get_int("meta.media.sample_aspect_den");
    if (width <= 0 || height <= 0 || numerator <= 0 || denominator <= 0)
        return true;
    const double aspect = static_cast<double>(width) / height * numerator / denominator;
    if (std::abs(aspect - displayAspect) < 0.001 && clip.video == TimelineProject::VideoTransform{} && !clip.effects.active())
        return true;
    mlt_filter filter = mlt_filter_new();
    if (!filter)
        return false;
    mlt_properties_set_double(MLT_FILTER_PROPERTIES(filter), "sourceAspect", aspect);
    mlt_properties_set_double(MLT_FILTER_PROPERTIES(filter), "pixelAspect", pixelAspect);
    mlt_properties_set_double(MLT_FILTER_PROPERTIES(filter), "canvasAspect", displayAspect);
    mlt_properties_set_int(MLT_FILTER_PROPERTIES(filter), "fill", fill);
    mlt_properties_set_data(MLT_FILTER_PROPERTIES(filter), "clip", new TimelineProject::Clip(clip), 0,
        [](void* data) { delete static_cast<TimelineProject::Clip*>(data); }, nullptr);
    filter->process = [](mlt_filter self, mlt_frame frame) {
        // A playlist can rebase frame numbering downstream. Capture the producer clock here.
        mlt_properties_set_int(MLT_FRAME_PROPERTIES(frame), "editor.motionFrame", mlt_frame_get_position(frame));
        mlt_frame_push_service(frame, self);
        mlt_frame_push_get_image(frame, +[](mlt_frame current, uint8_t** pixels, mlt_image_format* format,
                                            int* width, int* height, int) {
            const auto props = MLT_FILTER_PROPERTIES(static_cast<mlt_filter>(mlt_frame_pop_service(current)));
            *format = mlt_image_rgba;
            const int error = mlt_frame_get_image(current, pixels, format, width, height, 0);
            if (error || !*pixels || *format != mlt_image_rgba || *width <= 0 || *height <= 0)
                return error;
            const double pixelAspect = mlt_properties_get_double(props, "pixelAspect");
            const double sourceAspect = mlt_properties_get_double(props, "sourceAspect") / pixelAspect;
            const double canvasAspect = mlt_properties_get_double(props, "canvasAspect") / pixelAspect;
            const QSizeF size(*width, *height);
            const QSizeF fitted = QSizeF(sourceAspect, 1).scaled(size, Qt::KeepAspectRatio);
            const QSizeF canvas = QSizeF(canvasAspect, 1).scaled(size, Qt::KeepAspectRatio);
            const bool fill = mlt_properties_get_int(props, "fill");
            const QSizeF region = fill ? QSizeF(canvasAspect, 1).scaled(fitted, Qt::KeepAspectRatio) : fitted;
            const QSizeF layout = fill ? canvas : fitted;
            QRectF crop(QPointF((size.width() - region.width()) / 2, (size.height() - region.height()) / 2), region);
            QRectF destination(QPointF((size.width() - layout.width()) / 2, (size.height() - layout.height()) / 2), layout);
            const auto& clip = *static_cast<const TimelineProject::Clip*>(mlt_properties_get_data(props, "clip", nullptr));
            const auto& t = clip.video;
            const auto motion = TimelineLook::motionAt(clip.effects, mlt_properties_get_int(MLT_FRAME_PROPERTIES(current), "editor.motionFrame"));
            // Apply the crop to the visible picture, then position it on the project canvas.
            crop.adjust(t.cropLeft * region.width(), t.cropTop * region.height(),
                        -t.cropRight * region.width(), -t.cropBottom * region.height());
            const double scale = t.scale * motion.scale;
            destination.setSize(layout * scale);
            destination.moveCenter(QPointF(size.width() / 2 + (t.x + motion.x) * canvas.width(),
                                           size.height() / 2 + (t.y + motion.y) * canvas.height()));
            destination.adjust(t.cropLeft * layout.width() * scale, t.cropTop * layout.height() * scale,
                               -t.cropRight * layout.width() * scale, -t.cropBottom * layout.height() * scale);
            const int bytes = mlt_image_format_size(*format, *width, *height, nullptr);
            auto* buffer = static_cast<uint8_t*>(mlt_pool_alloc(bytes));
            if (!buffer)
                return 1;
            const QImage original(static_cast<const uint8_t*>(*pixels), *width, *height, *width * 4, QImage::Format_RGBA8888);
            QImage filled(buffer, *width, *height, *width * 4, QImage::Format_RGBA8888);
            filled.fill(clip.effects.animated() ? Qt::transparent : Qt::black);
            QPainter painter(&filled);
            painter.setRenderHint(QPainter::SmoothPixmapTransform);
            painter.setOpacity(motion.opacity);
            painter.setWorldTransform(aroundImageCenter(destination, motion.rotation));
            painter.drawImage(destination, applyLook(original, clip.effects), crop);
            painter.end();
            mlt_frame_set_image(current, buffer, bytes, mlt_pool_release);
            *pixels = buffer;
            return 0;
        });
        return frame;
    };
    const bool attached = mlt_service_attach(source.get_service(), filter) == 0;
    mlt_filter_close(filter);
    return attached;
}

std::unique_ptr<Mlt::Playlist> makePlaylist(Mlt::Profile& profile, const TimelineProject& project, int lane, bool audible, bool fill,
                                          const RenderOptions& options, const Dialogue& dialogue)
{
    const auto& track = project.tracks().at(lane);
    auto playlist = std::make_unique<Mlt::Playlist>(profile);
    // MLT's rate-conversion chain assumes every source has a service name.
    playlist->set("mlt_service", "playlist");
    int cursor = 0;
    int overlap = 0;
    for (int index = 0; index < track.clips.size(); ++index) {
        const auto& clip = track.clips.at(index);
        // The playlist runs end-to-end, so an unoccupied timeline interval becomes a blank entry.
        const int gap = clip.startFrame - cursor;
        if (gap > 0 && playlist->blank(gap - 1) != 0)
            return {};

        // The final compositor draws stills after MLT has produced the underlying video.
        if (clip.isOverlay()) {
            if (playlist->blank(clip.length() - 1) != 0)
                return {};
            cursor = clip.endFrame();
            continue;
        }

        // Each half of a detached clip has its own producer. Disabling a stream here affects both
        // the monitor and MP4 export, and keeps the original source file untouched.
        // Load timewarp through the normalizers. Its audio is re-clocked and needs resampling
        // before the mixer, especially when a consumer starts inside a retimed clip.
        const auto open = [&](const QString& path) {
            if (clip.speed == 1.0)
                return openMedia(profile, path);
            const QByteArray resource = "timewarp:" + QByteArray::number(clip.speed, 'g', 12) + ":avformat:" + path.toUtf8();
            return Mlt::Producer(profile, "loader", resource.constData());
        };
        const auto path = options.media.value(clip.sourcePath, clip.sourcePath);
        Mlt::Producer source = open(path);
        const int nextOverlap = project.crossfadeLength(lane, index);
        if (path != clip.sourcePath && options.allowOriginalFallback
            && (!source.is_valid() || source.get_length() < clip.outFrame + nextOverlap))
            source = open(clip.sourcePath);
        if (!source.is_valid() || source.get_length() < clip.outFrame + nextOverlap)
            return {};
        if (clip.streams == TimelineProject::Streams::VideoOnly || !audible)
            source.set("astream", -1);
        if (options.audioOnly || clip.streams == TimelineProject::Streams::AudioOnly || track.pictureHidden)
            source.set("vstream", -1);
        if (!options.audioOnly && clip.hasVideo() && !track.pictureHidden
            && (fill || clip.video != TimelineProject::VideoTransform{} || clip.effects.active())
            && !attachVideoTransform(source, profile.dar(), profile.sar(), fill, clip))
            return {};

        // MLT's last source frame is inclusive. The model's out point is exclusive.
        if (playlist->append(source, clip.inFrame, clip.outFrame + nextOverlap - 1) != 0)
            return {};
        if (overlap > 0) {
            // The outgoing producer was appended with its handle. MLT overlaps those frames with
            // the next clip's first frames, restoring the model's original playlist length.
            const int outgoing = playlist->count() - 2;
            Mlt::Transition dissolve(profile, "luma");
            Mlt::Transition audio(profile, "mix");
            audio.set("start", 0.0);
            audio.set("end", 1.0);
            const bool picture = !options.audioOnly && clip.hasVideo() && !track.pictureHidden;
            if ((picture && !dissolve.is_valid()) || !audio.is_valid()
                || playlist->mix(outgoing, overlap, picture ? &dissolve : nullptr) != 0
                || playlist->mix_add(outgoing + 1, &audio) != 0)
                return {};
        }
        overlap = nextOverlap;
        cursor = clip.endFrame();
    }
    if (playlist->get_playtime() != track.endFrame())
        return {};
    if ((track.gain != 100 || track.pan != 0 || (track.duck && !dialogue.isEmpty()) ||
        std::any_of(track.clips.cbegin(), track.clips.cend(), [audible](const auto& clip) {
            return clip.hasAudio() && (!audible || clip.volume != 100 || clip.fadeIn > 0 || clip.fadeOut > 0);
        })) && !attachTrackAudio(*playlist, track, audible, dialogue, qRound(profile.fps() * 0.12))) {
        return {};
    }
    return playlist;
}

bool attachLimiter(Mlt::Producer& sequence)
{
    auto filter = mlt_filter_new();
    if (!filter)
        return false;
    filter->process = [](mlt_filter, mlt_frame frame) {
        mlt_frame_push_audio(frame, reinterpret_cast<void*>(+[](mlt_frame frame, void** buffer, mlt_audio_format* format,
            int* frequency, int* channels, int* frames) {
            *format = mlt_audio_f32le;
            const int result = mlt_frame_get_audio(frame, buffer, format, frequency, channels, frames);
            if (result || !*buffer || *format != mlt_audio_f32le || *frames <= 0 || *channels <= 0)
                return result;
            const int bytes = mlt_audio_format_size(*format, *frames, *channels);
            const auto* input = static_cast<const float*>(*buffer);
            float peak = 0.97f;
            for (int i = 0; i < *frames * *channels; ++i)
                peak = qMax(peak, std::abs(input[i]));
            if (peak == 0.97f)
                return 0;
            auto* adjusted = static_cast<float*>(mlt_pool_alloc(bytes));
            if (!adjusted)
                return 1;
            for (int i = 0; i < *frames * *channels; ++i)
                adjusted[i] = input[i] * (0.97f / peak);
            mlt_frame_set_audio(frame, adjusted, *format, bytes, mlt_pool_release);
            *buffer = adjusted;
            return 0;
        }));
        return frame;
    };
    const bool attached = mlt_service_attach(sequence.get_service(), filter) == 0;
    mlt_filter_close(filter);
    return attached;
}

bool plantPictureMix(Mlt::Tractor& tractor, Mlt::Profile& profile, int track)
{
    auto transition = mlt_transition_new();
    if (!transition)
        return false;
    mlt_service_set_profile(MLT_TRANSITION_SERVICE(transition), profile.get_profile());
    auto properties = MLT_TRANSITION_PROPERTIES(transition);
    mlt_properties_set_int(properties, "_transition_type", 1); // Picture only. Audio has its own mix.
    mlt_properties_set_int(properties, "always_active", 1);
    transition->process = [](mlt_transition, mlt_frame lower, mlt_frame upper) {
        // The tractor retains both frames until its output is consumed.
        mlt_frame_push_frame(lower, upper);
        mlt_frame_push_get_image(lower, +[](mlt_frame frame, uint8_t** pixels, mlt_image_format* format,
            int* width, int* height, int) {
            auto upper = mlt_frame_pop_frame(frame);
            *format = mlt_image_rgba;
            const int error = mlt_frame_get_image(frame, pixels, format, width, height, 0);
            if (error || !*pixels || *format != mlt_image_rgba || *width <= 0 || *height <= 0)
                return error ? error : 1;
            uint8_t* foreground = nullptr;
            int foregroundWidth = *width, foregroundHeight = *height;
            auto foregroundFormat = mlt_image_rgba;
            if (mlt_frame_get_image(upper, &foreground, &foregroundFormat, &foregroundWidth, &foregroundHeight, 0)
                || !foreground || foregroundFormat != mlt_image_rgba || foregroundWidth <= 0 || foregroundHeight <= 0)
                return 0;
            const int bytes = mlt_image_format_size(*format, *width, *height, nullptr);
            auto* buffer = static_cast<uint8_t*>(mlt_pool_alloc(bytes));
            if (!buffer)
                return 1;
            std::memcpy(buffer, *pixels, bytes);
            QImage canvas(buffer, *width, *height, *width * 4, QImage::Format_RGBA8888);
            const QImage picture(static_cast<const uint8_t*>(foreground), foregroundWidth, foregroundHeight,
                foregroundWidth * 4, QImage::Format_RGBA8888);
            QPainter painter(&canvas);
            painter.setRenderHint(QPainter::SmoothPixmapTransform);
            painter.drawImage(canvas.rect(), picture);
            painter.end();
            mlt_frame_set_image(frame, buffer, bytes, mlt_pool_release);
            *pixels = buffer;
            return 0;
        });
        return lower;
    };
    Mlt::Transition mix(transition);
    mlt_transition_close(transition); // The wrapper now holds the C reference.
    tractor.plant_transition(mix, 0, track);
    return true;
}

QString overlayKey(const TimelineProject::Clip& clip)
{
    const auto& e = clip.effects;
    const auto look = e.hasColor() || e.hasFilters() ? QStringLiteral("|%1:%2:%3:%4:%5:%6:%7:%8:%9:%10:%11:%12:%13")
         .arg(e.colorEnabled).arg(e.filtersEnabled).arg(e.exposure).arg(e.contrast).arg(e.saturation)
         .arg(e.temperature).arg(e.tint).arg(e.blur).arg(e.sharpen).arg(e.vignette)
         .arg(e.blurEnabled).arg(e.sharpenEnabled).arg(e.vignetteEnabled) : QString{};
    if (clip.streams != TimelineProject::Streams::Title)
        return QString::number(clip.sourcePath.size()) + ':' + clip.sourcePath + look;
    const auto& t = clip.titleStyle;
    return QStringLiteral("title:%1:%2:%3:%4:%5:%6:%7:").arg(t.family.size()).arg(t.size)
        .arg(t.textColor).arg(t.backgroundColor).arg(t.bold).arg(t.italic).arg(t.alignment) + t.family
        + QString::number(clip.title.size()) + ':' + clip.title + look;
}

QImage renderTitle(const TimelineProject::Clip& clip)
{
    const auto& t = clip.titleStyle;
    QImage image(1200, 250, QImage::Format_RGBA8888);
    image.fill(QColor::fromRgba(t.backgroundColor));
    QPainter painter(&image);
    painter.setRenderHint(QPainter::TextAntialiasing);
    const QRect box(30, 12, 1140, 226);
    QFont font = painter.font();
    if (!t.family.isEmpty())
        font.setFamily(t.family);
    font.setBold(t.bold);
    font.setItalic(t.italic);
    const Qt::Alignment alignments[]{Qt::AlignLeft, Qt::AlignHCenter, Qt::AlignRight};
    const int flags = alignments[t.alignment] | Qt::AlignVCenter | Qt::TextWordWrap;
    for (int size = t.size; size >= 12; size = qMax(12, size - 4)) {
        font.setPixelSize(size);
        if (size == 12 || QFontMetrics(font).boundingRect(box, flags, clip.title).height() <= box.height())
            break;
    }
    painter.setFont(font);
    painter.setPen(QColor(0, 0, 0, 220));
    painter.drawText(box.translated(3, 4), flags, clip.title);
    painter.setPen(QColor::fromRgba(t.textColor));
    painter.drawText(box, flags, clip.title);
    return image;
}

float audioPeak(const void* data, mlt_audio_format format, int samples, int channels)
{
    if (!data || samples <= 0 || channels <= 0)
        return 0;
    float peak = 0;
    if (format == mlt_audio_float || format == mlt_audio_f32le) {
        const auto* values = static_cast<const float*>(data);
        for (int i = 0; i < samples * channels; ++i)
            peak = qMax(peak, std::abs(values[i]));
    } else if (format == mlt_audio_s16) {
        const auto* values = static_cast<const int16_t*>(data);
        for (int i = 0; i < samples * channels; ++i)
            peak = qMax(peak, std::abs(values[i] / 32768.0f));
    }
    return peak;
}

std::array<float, 2> stereoPeaks(const void* data, mlt_audio_format format, int samples, int channels)
{
    if (!data || samples <= 0 || channels <= 0)
        return {};
    if (format != mlt_audio_f32le || channels == 1) {
        const float peak = audioPeak(data, format, samples, channels);
        return {peak, peak};
    }
    std::array<float, 2> peaks{};
    const auto* values = static_cast<const float*>(data);
    for (int i = 0; i < samples; ++i) {
        peaks[0] = qMax(peaks[0], std::abs(values[i * channels]));
        peaks[1] = qMax(peaks[1], std::abs(values[i * channels + 1]));
    }
    return peaks;
}

QList<float> readWaveform(const QString& path, const TimelineProject::Format& format)
{
    Mlt::Profile profile;
    configureProfile(profile, format);
    auto source = openMedia(profile, path);
    if (!source.is_valid())
        return {};
    source.set("vstream", -1);
    const int duration = source.get_length();
    if (duration <= 0)
        return {};
    const int bins = qMin(768, duration);
    QList<float> peaks(bins, 0.0f);
    // Sample a bounded number of audio frames per file on the worker, including long sources.
    const int probes = qMin(3072, duration);
    for (int i = 0; i < probes && !QThread::currentThread()->isInterruptionRequested(); ++i) {
        const int frameNumber = static_cast<int>(static_cast<qint64>(i) * duration / probes);
        source.seek(frameNumber);
        mlt_frame frame = nullptr;
        if (mlt_service_get_frame(source.get_service(), &frame, 0) == 0 && frame) {
            auto audioFormat = mlt_audio_f32le;
            int frequency = 48000, channels = 2, samples = 0;
            void* data = nullptr;
            mlt_frame_get_audio(frame, &data, &audioFormat, &frequency, &channels, &samples);
            auto& bin = peaks[static_cast<int>(static_cast<qint64>(frameNumber) * bins / duration)];
            bin = qMax(bin, audioPeak(data, audioFormat, samples, channels));
        }
        mlt_frame_close(frame);
    }
    return peaks;
}

struct ImageLayers
{
    TimelineProject project;
    QHash<QString, QImage> images;
    qreal displayAspect;
    qreal pixelAspect;
    bool burnCaptions = true;
};


QRectF imageBox(const ImageTransform& transform, const QSizeF& canvasSize)
{
    const auto& box = transform.rect;
    return QRectF(box.x() * canvasSize.width(), box.y() * canvasSize.height(),
                  box.width() * canvasSize.width(), box.height() * canvasSize.height());
}

QRectF fittedImageBox(const ImageTransform& transform, const QSize& source, const QSizeF& canvasSize)
{
    QRectF box = imageBox(transform, canvasSize);
    if (!transform.stretch) {
        const QPointF center = box.center();
        box.setSize(QSizeF(source).scaled(box.size(), Qt::KeepAspectRatio));
        box.moveCenter(center);
    }
    return box;
}

QTransform aroundImageCenter(const QRectF& box, double rotation)
{
    QTransform transform;
    transform.translate(box.center().x(), box.center().y());
    transform.rotate(rotation);
    transform.translate(-box.center().x(), -box.center().y());
    return transform;
}

int compositeImages(mlt_frame frame, uint8_t** pixels, mlt_image_format* format,
                    int* width, int* height, int writable)
{
    const auto& layers = *static_cast<const ImageLayers*>(mlt_frame_pop_service(frame));
    QList<const TimelineProject::Clip*> visible;
    const auto& tracks = layers.project.tracks();
    const int position = mlt_properties_get_int(MLT_FRAME_PROPERTIES(frame), "editor.timelinePosition");
    const auto* draft = static_cast<const ImageDraft*>(mlt_properties_get_data(MLT_FRAME_PROPERTIES(frame), "editor.imageDraft", nullptr));
    const auto* editedClip = draft ? &tracks.at(draft->track).clips.at(draft->clip) : nullptr;
    // Start at the top. A normal video clip covers all stills below it, while audio never does.
    for (auto track = tracks.crbegin(); track != tracks.crend(); ++track) {
        if (track->pictureHidden)
            continue;
        const int index = track->clipAt(position);
        if (index < 0)
            continue;
        const auto& clip = track->clips.at(index);
        if (clip.isOverlay() && (!clip.caption || layers.burnCaptions))
            visible.append(&clip);
        else if (clip.hasVideo())
            break;
    }
    if (visible.isEmpty())
        return mlt_frame_get_image(frame, pixels, format, width, height, writable);

    *format = mlt_image_rgba;
    const int error = mlt_frame_get_image(frame, pixels, format, width, height, 0);
    if (error || !*pixels || *format != mlt_image_rgba || *width <= 0 || *height <= 0)
        return 1;

    // Paint into a private MLT-owned copy. The decoder can reuse its original frame buffer.
    const int size = mlt_image_format_size(*format, *width, *height, nullptr);
    auto* result = static_cast<uint8_t*>(mlt_pool_alloc(size));
    if (!result)
        return 1;
    std::memcpy(result, *pixels, size);
    QImage canvas(result, *width, *height, *width * 4, QImage::Format_RGBA8888);
    QPainter painter(&canvas);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    // A different export aspect may pad the picture. Anchor overlays to that fitted timeline
    // canvas so a square export keeps graphics in the same place relative to the video.
    const auto fit = QSizeF(layers.displayAspect, 1.0).scaled(*width * layers.pixelAspect, *height, Qt::KeepAspectRatio);
    const QSizeF contentSize(fit.width() / layers.pixelAspect, fit.height());
    const QPointF contentOrigin((*width - contentSize.width()) / 2, (*height - contentSize.height()) / 2);
    painter.setClipRect(QRectF(contentOrigin, contentSize));
    painter.translate(contentOrigin);
    painter.scale(1 / layers.pixelAspect, 1);
    for (auto item = visible.crbegin(); item != visible.crend(); ++item) {
        const auto& clip = **item;
        const auto& image = layers.images.constFind(overlayKey(clip)).value();
        const auto& transform = &clip == editedClip ? draft->transform : clip.image;
        QRectF box = fittedImageBox(transform, image.size(), fit);
        const auto motion = TimelineLook::motionAt(clip.effects, clip.inFrame + position - clip.startFrame);
        const auto center = box.center() + QPointF(motion.x * fit.width(), motion.y * fit.height());
        box.setSize(box.size() * motion.scale);
        box.moveCenter(center);
        painter.save();
        painter.setOpacity(motion.opacity);
        painter.setWorldTransform(aroundImageCenter(box, transform.rotation + motion.rotation), true);
        painter.drawImage(box, image);
        painter.restore();
    }
    painter.end();
    mlt_frame_set_image(frame, result, size, mlt_pool_release);
    *pixels = result;
    return 0;
}

bool attachImages(Mlt::Producer& producer, std::unique_ptr<ImageLayers> layers)
{
    mlt_filter filter = mlt_filter_new();
    if (!filter)
        return false;
    auto destroyLayers = [](void* data) { delete static_cast<ImageLayers*>(data); };
    mlt_properties_set_data(MLT_FILTER_PROPERTIES(filter), "layers", layers.release(), 0, destroyLayers, nullptr);
    filter->process = [](mlt_filter self, mlt_frame frame) {
        // A consumer can rebase a cut to frame zero. Preserve the timeline position for overlays.
        mlt_properties_set_int(MLT_FRAME_PROPERTIES(frame), "editor.timelinePosition", mlt_frame_get_position(frame));
        mlt_frame_push_service(frame, mlt_properties_get_data(MLT_FILTER_PROPERTIES(self), "layers", nullptr));
        mlt_frame_push_get_image(frame, compositeImages);
        return frame;
    };
    const bool attached = mlt_service_attach(producer.get_service(), filter) == 0;
    mlt_filter_close(filter);
    return attached;
}

std::unique_ptr<Mlt::Producer> makeSequence(Mlt::Profile& profile, const TimelineProject& project,
                                            QHash<QString, QSize>* imageSizes, const RenderOptions& options)
{
    const auto& tracks = project.tracks();
    auto layers = std::make_unique<ImageLayers>(ImageLayers{project, {}, profile.dar(), profile.sar(), options.burnCaptions});
    for (const auto& track : tracks) {
        if (options.audioOnly || track.pictureHidden)
            continue;
        for (const auto& clip : track.clips) {
            if (!clip.isOverlay() || (clip.caption && !options.burnCaptions))
                continue;
            const auto key = overlayKey(clip);
            if (layers->images.contains(key))
                continue;
            QImage image;
            if (clip.streams == TimelineProject::Streams::Title) {
                image = renderTitle(clip);
            } else {
                QImageReader reader(clip.sourcePath);
                reader.setAutoTransform(true);
                image = reader.read();
            }
            if (image.isNull())
                return {};
            if (imageSizes)
                imageSizes->insert(key, image.size());
            layers->images.insert(key, applyLook(image, clip.effects));
        }
    }
    const auto hasClips = [](const auto& track) { return !track.clips.isEmpty(); };
    const bool solo = std::any_of(tracks.cbegin(), tracks.cend(), [](const auto& lane) { return lane.solo; });
    const auto audible = [solo](const auto& lane) { return !lane.muted && (!solo || lane.solo); };
    Dialogue dialogue;
    for (const auto& lane : tracks) {
        if (lane.dialogue && !lane.duck && audible(lane) && lane.gain > 0) {
            for (const auto& clip : lane.clips) {
                if (clip.hasAudio() && clip.volume > 0)
                    dialogue.append({clip.startFrame, clip.endFrame()});
            }
        }
    }
    const bool fill = project.format().scaling == TimelineProject::Scaling::Fill;
    const bool animatedVideo = !options.audioOnly && std::any_of(tracks.cbegin(), tracks.cend(), [](const auto& lane) {
        return !lane.pictureHidden && std::any_of(lane.clips.cbegin(), lane.clips.cend(), [](const auto& clip) {
            return clip.hasVideo() && clip.effects.animated();
        });
    });
    // A single contiguous video track can play directly, without a compositing graph.
    if (!animatedVideo && !project.masterLimiter() && layers->images.isEmpty() && std::count_if(tracks.cbegin(), tracks.cend(), hasClips) == 1) {
        const auto selected = std::find_if(tracks.cbegin(), tracks.cend(), hasClips);
        const auto& track = *selected;
        const int occupied = std::accumulate(track.clips.cbegin(), track.clips.cend(), 0,
                                              [](int count, const auto& clip) { return count + clip.length(); });
        const auto hasPicture = [](const auto& clip) { return clip.streams != TimelineProject::Streams::AudioOnly; };
        if (!track.pictureHidden && occupied == track.endFrame() && std::any_of(track.clips.cbegin(), track.clips.cend(), hasPicture))
            return makePlaylist(profile, project, static_cast<int>(selected - tracks.cbegin()), audible(track), fill, options, dialogue);
    }

    const int length = project.frameCount();
    auto tractor = std::make_unique<Mlt::Tractor>(profile);
    // The background gives holes a black picture and keeps all tracks on the same clock.
    Mlt::Producer background(profile, "color", "black");
    if (!background.is_valid())
        return {};
    background.set("length", length);
    background.set_in_and_out(0, length - 1);
    if (tractor->set_track(background, 0) != 0)
        return {};

    // Higher video tracks cover lower tracks wherever they contain an image.
    int index = 0;
    for (int lane = 0; lane < tracks.size(); ++lane) {
        const auto& track = tracks.at(lane);
        if (track.clips.isEmpty())
            continue;
        auto playlist = makePlaylist(profile, project, lane, audible(track), fill, options, dialogue);
        if (!playlist)
            return {};
        if (tractor->set_track(*playlist, ++index) != 0)
            return {};

        // Route each lane's sound into the shared output, including sound from upper video tracks.
        Mlt::Transition mix(profile, "mix");
        if (!mix.is_valid())
            return {};
        mix.set("always_active", 1);
        mix.set("sum", 1);
        tractor->plant_transition(mix, 0, index);
        if (animatedVideo && !track.pictureHidden
            && std::any_of(track.clips.cbegin(), track.clips.cend(), [](const auto& clip) { return clip.hasVideo(); })) {
            if (!plantPictureMix(*tractor, profile, index))
                return {};
        }
    }
    tractor->refresh();
    if (tractor->get_playtime() != length)
        return {};
    if (!layers->images.isEmpty() && !attachImages(*tractor, std::move(layers)))
        return {};
    if (project.masterLimiter() && !attachLimiter(*tractor))
        return {};
    return tractor;
}

QImage previewImage(mlt_frame frame, const QSize& dimensions)
{
    if (!frame)
        return {};

    uint8_t* pixels = nullptr;
    auto format = mlt_image_rgba;
    int width = dimensions.width();
    int height = dimensions.height();
    if (mlt_frame_get_image(frame, &pixels, &format, &width, &height, 0) != 0
        || !pixels || format != mlt_image_rgba || width <= 0 || height <= 0) {
        return {};
    }

    // MLT owns the frame storage. Copy before passing the image to the GUI thread.
    return QImage(pixels, width, height, width * 4, QImage::Format_RGBA8888).copy();
}

QImage renderFrame(Mlt::Producer& sequence, int position, const QSize& dimensions, ImageDraft* draft)
{
    sequence.seek(position);
    // Both paused preview and PNG export release the frame through the allocating MLT DLL.
    mlt_frame frame = nullptr;
    const int result = mlt_service_get_frame(sequence.get_service(), &frame, 0);
    QImage decoded;
    if (result == 0 && frame) {
        const auto properties = MLT_FRAME_PROPERTIES(frame);
        mlt_properties_set_int(properties, "consumer.progressive", 1);
        mlt_properties_set(properties, "consumer.rescale", "bicubic");
        if (draft)
            mlt_properties_set_data(properties, "editor.imageDraft", draft, 0, nullptr, nullptr);
        decoded = previewImage(frame, dimensions);
        if (draft)
            mlt_properties_clear(properties, "editor.imageDraft");
    }
    mlt_frame_close(frame);
    return decoded;
}

} // namespace TimelineRender

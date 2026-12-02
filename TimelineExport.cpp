#include "TimelineExport.h"

#include "TimelineRender.h"
#include "TimelineMediaTools.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QCoreApplication>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileInfo>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QInputDialog>
#include <QImageWriter>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QThread>

#include <algorithm>
#include <cmath>
#include <limits>

namespace TimelineExport {

using TimelineRender::configureProfile;
using TimelineRender::makeSequence;

constexpr ExportFormat exportFormats[] = {
    {"mp4", "mp4", "libopenh264", "aac", "h264"},
    {"mov", "mov", "libopenh264", "aac", "h264"},
    {"mkv", "matroska", "libopenh264", "aac", "h264"},
    {"webm", "webm", "libvpx-vp9", "libopus", "vp9"},
    {"wav", "wav", nullptr, "pcm_f32le", nullptr}
};

std::optional<ExportSettings> exportSettings(QWidget& parent, const TimelineProject::Format& timeline, bool hasRange, bool hasCaptions)
{
    QDialog dialog(&parent);
    dialog.setWindowTitle(QObject::tr("Export Settings"));
    dialog.setObjectName(QStringLiteral("exportSettings"));
    QFormLayout form(&dialog);
    QComboBox format(&dialog);
    format.addItems({QObject::tr("MP4 (H.264 / AAC)"), QObject::tr("MOV (H.264 / AAC)"),
                     QObject::tr("MKV (H.264 / AAC)"), QObject::tr("WebM (VP9 / Opus)"),
                     QObject::tr("WAV (48 kHz stereo, 32-bit float)")});
    QSpinBox width(&dialog);
    QSpinBox height(&dialog);
    for (auto* entry : {&width, &height}) {
        entry->setRange(16, std::max({4096, timeline.width, timeline.height}));
        entry->setSingleStep(2);
        entry->setSuffix(QObject::tr(" px"));
    }
    width.setValue(timeline.width);
    height.setValue(timeline.height);
    QComboBox fps(&dialog);
    const QList<QPair<int, int>> rates{{timeline.rateNumerator, timeline.rateDenominator},
        {24000, 1001}, {24, 1}, {25, 1}, {30000, 1001}, {30, 1}, {50, 1}, {60000, 1001}, {60, 1}};
    fps.addItem(QObject::tr("Match timeline (%1)").arg(static_cast<double>(timeline.rateNumerator) / timeline.rateDenominator,
                                                      0, 'g', 6));
    for (int i = 1; i < rates.size(); ++i)
        fps.addItem(QString::number(static_cast<double>(rates.at(i).first) / rates.at(i).second, 'g', 6));
    QDoubleSpinBox videoBitrate(&dialog);
    videoBitrate.setRange(0, 160);
    videoBitrate.setSingleStep(0.5);
    videoBitrate.setSuffix(QObject::tr(" Mb/s"));
    videoBitrate.setSpecialValueText(QObject::tr("Automatic"));
    QSpinBox audioBitrate(&dialog);
    audioBitrate.setRange(64, 320);
    audioBitrate.setSingleStep(16);
    audioBitrate.setValue(320);
    audioBitrate.setSuffix(QObject::tr(" kb/s"));
    QCheckBox markedRange(QObject::tr("Export marked range only"), &dialog);
    markedRange.setObjectName(QStringLiteral("exportMarkedRange"));
    QCheckBox captions(QObject::tr("Burn in captions"), &dialog);
    captions.setChecked(true);
    QComboBox colorMode(&dialog);
    colorMode.addItems({QObject::tr("Standard 8-bit"), QObject::tr("Tone-map HDR sources to SDR")});
    colorMode.setEnabled(TimelineMediaTools::ffmpegAvailable());
    colorMode.setToolTip(QObject::tr("Tone mapping needs FFmpeg with zscale and tonemap. Set VIDEO_EDITOR_FFMPEG_DIR if it is installed outside PATH."));
    QComboBox preset(&dialog);
    QPushButton savePreset(QObject::tr("Save preset…"), &dialog);
    QSettings stored(QStringLiteral("VideoEditor"), QCoreApplication::applicationName());
    const auto refreshPresets = [&] {
        preset.clear();
        preset.addItem(QObject::tr("Choose export preset"));
        preset.addItems({QObject::tr("1080p landscape"), QObject::tr("1080p portrait"), QObject::tr("720p lightweight")});
        preset.addItems(stored.value(QStringLiteral("exportPresets/names")).toStringList());
    };
    refreshPresets();
    QLabel error(&dialog);
    QDialogButtonBox buttons(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    form.addRow(QObject::tr("Format"), &format);
    form.addRow(QObject::tr("Width"), &width);
    form.addRow(QObject::tr("Height"), &height);
    form.addRow(QObject::tr("Frame rate"), &fps);
    form.addRow(QObject::tr("Target video bitrate"), &videoBitrate);
    form.addRow(QObject::tr("Audio bitrate"), &audioBitrate);
    form.addRow(QObject::tr("Color handling"), &colorMode);
    form.addRow(&preset, &savePreset);
    if (hasCaptions)
        form.addRow(&captions);
    else
        captions.hide();
    if (hasRange)
        form.addRow(&markedRange);
    else
        markedRange.hide();
    form.addRow(&error);
    form.addRow(&buttons);
    const auto refreshFormat = [&] {
        const bool picture = !exportFormats[format.currentIndex()].audioOnly();
        form.setRowVisible(&width, picture);
        form.setRowVisible(&height, picture);
        form.setRowVisible(&fps, picture);
        form.setRowVisible(&videoBitrate, picture);
        form.setRowVisible(&audioBitrate, picture);
        form.setRowVisible(&colorMode, picture);
        if (hasCaptions)
            form.setRowVisible(&captions, picture);
        error.clear();
    };
    QObject::connect(&format, &QComboBox::currentIndexChanged, &dialog, refreshFormat);
    QObject::connect(&preset, &QComboBox::activated, &dialog, [&](int index) {
        if (index >= 1 && index <= 3) {
            format.setCurrentIndex(0);
            width.setValue(index == 1 ? 1920 : index == 2 ? 1080 : 1280);
            height.setValue(index == 1 ? 1080 : index == 2 ? 1920 : 720);
            fps.setCurrentIndex(0);
            videoBitrate.setValue(index == 3 ? 5 : 12);
            audioBitrate.setValue(192);
        } else if (index >= 4) {
            const auto values = stored.value(QStringLiteral("exportPresets/settings/") + preset.currentText()).toList();
            if (values.size() != 8)
                return;
            format.setCurrentIndex(qBound(0, values.at(0).toInt(), format.count() - 1));
            width.setValue(values.at(1).toInt());
            height.setValue(values.at(2).toInt());
            fps.setCurrentIndex(qBound(0, values.at(3).toInt(), fps.count() - 1));
            videoBitrate.setValue(values.at(4).toDouble());
            audioBitrate.setValue(values.at(5).toInt());
            colorMode.setCurrentIndex(colorMode.isEnabled() ? qBound(0, values.at(6).toInt(), 1) : 0);
            captions.setChecked(values.at(7).toBool());
        }
    });
    QObject::connect(&savePreset, &QPushButton::clicked, &dialog, [&] {
        bool accepted = false;
        const auto name = QInputDialog::getText(&dialog, QObject::tr("Save Export Preset"), QObject::tr("Name"),
            QLineEdit::Normal, {}, &accepted).trimmed();
        if (!accepted || name.isEmpty() || name.contains('/') || name.contains('\\'))
            return;
        auto names = stored.value(QStringLiteral("exportPresets/names")).toStringList();
        if (!names.contains(name))
            names.append(name);
        stored.setValue(QStringLiteral("exportPresets/names"), names);
        stored.setValue(QStringLiteral("exportPresets/settings/") + name, QVariantList{format.currentIndex(), width.value(),
            height.value(), fps.currentIndex(), videoBitrate.value(), audioBitrate.value(), colorMode.currentIndex(), captions.isChecked()});
        refreshPresets();
        preset.setCurrentIndex(preset.findText(name));
    });
    QObject::connect(&buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        if (!exportFormats[format.currentIndex()].audioOnly() && (width.value() % 2 || height.value() % 2))
            error.setText(QObject::tr("Enter even dimensions for this format."));
        else
            dialog.accept();
    });
    QObject::connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    // Let the finished form determine the initial size before Windows shows the dialog.
    dialog.ensurePolished();
    form.activate();
    dialog.adjustSize();
    if (dialog.exec() != QDialog::Accepted)
        return std::nullopt;

    if (exportFormats[format.currentIndex()].audioOnly())
        return ExportSettings{timeline, exportFormats[format.currentIndex()], 0, 0, hasRange && markedRange.isChecked(), false, false};
    auto output = timeline;
    if (width.value() != timeline.width || height.value() != timeline.height) {
        output.width = width.value();
        output.height = height.value();
        output.sampleAspectNumerator = 1;
        output.sampleAspectDenominator = 1;
    }
    output.rateNumerator = rates.at(fps.currentIndex()).first;
    output.rateDenominator = rates.at(fps.currentIndex()).second;
    return ExportSettings{output, exportFormats[format.currentIndex()], qRound(videoBitrate.value() * 1'000'000),
                          audioBitrate.value() * 1000, hasRange && markedRange.isChecked(), captions.isChecked(),
                          colorMode.isEnabled() && colorMode.currentIndex() == 1};
}

QString renderExport(const TimelineProject& project, const ExportSettings& settings, const QString& destination,
                     const std::function<void(int)>& progress)
{
    constexpr int audioSampleRate = 48'000;
    constexpr int aacFrameSamples = 1024;
    const bool audioOnly = settings.format.audioOnly();
    // Use a sibling directory so the verified file can be moved without an open temporary file handle.
    QTemporaryDir temporary(QFileInfo(destination).absolutePath() + QStringLiteral("/.video-editor-XXXXXX"));
    if (!temporary.isValid())
        return QObject::tr("Could not create a temporary export directory.");

    auto nativeFormat = project.format();
    auto outputFormat = audioOnly ? nativeFormat : settings.output;
    TimelineRender::RenderOptions options;
    options.burnCaptions = settings.burnCaptions;
    options.allowOriginalFallback = false;
    options.audioOnly = audioOnly;
    if (!audioOnly && settings.toneMapHdr) {
        if (progress)
            progress(-1);
        for (const auto& track : project.tracks()) {
            for (const auto& clip : track.clips) {
                if (!clip.hasVideo() || options.media.contains(clip.sourcePath))
                    continue;
                QString error;
                const auto converted = TimelineMediaTools::toneMap(clip.sourcePath,
                    temporary.filePath(QStringLiteral("sdr-%1.mkv").arg(options.media.size())), error);
                if (QThread::currentThread()->isInterruptionRequested())
                    return QObject::tr("Export canceled.");
                if (converted.isEmpty())
                    return QObject::tr("Could not prepare %1 for SDR export. %2").arg(QFileInfo(clip.sourcePath).fileName(), error);
                options.media.insert(clip.sourcePath, converted);
            }
        }
        nativeFormat.colorspace = outputFormat.colorspace = 709;
    }
    Mlt::Profile native;
    configureProfile(native, nativeFormat);
    // Export builds its own graph from the originals and an immutable project snapshot.
    auto sequence = makeSequence(native, project, nullptr, options);
    if (!sequence)
        return QObject::tr("A source could not be opened at its expected length. Check the media before exporting.");

    Mlt::Profile profile;
    configureProfile(profile, outputFormat);
    const auto range = settings.markedRangeOnly ? project.range() : TimelineProject::Range{0, project.frameCount()};
    if (!range.complete())
        return QObject::tr("Set both range markers before exporting a range.");
    const auto outputFrame = [&](int sourceFrame) {
        return outputFormat.frameAtSeconds(project.format().secondsAtFrame(sourceFrame), std::numeric_limits<int>::max());
    };
    const int expectedFrames = qMax(1, outputFrame(range.out - range.in));
    const int totalFrames = qMax(1, outputFrame(project.frameCount()));
    Mlt::Producer* output = sequence.get();
    Mlt::Chain converted(profile);
    if (std::abs(profile.fps() - native.fps()) > 0.001 || profile.width() != native.width() || profile.height() != native.height()) {
        // Let MLT resample the composed sequence. Its graph and edits stay on the timeline clock.
        sequence->set("static_profile", 1);
        sequence->set("meta.media.frame_rate_num", native.frame_rate_num());
        sequence->set("meta.media.frame_rate_den", native.frame_rate_den());
        converted.set_source(*sequence);
        converted.set("length", totalFrames);
        converted.set_in_and_out(0, totalFrames - 1);
        output = &converted;
    }
    Mlt::Playlist selected(profile);
    if (range.in > 0 || range.out < project.frameCount()) {
        // Cut on the consumer's frame clock after conversion. The playlist rebases its start to zero.
        const int start = qMin(outputFrame(range.in), totalFrames - expectedFrames);
        if (selected.append(*output, start, start + expectedFrames - 1) != 0 || selected.get_playtime() != expectedFrames)
            return QObject::tr("Could not prepare the marked range for export.");
        output = &selected;
    }

    const QString renderedPath = temporary.filePath(QStringLiteral("render.%1").arg(QString::fromLatin1(settings.format.extension)));
    const QByteArray filename = renderedPath.toUtf8();
    {
        Mlt::Consumer exportConsumer(profile, "avformat", filename.constData());
        if (!exportConsumer.is_valid() || exportConsumer.connect(*output) != 0)
            return QObject::tr("Could not start the exporter.");
        exportConsumer.set("f", settings.format.muxer);
        if (audioOnly) {
            exportConsumer.set("vn", 1);
            exportConsumer.set("channels", 2);
            // Match the mix and limiter's interleaved format and preserve their full sample range.
            exportConsumer.set("mlt_audio_format", "f32le");
        } else {
            // Budget more bits for higher resolutions and frame rates.
            const double pixelsPerSecond = static_cast<double>(profile.width()) * profile.height() * profile.fps();
            const int automaticBitrate = static_cast<int>(qBound(2'000'000.0, pixelsPerSecond * 0.28, 120'000'000.0));
            exportConsumer.set("vb", settings.videoBitrate > 0 ? settings.videoBitrate : automaticBitrate);
            exportConsumer.set("vcodec", settings.format.videoEncoder);
            exportConsumer.set("pix_fmt", "yuv420p");
            exportConsumer.set("ab", settings.audioBitrate);
            if (qstrcmp(settings.format.videoCodec, "h264") == 0) {
                exportConsumer.set("vprofile", "high");
                exportConsumer.set("coder", "cabac");
                exportConsumer.set("rc_mode", settings.videoBitrate > 0 ? "bitrate" : "quality");
                if (settings.videoBitrate == 0) {
                    exportConsumer.set("qmin", 10);
                    exportConsumer.set("qmax", 25);
                }
            }
        }
        exportConsumer.set("acodec", settings.format.audioEncoder);
        exportConsumer.set("ar", audioSampleRate);
        if (qstrcmp(settings.format.muxer, "mp4") == 0 || qstrcmp(settings.format.muxer, "mov") == 0)
            exportConsumer.set("movflags", "+faststart");
        exportConsumer.set("rescale", "bicubic");
        exportConsumer.set("real_time", -1);
        exportConsumer.set("terminate_on_pause", 1);
        output->seek(0);
        output->set_speed(1.0);
        if (exportConsumer.start() != 0)
            return QObject::tr("Could not start the exporter.");
        int previous = -1;
        while (!exportConsumer.is_stopped() && !QThread::currentThread()->isInterruptionRequested()) {
            const int percent = qBound(0, qRound(100.0 * exportConsumer.position() / expectedFrames), 99);
            if (progress && percent != previous) {
                progress(percent);
                previous = percent;
            }
            QThread::msleep(60);
        }
        exportConsumer.stop();
    }

    if (QThread::currentThread()->isInterruptionRequested())
        return QObject::tr("Export canceled.");
    {
        Mlt::Producer rendered(profile, "avformat", filename.constData());
        if (!rendered.is_valid() || rendered.probe())
            return QObject::tr("The exported file could not be opened for verification.");
        if (audioOnly) {
            const int index = rendered.get_int("audio_index");
            const QByteArray prefix = "meta.media." + QByteArray::number(index) + ".codec.";
            if (!rendered.property_exists("audio_index") || index < 0
                || (rendered.property_exists("video_index") && rendered.get_int("video_index") >= 0)
                || rendered.get_length() != expectedFrames
                || qstrcmp(rendered.get((prefix + "name").constData()), settings.format.audioEncoder) != 0
                || rendered.get_int((prefix + "sample_rate").constData()) != audioSampleRate
                || rendered.get_int((prefix + "channels").constData()) != 2)
                return QObject::tr("The WAV mix could not be verified.");
        } else {
            const QByteArray codec = "meta.media." + QByteArray::number(rendered.get_int("video_index")) + ".codec.name";
            const QByteArray decoder = rendered.get(codec.constData());
            // MLT can report the preferred decoder name rather than the bitstream codec for VP9.
            if (decoder != settings.format.videoCodec && !(decoder == "libvpx-vp9" && qstrcmp(settings.format.videoCodec, "vp9") == 0))
                return QObject::tr("The selected encoder is unavailable in this MLT runtime.");
            // MLT measures the whole container. AAC can extend it by one audio block past the video.
            const qint64 extraFrames = static_cast<qint64>(rendered.get_length()) - expectedFrames;
            const int audioPadding = static_cast<int>(std::ceil(profile.fps() * aacFrameSamples / audioSampleRate));
            const qint64 rateNumerator = rendered.get_int("meta.media.frame_rate_num");
            const qint64 rateDenominator = rendered.get_int("meta.media.frame_rate_den");
            if (extraFrames < 0 || extraFrames > audioPadding || rendered.get_int("meta.media.width") != profile.width()
                || rendered.get_int("meta.media.height") != profile.height() || rateDenominator <= 0
                || rateNumerator * settings.output.rateDenominator != rateDenominator * settings.output.rateNumerator) {
                return QObject::tr("The exported file could not be verified. Expected %1 frames at %2 FPS. Read %3 frames at %4/%5 FPS.")
                    .arg(expectedFrames).arg(profile.fps()).arg(rendered.get_length()).arg(rateNumerator).arg(rateDenominator);
            }
        }
    }
    if (!QFile::rename(renderedPath, destination))
        return QObject::tr("Could not save the export. Check that the destination does not already exist.");
    return {};
}

QString renderPng(const TimelineProject& project, int frame, const QString& destination)
{
    if (frame < 0 || frame >= project.frameCount())
        return QObject::tr("There is no timeline frame to export.");
    const auto canceled = [] { return QThread::currentThread()->isInterruptionRequested(); };
    if (canceled())
        return QObject::tr("Export canceled.");

    Mlt::Profile profile;
    configureProfile(profile, project.format());
    const auto sequence = makeSequence(profile, project);
    if (!sequence)
        return QObject::tr("A source could not be opened for the PNG. Check the original media.");
    const QSize canvas(profile.width(), profile.height());
    const QImage image = TimelineRender::renderFrame(*sequence, frame, canvas);
    if (image.isNull() || image.size() != canvas)
        return QObject::tr("Could not render the current frame at the project size.");

    QTemporaryDir temporary(QFileInfo(destination).absolutePath() + QStringLiteral("/.video-editor-XXXXXX"));
    if (!temporary.isValid())
        return QObject::tr("Could not create a temporary export directory.");
    const auto path = temporary.filePath(QStringLiteral("frame.png"));
    {
        QImageWriter writer(path, "png");
        if (!writer.write(image))
            return QObject::tr("Could not write the PNG. %1").arg(writer.errorString());
    }
    if (canceled())
        return QObject::tr("Export canceled.");
    if (!QFile::rename(path, destination))
        return QObject::tr("Could not save the export. Check that the destination does not already exist.");
    return {};
}

} // namespace TimelineExport

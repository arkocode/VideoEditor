#include "TimelineMediaTools.h"

#include <QCryptographicHash>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QStandardPaths>
#include <QThread>
#include <QUuid>

namespace TimelineMediaTools {
namespace {

QString binary(const QString& name)
{
    for (const auto& directory : {qEnvironmentVariable("VIDEO_EDITOR_FFMPEG_DIR"), QCoreApplication::applicationDirPath()}) {
        if (directory.isEmpty())
            continue;
#ifdef Q_OS_WIN
        const auto candidate = QDir(directory).filePath(name + QStringLiteral(".exe"));
#else
        const auto candidate = QDir(directory).filePath(name);
#endif
        if (QFileInfo(candidate).isFile())
            return candidate;
    }
    return QStandardPaths::findExecutable(name);
}

bool run(const QString& executable, const QStringList& arguments, QByteArray& output, QString& error)
{
    QProcess process;
    process.start(executable, arguments);
    if (executable.isEmpty() || !process.waitForStarted(4000)) {
        error = QStringLiteral("Could not start FFmpeg or FFprobe. Set VIDEO_EDITOR_FFMPEG_DIR to their bin directory.");
        return false;
    }
    while (!process.waitForFinished(100)) {
        if (QThread::currentThread()->isInterruptionRequested()) {
            process.kill();
            process.waitForFinished(3000);
            error = QStringLiteral("Media preparation canceled.");
            return false;
        }
    }
    output = process.readAllStandardOutput();
    if (process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0)
        return true;
    error = QString::fromUtf8(process.readAllStandardError()).simplified().left(500);
    if (error.isEmpty())
        error = QStringLiteral("FFmpeg could not process the media.");
    return false;
}

} // namespace

bool ffmpegAvailable()
{
    return !binary(QStringLiteral("ffmpeg")).isEmpty() && !binary(QStringLiteral("ffprobe")).isEmpty();
}

QString toneMap(const QString& input, const QString& output, QString& error)
{
    QByteArray result;
    if (!run(binary(QStringLiteral("ffprobe")), {"-v", "error", "-select_streams", "v:0", "-show_entries",
             "stream=color_transfer,color_primaries,color_space", "-of", "json", input}, result, error))
        return {};
    const auto streams = QJsonDocument::fromJson(result).object().value("streams").toArray();
    const auto color = streams.isEmpty() ? QJsonObject{} : streams.first().toObject();
    const auto transfer = color.value("color_transfer").toString();
    if (transfer != QStringLiteral("smpte2084") && transfer != QStringLiteral("arib-std-b67"))
        return input;

    // Work in linear light and encode a lossless 10-bit intermediate to avoid a second lossy pass.
    const auto filter = QStringLiteral("zscale=t=linear:npl=100,format=gbrpf32le,zscale=p=bt709,"
        "tonemap=mobius:param=0.3:desat=2,zscale=t=bt709:m=bt709:r=limited,format=yuv420p10le");
    if (!run(binary(QStringLiteral("ffmpeg")), {"-nostdin", "-v", "error", "-i", input, "-map", "0:v:0", "-map", "0:a?",
        "-vf", filter, "-c:v", "ffv1", "-c:a", "flac", "-fps_mode", "passthrough", "-color_primaries", "bt709",
        "-colorspace", "bt709", "-color_trc", "bt709", output}, result, error))
        return {};
    return output;
}

QString proxyPath(const QString& input)
{
    const QFileInfo file(input);
    const QByteArray identity = file.absoluteFilePath().toUtf8() + '\n' + QByteArray::number(file.size()) + '\n'
        + QByteArray::number(file.lastModified().toMSecsSinceEpoch());
    const auto hash = QCryptographicHash::hash(identity, QCryptographicHash::Sha256).toHex();
    return QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation)).filePath(QStringLiteral("proxies/%1.mp4").arg(QString::fromLatin1(hash)));
}

bool makeProxy(const QString& input, const QString& output, QString& error)
{
    if (QFileInfo(output).size() > 0)
        return true;
    if (!QDir().mkpath(QFileInfo(output).absolutePath())) {
        error = QStringLiteral("Could not create the proxy cache directory.");
        return false;
    }
    const QString temporary = output + '-' + QUuid::createUuid().toString(QUuid::WithoutBraces) + QStringLiteral(".mp4");
    QByteArray ignored;
    const bool encoded = run(binary(QStringLiteral("ffmpeg")), {"-nostdin", "-v", "error", "-i", input, "-map", "0:v:0", "-map", "0:a?",
        "-vf", "scale=w='min(iw,960)':h='min(ih,540)':force_original_aspect_ratio=decrease:force_divisible_by=2",
        "-fps_mode", "passthrough", "-pix_fmt", "yuv420p", "-c:v", "libopenh264", "-b:v", "3500k", "-c:a", "aac", "-b:a", "192k",
        "-movflags", "+faststart", temporary}, ignored, error);
    if (encoded && (QFile::rename(temporary, output) || QFileInfo(output).size() > 0)) {
        QFile::remove(temporary);
        return true;
    }
    QFile::remove(temporary);
    if (error.isEmpty())
        error = QStringLiteral("Could not publish the completed proxy.");
    return false;
}

} // namespace TimelineMediaTools

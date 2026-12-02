#include "TimelineVoice.h"

#include <QAudioDevice>
#include <QAudioSource>
#include <QDataStream>
#include <QMediaDevices>

#include <limits>

namespace {

bool writeHeader(QFile& file, int rate, int channels, quint32 bytes)
{
    if (!file.seek(0))
        return false;
    QDataStream out(&file);
    out.setByteOrder(QDataStream::LittleEndian);
    const quint16 block = channels * 2;
    out.writeRawData("RIFF", 4);
    out << quint32(bytes + 36);
    out.writeRawData("WAVEfmt ", 8);
    out << quint32(16) << quint16(1) << quint16(channels) << quint32(rate) << quint32(rate * block) << block << quint16(16);
    out.writeRawData("data", 4);
    out << bytes;
    return out.status() == QDataStream::Ok;
}

} // namespace

TimelineVoice::TimelineVoice() = default;

TimelineVoice::~TimelineVoice()
{
    if (source) {
        source->stop();
        file.remove();
    }
}

bool TimelineVoice::recording() const { return bool(source); }

bool TimelineVoice::start(const QString& path, QString& error)
{
    if (source)
        return false;
    const auto device = QMediaDevices::defaultAudioInput();
    auto format = device.preferredFormat();
    format.setSampleFormat(QAudioFormat::Int16);
    if (device.isNull() || !device.isFormatSupported(format)) {
        error = QStringLiteral("The default microphone is unavailable or does not accept 16-bit PCM capture.");
        return false;
    }
    sampleRate = format.sampleRate();
    channels = format.channelCount();
    file.setFileName(path);
    if (!file.open(QIODevice::ReadWrite | QIODevice::NewOnly)) {
        error = file.errorString();
        return false;
    }
    if (!writeHeader(file, sampleRate, channels, 0)) {
        error = file.errorString();
        file.remove();
        return false;
    }
    source = std::make_unique<QAudioSource>(device, format);
    source->start(&file);
    if (source->error() != QtAudio::NoError) {
        error = QStringLiteral("Could not start the microphone. Check its Windows permissions and default input device.");
        source.reset();
        file.remove();
        return false;
    }
    return true;
}

QString TimelineVoice::stop(QString& error)
{
    if (!source)
        return {};
    source->stop();
    source.reset();
    const qint64 size = file.size() - 44;
    const qint64 aligned = size - size % (channels * 2);
    if (aligned <= 0 || aligned > std::numeric_limits<quint32>::max() - 36 || !file.resize(aligned + 44)
        || !writeHeader(file, sampleRate, channels, static_cast<quint32>(aligned)) || !file.flush()) {
        error = QStringLiteral("No usable microphone audio was recorded, or the WAV could not be finalized.");
        file.remove();
        return {};
    }
    const auto result = file.fileName();
    file.close();
    return result;
}

#pragma once

#include <QFile>

#include <memory>

class QAudioSource;

// Capture PCM through Qt and finalize a regular WAV that can be relinked like any other source.
class TimelineVoice
{
public:
    TimelineVoice();
    ~TimelineVoice();

    bool recording() const;
    bool start(const QString& path, QString& error);
    QString stop(QString& error);

private:
    std::unique_ptr<QAudioSource> source;
    QFile file;
    int sampleRate = 0;
    int channels = 0;
};

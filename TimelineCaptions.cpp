#include "TimelineCaptions.h"

#include <QFile>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStringList>

#include <limits>

namespace TimelineCaptions {
namespace {

QString displayTime(qint64 milliseconds)
{
    return QStringLiteral("%1:%2:%3,%4").arg(milliseconds / 3600000, 2, 10, QChar('0'))
        .arg(milliseconds / 60000 % 60, 2, 10, QChar('0')).arg(milliseconds / 1000 % 60, 2, 10, QChar('0'))
        .arg(milliseconds % 1000, 3, 10, QChar('0'));
}

} // namespace

std::optional<QList<Cue>> readSrt(const QString& path, const TimelineProject::Format& format, QString& error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > 8 * 1024 * 1024) {
        error = QStringLiteral("Could not read the subtitle file or it exceeds 8 MB.");
        return std::nullopt;
    }
    auto content = QString::fromUtf8(file.readAll());
    if (content.startsWith(QChar(0xfeff)))
        content.remove(0, 1);
    content.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    content.replace(QChar('\r'), QChar('\n'));
    const QRegularExpression blocks(QStringLiteral("\\n[\\t ]*\\n+"));
    const QRegularExpression timing(QStringLiteral("^(\\d{1,5}):([0-5]\\d):([0-5]\\d)[,.](\\d{3})\\s+-->\\s+"
        "(\\d{1,5}):([0-5]\\d):([0-5]\\d)[,.](\\d{3})(?:\\s.*)?$"));
    const QRegularExpression styles(QStringLiteral("</?(?:b|i|u|font)(?:\\s[^>]*)?>"), QRegularExpression::CaseInsensitiveOption);
    QList<Cue> result;
    for (const auto& block : content.trimmed().split(blocks, Qt::SkipEmptyParts)) {
        auto lines = block.split('\n');
        if (!lines.isEmpty() && lines.first().trimmed().toInt() > 0)
            lines.removeFirst();
        const auto times = timing.match(lines.isEmpty() ? QString{} : lines.takeFirst().trimmed());
        auto text = lines.join('\n').replace(styles, QString{}).trimmed();
        if (!times.hasMatch() || text.isEmpty()) {
            error = QStringLiteral("Invalid timing or text in subtitle cue %1.").arg(result.size() + 1);
            return std::nullopt;
        }
        const auto time = [&](int start) {
            return times.captured(start).toInt() * 3600.0 + times.captured(start + 1).toInt() * 60
                + times.captured(start + 2).toInt() + times.captured(start + 3).toInt() / 1000.0;
        };
        const int in = format.frameAtSeconds(time(1), std::numeric_limits<int>::max());
        const int out = format.frameAtSeconds(time(5), std::numeric_limits<int>::max());
        if (time(5) <= time(1) || in == std::numeric_limits<int>::max()) {
            error = QStringLiteral("Subtitle cue %1 has an invalid time range.").arg(result.size() + 1);
            return std::nullopt;
        }
        result.append({in, qMax(in + 1, out), std::move(text)});
    }
    if (result.isEmpty()) {
        error = QStringLiteral("The subtitle file has no cues.");
        return std::nullopt;
    }
    std::stable_sort(result.begin(), result.end(), [](const Cue& a, const Cue& b) { return a.start < b.start; });
    return result;
}

bool writeSrt(const QString& path, const TimelineProject& project, QString& error)
{
    QList<Cue> cues;
    for (const auto& track : project.tracks()) {
        for (const auto& clip : track.clips) {
            if (clip.caption)
                cues.append({clip.startFrame, clip.endFrame(), clip.title});
        }
    }
    if (cues.isEmpty()) {
        error = QStringLiteral("The timeline has no captions.");
        return false;
    }
    std::stable_sort(cues.begin(), cues.end(), [](const Cue& a, const Cue& b) { return a.start < b.start; });
    QString output;
    int number = 1;
    const auto time = [&](int frame) { return displayTime(qRound64(project.format().secondsAtFrame(frame) * 1000)); };
    const QRegularExpression emptyLines(QStringLiteral("\\r?\\n[\\t ]*\\r?\\n+"));
    for (const auto& cue : cues) {
        auto text = cue.text;
        text.replace(emptyLines, QStringLiteral("\n"));
        output += QStringLiteral("%1\n%2 --> %3\n%4\n\n").arg(number++).arg(time(cue.start), time(cue.end), text);
    }
    const auto data = output.toUtf8();
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) {
        error = file.errorString();
        return false;
    }
    return true;
}

} // namespace TimelineCaptions

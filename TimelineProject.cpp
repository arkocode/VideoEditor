#include "TimelineProject.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QSet>
#include <QTemporaryDir>
#include <QUuid>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <utility>

double TimelineProject::Format::secondsAtFrame(int frame) const
{
    return static_cast<double>(frame) * rateDenominator / rateNumerator;
}

int TimelineProject::Format::frameAtSeconds(double seconds, int lastFrame) const
{
    // The dialog uses seconds, while all stored positions stay on integer frames.
    const double frames = seconds * rateNumerator / rateDenominator;
    return static_cast<int>(std::round(qBound(0.0, frames, static_cast<double>(lastFrame))));
}

int TimelineProject::Track::endFrame() const
{
    return clips.isEmpty() ? 0 : clips.last().endFrame();
}

int TimelineProject::Track::clipAt(int frame) const
{
    // Search by end first, then check whether the frame is inside the clip or in a gap.
    const auto clip = std::upper_bound(clips.cbegin(), clips.cend(), frame,
                                       [](int at, const Clip& item) { return at < item.endFrame(); });
    return clip != clips.cend() && frame >= clip->startFrame ? static_cast<int>(clip - clips.cbegin()) : -1;
}

int TimelineProject::frameCount() const
{
    // Parallel tracks share a clock, so the latest clip end defines the timeline duration.
    int duration = 0;
    for (const Track& track : timelineTracks)
        duration = qMax(duration, track.endFrame());
    return duration;
}

TimelineProject::Range TimelineProject::range() const
{
    const int duration = frameCount();
    if (duration == 0)
        return {};
    return {qMin(markedRange.in, duration - 1), qMin(markedRange.out, duration)};
}

bool TimelineProject::setRange(Range range)
{
    if (range == markedRange || range.in < -1 || range.out < -1 || range.in >= frameCount()
        || range.out == 0 || range.out > frameCount() || (range.in >= 0 && range.out >= 0 && !range.complete()))
        return false;
    markedRange = range;
    return true;
}

bool TimelineProject::setMarker(int frame, const QString& name)
{
    if (frame < 0 || frame >= frameCount() || name.trimmed().isEmpty() || timelineMarkers.value(frame) == name.trimmed())
        return false;
    timelineMarkers.insert(frame, name.trimmed());
    return true;
}

bool TimelineProject::removeMarker(int frame)
{
    return timelineMarkers.remove(frame) != 0;
}

bool TimelineProject::setMasterLimiter(bool enabled)
{
    if (limitMaster == enabled)
        return false;
    limitMaster = enabled;
    return true;
}

void TimelineProject::addTrack()
{
    timelineTracks.append(Track{});
}

bool TimelineProject::canEditTrack(int track) const
{
    return track >= 0 && track < timelineTracks.size() && !timelineTracks.at(track).locked;
}

bool TimelineProject::renameTrack(int track, const QString& name)
{
    if (track < 0 || track >= timelineTracks.size() || timelineTracks.at(track).name == name.trimmed())
        return false;
    timelineTracks[track].name = name.trimmed();
    return true;
}

bool TimelineProject::moveTrack(int from, int to)
{
    if (!canEditTrack(from) || to < 0 || to >= timelineTracks.size() || from == to)
        return false;
    timelineTracks.move(from, to);
    return true;
}

bool TimelineProject::removeTrack(int track)
{
    if (!canEditTrack(track) || timelineTracks.size() == 1)
        return false;
    // Drop the link on any surviving counterpart before removing the whole lane.
    for (int index = 0; index < timelineTracks.at(track).clips.size(); ++index) {
        const auto peer = linkedClip(track, index);
        if (peer.track >= 0)
            timelineTracks[peer.track].clips[peer.clip].link.clear();
    }
    timelineTracks.removeAt(track);
    return true;
}

bool TimelineProject::toggleTrackLock(int track)
{
    if (track < 0 || track >= timelineTracks.size())
        return false;
    auto& lane = timelineTracks[track];
    lane.locked = !lane.locked;
    return true;
}

bool TimelineProject::toggleTrackPicture(int track)
{
    if (track < 0 || track >= timelineTracks.size())
        return false;
    auto& lane = timelineTracks[track];
    lane.pictureHidden = !lane.pictureHidden;
    return true;
}

bool TimelineProject::toggleTrackAudio(int trackIndex, bool solo)
{
    if (trackIndex < 0 || trackIndex >= timelineTracks.size())
        return false;
    auto& track = timelineTracks[trackIndex];
    bool& control = solo ? track.solo : track.muted;
    control = !control;
    return true;
}

bool TimelineProject::setTrackMix(int trackIndex, int gain, int pan, bool dialogue, bool duck)
{
    if (trackIndex < 0 || trackIndex >= timelineTracks.size() || gain < 0 || gain > 200 || pan < -100 || pan > 100)
        return false;
    auto& track = timelineTracks[trackIndex];
    if (track.gain == gain && track.pan == pan && track.dialogue == dialogue && track.duck == duck)
        return false;
    track.gain = gain;
    track.pan = pan;
    track.dialogue = dialogue;
    track.duck = duck;
    return true;
}

const TimelineProject::Clip* TimelineProject::findClip(int trackIndex, int clipIndex) const
{
    if (trackIndex < 0 || trackIndex >= timelineTracks.size())
        return nullptr;
    const auto& clips = timelineTracks.at(trackIndex).clips;
    return clipIndex >= 0 && clipIndex < clips.size() ? &clips.at(clipIndex) : nullptr;
}

bool TimelineProject::fits(const Track& track, const Clip& clip, int ignoredClip)
{
    if (clip.startFrame < 0 || clip.length() > std::numeric_limits<int>::max() - clip.startFrame) {
        return false;
    }
    // Touching endpoints are legal. Same-track moves and trims ignore the clip being replaced.
    const auto first = std::upper_bound(track.clips.cbegin(), track.clips.cend(), clip.startFrame,
        [](int start, const Clip& item) { return start < item.endFrame(); });
    const int end = clip.endFrame();
    for (auto item = first; item != track.clips.cend() && item->startFrame < end; ++item) {
        if (item - track.clips.cbegin() != ignoredClip)
            return false;
    }
    return true;
}

int TimelineProject::insert(Track& track, const Clip& clip)
{
    // Placement callers have checked for overlap. Preserve draw order and fast hit testing.
    const auto position = std::lower_bound(track.clips.cbegin(), track.clips.cend(), clip.startFrame,
                                           [](const Clip& item, int start) { return item.startFrame < start; });
    const int index = static_cast<int>(position - track.clips.cbegin());
    track.clips.insert(index, clip);
    return index;
}

bool TimelineProject::append(int trackIndex, const QString& sourcePath, int sourceLength, Streams streams)
{
    if (!canEditTrack(trackIndex) || sourcePath.isEmpty() || sourceLength <= 0)
        return false;

    auto& track = timelineTracks[trackIndex];
    // Import placement comes from the chosen track. An empty track always starts at zero.
    const Clip clip{sourcePath, sourceLength, 0, sourceLength, track.endFrame(), streams};
    if (!fits(track, clip))
        return false;
    track.clips.append(clip);
    return true;
}

int TimelineProject::insertCopy(int track, Clip clip, int start)
{
    if (!canEditTrack(track) || clip.inFrame < 0 || clip.outFrame > clip.sourceLength || clip.length() <= 0)
        return -1;
    clip.startFrame = start;
    clip.link.clear();
    clip.crossfade = 0;
    if (!fits(timelineTracks.at(track), clip))
        return -1;
    return insert(timelineTracks[track], clip);
}

bool TimelineProject::closeGap(int track, int frame, bool sync)
{
    if (!canEditTrack(track) || frame < 0 || timelineTracks.at(track).clipAt(frame) >= 0)
        return false;
    const auto& clips = timelineTracks.at(track).clips;
    const auto next = std::upper_bound(clips.cbegin(), clips.cend(), frame,
        [](int time, const Clip& clip) { return time < clip.startFrame; });
    if (next == clips.cend())
        return false;
    const int boundary = next->startFrame;
    const int delta = (next == clips.cbegin() ? 0 : (next - 1)->endFrame()) - boundary;
    if (!delta)
        return false;
    TimelineProject draft = *this;
    if (sync) {
        if (!draft.shiftTracks(boundary, delta, -1, -1))
            return false;
    } else {
        auto& changed = draft.timelineTracks[track].clips;
        for (auto i = next - clips.cbegin(); i < changed.size(); ++i)
            changed[i].startFrame += delta;
    }
    draft.normalizeCrossfades();
    *this = std::move(draft);
    return true;
}

bool TimelineProject::trim(int trackIndex, int clipIndex, int inFrame, int outFrame, bool ripple, bool linked, bool sync)
{
    const auto* clip = findClip(trackIndex, clipIndex);
    if (!canEditTrack(trackIndex) || !clip || inFrame < 0 || outFrame <= inFrame || outFrame > clip->sourceLength
        || (inFrame == clip->inFrame && outFrame == clip->outFrame)) {
        return false;
    }
    // The clip keeps its timeline start. Shortening it creates a gap before the next clip.
    Clip trimmed = *clip;
    trimmed.inFrame = inFrame;
    trimmed.outFrame = outFrame;
    return trimTogether(trackIndex, clipIndex, trimmed, ripple, linked, sync);
}

bool TimelineProject::trimEdge(int trackIndex, int clipIndex, bool left, int position, bool ripple, bool linked, bool sync)
{
    const auto* clip = findClip(trackIndex, clipIndex);
    if (!clip || !canEditTrack(trackIndex))
        return false;
    Clip trimmed = *clip;
    const int edge = left ? clip->startFrame : clip->endFrame();
    if (position == edge)
        return false;
    const qint64 sourceEdge = static_cast<qint64>(left ? clip->inFrame : clip->outFrame) + position - edge;
    if (sourceEdge < 0 || sourceEdge > clip->sourceLength)
        return false;
    if (left) {
        if (sourceEdge >= clip->outFrame || position < 0)
            return false;
        trimmed.inFrame = static_cast<int>(sourceEdge);
        if (!ripple)
            trimmed.startFrame = position;
    } else {
        if (sourceEdge <= clip->inFrame)
            return false;
        trimmed.outFrame = static_cast<int>(sourceEdge);
    }
    return trimTogether(trackIndex, clipIndex, trimmed, ripple, linked, sync);
}

bool TimelineProject::shiftTracks(int boundary, int delta, int firstExcluded, int secondExcluded)
{
    if (delta == 0)
        return true;
    for (int lane = 0; lane < timelineTracks.size(); ++lane) {
        if (lane == firstExcluded || lane == secondExcluded || !canEditTrack(lane))
            continue;
        int previousEnd = 0;
        for (auto& item : timelineTracks[lane].clips) {
            if (item.startFrame >= boundary) {
                const qint64 start = static_cast<qint64>(item.startFrame) + delta;
                if (start < previousEnd || start + item.length() > std::numeric_limits<int>::max())
                    return false;
                item.startFrame = static_cast<int>(start);
            }
            previousEnd = item.endFrame();
        }
    }
    return true;
}

bool TimelineProject::trimTogether(int lane, int index, const Clip& trimmed, bool ripple, bool linked, bool sync)
{
    const auto& original = timelineTracks.at(lane).clips.at(index);
    const auto peer = linked ? linkedClip(lane, index) : ClipLocation{-1, -1};
    const int delta = trimmed.length() - original.length();
    // Validate the pair and all affected tracks in a draft before committing any change.
    TimelineProject draft = *this;
    if (!draft.applyTrim(lane, index, trimmed, ripple))
        return false;
    if (peer.track >= 0) {
        Clip partner = *findClip(peer.track, peer.clip);
        const qint64 in = static_cast<qint64>(partner.inFrame) + trimmed.inFrame - original.inFrame;
        const qint64 out = static_cast<qint64>(partner.outFrame) + trimmed.outFrame - original.outFrame;
        const qint64 start = static_cast<qint64>(partner.startFrame) + trimmed.startFrame - original.startFrame;
        if (!canEditTrack(peer.track) || in < 0 || out <= in || out > partner.sourceLength || start < 0
            || start + out - in > std::numeric_limits<int>::max())
            return false;
        partner.inFrame = static_cast<int>(in);
        partner.outFrame = static_cast<int>(out);
        partner.startFrame = static_cast<int>(start);
        if (!draft.applyTrim(peer.track, peer.clip, partner, ripple))
            return false;
    }
    if (ripple && sync && !draft.shiftTracks(original.endFrame(), delta, lane, peer.track))
        return false;
    draft.normalizeCrossfades();
    *this = std::move(draft);
    return true;
}

bool TimelineProject::applyTrim(int trackIndex, int clipIndex, const Clip& clip, bool ripple)
{
    auto& track = timelineTracks[trackIndex];
    const int delta = clip.length() - track.clips.at(clipIndex).length();
    if (ripple) {
        if (static_cast<qint64>(track.endFrame()) + delta > std::numeric_limits<int>::max())
            return false;
        for (int i = clipIndex + 1; i < track.clips.size(); ++i)
            track.clips[i].startFrame += delta;
    } else if (!fits(track, clip, clipIndex)) {
        return false;
    }
    track.clips[clipIndex] = clip;
    return true;
}

bool TimelineProject::split(int trackIndex, int frame, bool linked)
{
    if (!canEditTrack(trackIndex))
        return false;
    const auto& track = timelineTracks.at(trackIndex);
    const int index = track.clipAt(frame);
    if (index < 0 || frame == track.clips.at(index).startFrame)
        return false;

    const auto peer = linked ? linkedClip(trackIndex, index) : ClipLocation{-1, -1};
    if (peer.track < 0) {
        splitOne(trackIndex, index, frame);
        normalizeCrossfades();
        return true;
    }
    const auto* partner = findClip(peer.track, peer.clip);
    const int offset = frame - track.clips.at(index).startFrame;
    if (!canEditTrack(peer.track) || offset >= partner->length())
        return false;
    const int peerFrame = partner->startFrame + offset;
    splitOne(trackIndex, index, frame);
    splitOne(peer.track, peer.clip, peerFrame);
    const QString rightLink = QUuid::createUuid().toString(QUuid::WithoutBraces);
    timelineTracks[trackIndex].clips[index + 1].link = rightLink;
    timelineTracks[peer.track].clips[peer.clip + 1].link = rightLink;
    normalizeCrossfades();
    return true;
}

bool TimelineProject::splitOne(int trackIndex, int index, int frame)
{
    auto& track = timelineTracks[trackIndex];

    // Translate the timeline cut into a source boundary shared by the two halves.
    Clip right = track.clips.at(index);
    right.inFrame += frame - right.startFrame;
    right.startFrame = frame;
    right.link.clear();
    right.fadeIn = 0;
    track.clips[index].fadeOut = 0;
    track.clips[index].crossfade = 0;
    track.clips[index].outFrame = right.inFrame;
    track.clips.insert(index + 1, right);
    return true;
}

bool TimelineProject::remove(int trackIndex, int clipIndex, bool ripple, bool linked, bool sync)
{
    const auto* clip = findClip(trackIndex, clipIndex);
    if (!clip || !canEditTrack(trackIndex))
        return false;
    const auto peer = linkedClip(trackIndex, clipIndex);
    if (linked && peer.track >= 0 && !canEditTrack(peer.track))
        return false;
    TimelineProject draft = *this;
    const auto erase = [&](int lane, int index) {
        auto& clips = draft.timelineTracks[lane].clips;
        const int length = clips.takeAt(index).length();
        if (ripple) {
            for (int i = index; i < clips.size(); ++i)
                clips[i].startFrame -= length;
        }
    };
    erase(trackIndex, clipIndex);
    if (peer.track >= 0) {
        if (linked)
            erase(peer.track, peer.clip);
        else
            draft.timelineTracks[peer.track].clips[peer.clip].link.clear();
    }
    if (ripple && sync && !draft.shiftTracks(clip->endFrame(), -clip->length(), trackIndex, linked ? peer.track : -1))
        return false;
    draft.normalizeCrossfades();
    *this = std::move(draft);
    return true;
}

bool TimelineProject::canMove(int fromTrack, int clipIndex, int toTrack, int startFrame, bool linked) const
{
    const auto* clip = findClip(fromTrack, clipIndex);
    if (!clip || !canEditTrack(fromTrack) || !canEditTrack(toTrack))
        return false;
    Clip moved = *clip;
    moved.startFrame = startFrame;
    if (!fits(timelineTracks.at(toTrack), moved, fromTrack == toTrack ? clipIndex : -1))
        return false;
    if (!linked)
        return true;
    const auto peer = linkedClip(fromTrack, clipIndex);
    if (peer.track < 0)
        return true;
    if (peer.track == toTrack || peer.track == fromTrack)
        return false;
    const qint64 peerStart = static_cast<qint64>(findClip(peer.track, peer.clip)->startFrame) + startFrame - clip->startFrame;
    return peerStart >= 0 && peerStart <= std::numeric_limits<int>::max()
        && canMove(peer.track, peer.clip, peer.track, static_cast<int>(peerStart));
}

int TimelineProject::move(int fromTrack, int clipIndex, int toTrack, int startFrame, bool linked)
{
    if (!canMove(fromTrack, clipIndex, toTrack, startFrame, linked))
        return -1;
    const int delta = startFrame - findClip(fromTrack, clipIndex)->startFrame;
    if (linked && delta != 0) {
        const auto peer = linkedClip(fromTrack, clipIndex);
        if (peer.track >= 0)
            move(peer.track, peer.clip, peer.track, findClip(peer.track, peer.clip)->startFrame + delta);
    }
    auto& source = timelineTracks[fromTrack].clips;
    if (fromTrack == toTrack && source.at(clipIndex).startFrame == startFrame)
        return -1;

    Clip moved = source.takeAt(clipIndex);
    moved.startFrame = startFrame;
    // Independent edits can put formerly paired clips on the same lane. Clear that pair.
    const auto& target = timelineTracks.at(toTrack).clips;
    if (!moved.link.isEmpty()) {
        for (int i = 0; i < target.size(); ++i) {
            if (target.at(i).link == moved.link) {
                timelineTracks[toTrack].clips[i].link.clear();
                moved.link.clear();
                break;
            }
        }
    }
    const int inserted = insert(timelineTracks[toTrack], moved);
    normalizeCrossfades();
    return inserted;
}

QList<TimelineProject::ClipLocation> TimelineProject::moveGroupMembers(const QList<ClipLocation>& selection, bool linked) const
{
    QSet<ClipLocation> seen;
    QSet<QString> links;
    QList<ClipLocation> members;
    for (const auto& at : selection) {
        const auto* clip = findClip(at.track, at.clip);
        if (!clip)
            return {};
        if (!seen.contains(at)) {
            seen.insert(at);
            members.append(at);
            if (linked && !clip->link.isEmpty())
                links.insert(clip->link);
        }
    }
    if (!links.isEmpty()) {
        for (int lane = 0; lane < timelineTracks.size(); ++lane) {
            const auto& clips = timelineTracks.at(lane).clips;
            for (int index = 0; index < clips.size(); ++index) {
                const ClipLocation at{lane, index};
                if (links.contains(clips.at(index).link) && !seen.contains(at))
                    members.append(at);
            }
        }
    }
    return members;
}

bool TimelineProject::canMoveGroup(const QList<ClipLocation>& members, int trackDelta, int frameDelta) const
{
    if (members.isEmpty())
        return false;
    const QSet<ClipLocation> vacated(members.cbegin(), members.cend());
    if (vacated.size() != members.size())
        return false;

    // Every member uses the same translation, so the group keeps its own spacing. Check only
    // the clips that remain in each destination lane after the selected clips have moved out.
    for (const auto& at : members) {
        const qint64 lane = static_cast<qint64>(at.track) + trackDelta;
        const auto* clip = findClip(at.track, at.clip);
        if (!clip || !canEditTrack(at.track) || lane < 0 || lane >= timelineTracks.size() || !canEditTrack(static_cast<int>(lane)))
            return false;
        const qint64 start = static_cast<qint64>(clip->startFrame) + frameDelta;
        const qint64 end = start + clip->length();
        if (start < 0 || end > std::numeric_limits<int>::max())
            return false;
        const auto& destination = timelineTracks.at(lane).clips;
        const auto first = std::upper_bound(destination.cbegin(), destination.cend(), start,
            [](qint64 start, const Clip& item) { return start < item.endFrame(); });
        for (auto item = first; item != destination.cend() && item->startFrame < end; ++item) {
            if (!vacated.contains({static_cast<int>(lane), static_cast<int>(item - destination.cbegin())}))
                return false;
        }
    }
    return true;
}

QList<TimelineProject::ClipLocation> TimelineProject::moveGroup(const QList<ClipLocation>& members, int trackDelta, int frameDelta)
{
    if ((!trackDelta && !frameDelta) || !canMoveGroup(members, trackDelta, frameDelta))
        return {};

    TimelineProject draft = *this;
    const QSet<ClipLocation> vacated(members.cbegin(), members.cend());
    QSet<int> affected;
    QHash<int, QList<Clip>> incoming;
    QList<int> starts;
    for (const auto& at : members) {
        Clip item = *findClip(at.track, at.clip);
        item.startFrame += frameDelta;
        starts.append(item.startFrame);
        const int destination = at.track + trackDelta;
        incoming[destination].append(std::move(item));
        affected.insert(at.track);
        affected.insert(destination);
    }
    const auto earlier = [](const Clip& a, const Clip& b) { return a.startFrame < b.startFrame; };
    for (const int lane : affected) {
        auto& arrivals = incoming[lane];
        std::sort(arrivals.begin(), arrivals.end(), earlier);
        const auto& original = timelineTracks.at(lane).clips;
        QList<Clip> kept;
        kept.reserve(original.size());
        for (int i = 0; i < original.size(); ++i) {
            if (!vacated.contains({lane, i}))
                kept.append(original.at(i));
        }
        // Rebuild each touched lane once without shifting the list for every selected clip.
        QList<Clip> combined;
        combined.reserve(kept.size() + arrivals.size());
        std::merge(kept.cbegin(), kept.cend(), arrivals.cbegin(), arrivals.cend(), std::back_inserter(combined), earlier);
        draft.timelineTracks[lane].clips = std::move(combined);
    }

    QList<ClipLocation> moved;
    for (int i = 0; i < members.size(); ++i) {
        const int lane = members.at(i).track + trackDelta;
        const int index = draft.timelineTracks.at(lane).clipAt(starts.at(i));
        moved.append({lane, index});
        // Independent clip moves can put detached peers on the same lane. Match the single-drag rule.
        if (trackDelta) {
            auto& clips = draft.timelineTracks[lane].clips;
            const auto link = clips.at(index).link;
            if (!link.isEmpty()) {
                for (int other = 0; other < clips.size(); ++other) {
                    if (other != index && clips.at(other).link == link) {
                        clips[other].link.clear();
                        clips[index].link.clear();
                        break;
                    }
                }
            }
        }
    }
    draft.normalizeCrossfades();
    *this = std::move(draft);
    return moved;
}

bool TimelineProject::detachAudio(int trackIndex, int clipIndex)
{
    const auto* clip = findClip(trackIndex, clipIndex);
    if (!clip || !canEditTrack(trackIndex) || clip->streams != Streams::AudioVideo)
        return false;

    // Both parts keep the same source trim and timeline position. Only their enabled streams differ.
    Clip audio = *clip;
    audio.streams = Streams::AudioOnly;
    audio.crossfade = 0;
    audio.link = QUuid::createUuid().toString(QUuid::WithoutBraces);
    int destination = 0;
    for (; destination < timelineTracks.size(); ++destination) {
        const auto& track = timelineTracks.at(destination);
        if (destination != trackIndex && canEditTrack(destination) && fits(track, audio))
            break;
    }
    if (destination == timelineTracks.size())
        addTrack();
    insert(timelineTracks[destination], audio);
    timelineTracks[trackIndex].clips[clipIndex].streams = Streams::VideoOnly;
    timelineTracks[trackIndex].clips[clipIndex].link = audio.link;
    return true;
}

TimelineProject::ClipLocation TimelineProject::linkedClip(int trackIndex, int clipIndex) const
{
    const auto* clip = findClip(trackIndex, clipIndex);
    if (clip && !clip->link.isEmpty()) {
        for (int lane = 0; lane < timelineTracks.size(); ++lane) {
            if (lane == trackIndex)
                continue;
            const auto& clips = timelineTracks.at(lane).clips;
            for (int index = 0; index < clips.size(); ++index) {
                if (clips.at(index).link == clip->link)
                    return {lane, index};
            }
        }
    }
    return {-1, -1};
}

bool TimelineProject::linkMatchingClip(int trackIndex, int clipIndex)
{
    const auto* clip = findClip(trackIndex, clipIndex);
    if (!clip || !canEditTrack(trackIndex) || !clip->link.isEmpty()
        || (clip->streams != Streams::AudioOnly && clip->streams != Streams::VideoOnly))
        return false;
    const auto complement = clip->streams == Streams::AudioOnly ? Streams::VideoOnly : Streams::AudioOnly;
    ClipLocation match{-1, -1};
    for (int lane = 0; lane < timelineTracks.size(); ++lane) {
        if (lane == trackIndex || !canEditTrack(lane))
            continue;
        const auto& clips = timelineTracks.at(lane).clips;
        for (int index = 0; index < clips.size(); ++index) {
            const auto& other = clips.at(index);
            if (other.streams != complement || !other.link.isEmpty() || other.sourcePath != clip->sourcePath
                || other.speed != clip->speed || other.inFrame != clip->inFrame || other.outFrame != clip->outFrame)
                continue;
            if (match.track >= 0)
                return false; // Multiple takes can use the same source range. Avoid guessing.
            match = {lane, index};
        }
    }
    if (match.track < 0)
        return false;
    const auto link = QUuid::createUuid().toString(QUuid::WithoutBraces);
    timelineTracks[trackIndex].clips[clipIndex].link = link;
    timelineTracks[match.track].clips[match.clip].link = link;
    return true;
}

bool TimelineProject::unlinkClip(int trackIndex, int clipIndex)
{
    const auto peer = linkedClip(trackIndex, clipIndex);
    if (peer.track < 0 || !canEditTrack(trackIndex) || !canEditTrack(peer.track))
        return false;
    timelineTracks[trackIndex].clips[clipIndex].link.clear();
    timelineTracks[peer.track].clips[peer.clip].link.clear();
    return true;
}

bool TimelineProject::setVolume(int trackIndex, int clipIndex, int percent)
{
    const auto* clip = findClip(trackIndex, clipIndex);
    if (!clip || !canEditTrack(trackIndex) || !clip->hasAudio() || percent < 0 || percent > 200 || clip->volume == percent)
        return false;
    timelineTracks[trackIndex].clips[clipIndex].volume = percent;
    return true;
}

bool TimelineProject::setFades(int trackIndex, int clipIndex, int fadeIn, int fadeOut)
{
    const auto* clip = findClip(trackIndex, clipIndex);
    if (!clip || !canEditTrack(trackIndex) || !clip->hasAudio() || fadeIn < 0 || fadeOut < 0
        || fadeIn > clip->length() || fadeOut > clip->length()
        || (fadeIn == clip->fadeIn && fadeOut == clip->fadeOut))
        return false;
    auto& edited = timelineTracks[trackIndex].clips[clipIndex];
    edited.fadeIn = fadeIn;
    edited.fadeOut = fadeOut;
    return true;
}

bool TimelineProject::addTitle(int trackIndex, int start, int duration, const QString& text, bool caption)
{
    if (!canEditTrack(trackIndex) || duration <= 0 || text.trimmed().isEmpty())
        return false;
    Clip clip{{}, duration, 0, duration, start, Streams::Title};
    clip.title = text;
    clip.image = {QRectF(0.10, 0.70, 0.80, 0.22), true, 0};
    clip.caption = caption;
    if (caption) {
        clip.image.rect = QRectF(0.08, 0.78, 0.84, 0.18);
        clip.titleStyle.size = 82;
        clip.titleStyle.backgroundColor = 0xb0000000;
    }
    auto& track = timelineTracks[trackIndex];
    if (!fits(track, clip))
        return false;
    insert(track, clip);
    return true;
}

bool TimelineProject::setTitle(int trackIndex, int clipIndex, const QString& text)
{
    const auto* clip = findClip(trackIndex, clipIndex);
    return clip && setTitle(trackIndex, clipIndex, text, clip->titleStyle);
}

bool TimelineProject::setTitle(int trackIndex, int clipIndex, const QString& text, const TitleStyle& style)
{
    const auto* clip = findClip(trackIndex, clipIndex);
    if (!clip || !canEditTrack(trackIndex) || clip->streams != Streams::Title || text.trimmed().isEmpty()
        || style.size < 12 || style.size > 200 || style.alignment < 0 || style.alignment > 2
        || (text == clip->title && style == clip->titleStyle))
        return false;
    const TitleStyle copy = style;
    auto& edited = timelineTracks[trackIndex].clips[clipIndex];
    edited.title = text;
    edited.titleStyle = copy;
    return true;
}

bool TimelineProject::setImageTransform(int trackIndex, int clipIndex, ImageTransform transform, int duration)
{
    const auto* clip = findClip(trackIndex, clipIndex);
    if (!clip || !canEditTrack(trackIndex) || !clip->isOverlay() || duration <= 0 || !transform.rect.isValid()
        || !std::isfinite(transform.rotation) || !std::isfinite(transform.rect.x()) || !std::isfinite(transform.rect.y())
        || !std::isfinite(transform.rect.width()) || !std::isfinite(transform.rect.height())
        || (transform == clip->image && duration == clip->length())) {
        return false;
    }
    Clip image = *clip;
    // Still images have no intrinsic end. The editor can extend the visible section in time.
    if (duration > std::numeric_limits<int>::max() - image.inFrame)
        return false;
    image.outFrame = image.inFrame + duration;
    image.sourceLength = qMax(image.sourceLength, image.outFrame);
    image.image = transform;
    if (!fits(timelineTracks.at(trackIndex), image, clipIndex))
        return false;
    timelineTracks[trackIndex].clips[clipIndex] = image;
    return true;
}

namespace {

bool validVideoTransform(const TimelineProject::VideoTransform& t)
{
    const auto crop = [](double a, double b) { return a >= 0 && b >= 0 && a + b <= 0.95; };
    return crop(t.cropLeft, t.cropRight) && crop(t.cropTop, t.cropBottom)
        && std::abs(t.x) <= 1 && std::abs(t.y) <= 1 && t.scale >= 0.1 && t.scale <= 4.0;
}

int scaledFrame(int frame, double speed)
{
    return static_cast<int>(qMin(std::floor(frame / speed + 1e-8), static_cast<double>(std::numeric_limits<int>::max())));
}

} // namespace

bool TimelineProject::setVideoTransform(int trackIndex, int clipIndex, const VideoTransform& transform)
{
    const auto* clip = findClip(trackIndex, clipIndex);
    if (!clip || !canEditTrack(trackIndex) || !clip->hasVideo() || !validVideoTransform(transform) || clip->video == transform)
        return false;
    timelineTracks[trackIndex].clips[clipIndex].video = transform;
    return true;
}

bool TimelineProject::setEffects(int trackIndex, int clipIndex, const TimelineLook::Effects& effects)
{
    const auto* clip = findClip(trackIndex, clipIndex);
    if (!clip || !canEditTrack(trackIndex) || (!clip->hasVideo() && !clip->isOverlay())
        || !TimelineLook::valid(effects) || clip->effects == effects)
        return false;
    timelineTracks[trackIndex].clips[clipIndex].effects = effects;
    return true;
}

bool TimelineProject::replaceSource(int track, int index, const QString& path, int sourceLength, bool linked)
{
    const auto* clip = findClip(track, index);
    if (!clip || !canEditTrack(track) || path.isEmpty() || clip->streams == Streams::Title || clip->sourcePath == path)
        return false;
    const auto peer = linked ? linkedClip(track, index) : ClipLocation{-1, -1};
    TimelineProject draft = *this;
    const auto swapSource = [&](int lane, int at) {
        auto& item = draft.timelineTracks[lane].clips[at];
        const int length = item.streams == Streams::StillImage ? item.sourceLength : scaledFrame(sourceLength, item.speed);
        if (!canEditTrack(lane) || length < item.outFrame)
            return false;
        item.sourcePath = path;
        item.sourceLength = length;
        return true;
    };
    if (!swapSource(track, index) || (peer.track >= 0 && !swapSource(peer.track, peer.clip)))
        return false;
    draft.normalizeCrossfades();
    *this = std::move(draft);
    return true;
}

bool TimelineProject::setSpeed(int trackIndex, int clipIndex, double speed, bool linked)
{
    const auto* clip = findClip(trackIndex, clipIndex);
    if (!clip || !canEditTrack(trackIndex) || clip->isOverlay() || !(speed >= 0.25 && speed <= 4.0) || speed == clip->speed)
        return false;
    const auto peer = linked ? linkedClip(trackIndex, clipIndex) : ClipLocation{-1, -1};
    TimelineProject draft = *this;
    const auto retime = [&](int lane, int index) {
        Clip item = *findClip(lane, index);
        const double ratio = speed / item.speed;
        item.sourceLength = scaledFrame(item.sourceLength, ratio);
        item.inFrame = scaledFrame(item.inFrame, ratio);
        item.outFrame = scaledFrame(item.outFrame, ratio);
        item.speed = speed;
        QList<TimelineLook::Key> keys;
        for (auto key : item.effects.keys) {
            key.frame = scaledFrame(key.frame, ratio);
            if (!keys.isEmpty() && keys.last().frame == key.frame)
                keys.last() = key;
            else
                keys.append(key);
        }
        item.effects.keys = std::move(keys);
        if (!canEditTrack(lane) || item.length() <= 0 || !fits(timelineTracks.at(lane), item, index))
            return false;
        item.fadeIn = qMin(item.fadeIn, item.length());
        item.fadeOut = qMin(item.fadeOut, item.length());
        item.crossfade = 0;
        draft.timelineTracks[lane].clips[index] = item;
        return true;
    };
    if (!retime(trackIndex, clipIndex) || (peer.track >= 0 && !retime(peer.track, peer.clip)))
        return false;
    draft.normalizeCrossfades();
    *this = std::move(draft);
    return true;
}

int TimelineProject::crossfadeLength(int trackIndex, int clipIndex) const
{
    const auto* outgoing = findClip(trackIndex, clipIndex);
    if (!outgoing || outgoing->crossfade <= 0)
        return 0;
    const auto* incoming = findClip(trackIndex, clipIndex + 1);
    // The overlap borrows a source handle from the outgoing clip. Timeline clips still never overlap.
    const bool audioOnly = incoming && outgoing->streams == Streams::AudioOnly && incoming->streams == Streams::AudioOnly;
    return incoming && ((outgoing->hasVideo() && incoming->hasVideo()) || audioOnly) && outgoing->endFrame() == incoming->startFrame
        && outgoing->crossfade < incoming->length() && outgoing->crossfade <= outgoing->sourceLength - outgoing->outFrame
        ? outgoing->crossfade : 0;
}

bool TimelineProject::setCrossfade(int trackIndex, int clipIndex, int frames)
{
    const auto* outgoing = findClip(trackIndex, clipIndex);
    if (!outgoing || !canEditTrack(trackIndex) || frames < 0)
        return false;
    if (frames == 0) {
        const int fade = crossfadeLength(trackIndex, clipIndex);
        if (fade == 0)
            return false;
        Clip restored = *outgoing;
        restored.outFrame += fade;
        restored.crossfade = 0;
        if (!applyTrim(trackIndex, clipIndex, restored, true))
            return false;
        normalizeCrossfades();
        return true;
    }
    const auto* incoming = findClip(trackIndex, clipIndex + 1);
    const bool audioOnly = incoming && outgoing->streams == Streams::AudioOnly && incoming->streams == Streams::AudioOnly;
    if (!incoming || (!(outgoing->hasVideo() && incoming->hasVideo()) && !audioOnly) || outgoing->crossfade != 0
        || outgoing->length() <= frames || incoming->length() <= frames || outgoing->endFrame() != incoming->startFrame
        || !outgoing->link.isEmpty() || !incoming->link.isEmpty())
        return false;
    // Use the two existing shots even if they have no unused media. Shorten this lane by the overlap.
    Clip shortened = *outgoing;
    shortened.outFrame -= frames;
    shortened.crossfade = frames;
    applyTrim(trackIndex, clipIndex, shortened, true);
    normalizeCrossfades();
    return true;
}

void TimelineProject::normalizeCrossfades()
{
    for (int lane = 0; lane < timelineTracks.size(); ++lane) {
        for (int index = 0; index < timelineTracks.at(lane).clips.size(); ++index) {
            if (timelineTracks.at(lane).clips.at(index).crossfade != 0 && crossfadeLength(lane, index) == 0)
                timelineTracks[lane].clips[index].crossfade = 0;
        }
    }
}

bool TimelineProject::relinkSource(const QString& previous, const QString& replacement, int mediaLength)
{
    if (previous == replacement || replacement.isEmpty())
        return false;
    bool found = false;
    for (const auto& track : tracks()) {
        for (const auto& clip : track.clips) {
            if (clip.sourcePath != previous)
                continue;
            if (clip.streams != Streams::StillImage && scaledFrame(mediaLength, clip.speed) < clip.outFrame)
                return false;
            found = true;
        }
    }
    if (!found)
        return false;
    // Validate every occurrence before replacing any of them, including detached audio and cuts.
    for (auto& track : timelineTracks) {
        for (auto& clip : track.clips) {
            if (clip.sourcePath == previous) {
                clip.sourcePath = replacement;
                if (clip.streams != Streams::StillImage)
                    clip.sourceLength = scaledFrame(mediaLength, clip.speed);
            }
        }
    }
    normalizeCrossfades();
    return true;
}

namespace {

constexpr int projectVersion = 4;

QString projectMessage(const char* message)
{
    return QCoreApplication::translate("TimelineProject", message);
}

QString savedSource(const QDir& base, const QString& source)
{
    // Nearby media travels with the project. Media in other locations keeps its absolute path.
    const QString relative = base.relativeFilePath(QFileInfo(source).absoluteFilePath());
    return QDir::isRelativePath(relative) && relative != QStringLiteral("..") && !relative.startsWith(QStringLiteral("../"))
        ? relative : QFileInfo(source).absoluteFilePath();
}

const char* streamNames[] = {"audio-video", "video", "audio", "image", "title"};

QJsonObject saveEffects(const TimelineLook::Effects& effects)
{
    QJsonArray keys;
    for (const auto& key : effects.keys) {
        const auto& m = key.motion;
        keys.append(QJsonArray{key.frame, m.x, m.y, m.scale, m.rotation, m.opacity, static_cast<int>(key.easing)});
    }
    return {{"motion", effects.motionEnabled}, {"color", effects.colorEnabled}, {"filters", effects.filtersEnabled},
        {"exposure", effects.exposure}, {"contrast", effects.contrast}, {"saturation", effects.saturation},
        {"temperature", effects.temperature}, {"tint", effects.tint}, {"blur", effects.blur},
        {"sharpen", effects.sharpen}, {"vignette", effects.vignette}, {"keys", keys},
        {"blurEnabled", effects.blurEnabled}, {"sharpenEnabled", effects.sharpenEnabled}, {"vignetteEnabled", effects.vignetteEnabled}};
}

TimelineLook::Effects loadEffects(const QJsonObject& data)
{
    TimelineLook::Effects effects;
    effects.motionEnabled = data.value("motion").toBool(true);
    effects.colorEnabled = data.value("color").toBool(true);
    effects.filtersEnabled = data.value("filters").toBool(true);
    effects.blurEnabled = data.value("blurEnabled").toBool(true);
    effects.sharpenEnabled = data.value("sharpenEnabled").toBool(true);
    effects.vignetteEnabled = data.value("vignetteEnabled").toBool(true);
    effects.exposure = data.value("exposure").toInt();
    effects.contrast = data.value("contrast").toInt();
    effects.saturation = data.value("saturation").toInt();
    effects.temperature = data.value("temperature").toInt();
    effects.tint = data.value("tint").toInt();
    effects.blur = data.value("blur").toInt();
    effects.sharpen = data.value("sharpen").toInt();
    effects.vignette = data.value("vignette").toInt();
    for (const auto& item : data.value("keys").toArray()) {
        const auto key = item.toArray();
        if (key.size() != 7)
            continue;
        effects.keys.append(TimelineLook::Key{key.at(0).toInt(-1), {key.at(1).toDouble(), key.at(2).toDouble(),
            key.at(3).toDouble(), key.at(4).toDouble(), key.at(5).toDouble()}, static_cast<TimelineLook::Easing>(key.at(6).toInt(-1))});
    }
    return effects;
}

} // namespace

bool TimelineProject::saveFile(const QString& path, QString& error, const QString& recoveryLabel) const
{
    error.clear();
    const QDir base = QFileInfo(path).absoluteDir();
    QJsonArray lanes;
    for (const auto& track : tracks()) {
        QJsonArray clips;
        for (const auto& clip : track.clips) {
            QJsonObject entry{{"source", clip.streams == Streams::Title ? QString{} : savedSource(base, clip.sourcePath)},
                              {"sourceLength", clip.sourceLength},
                              {"in", clip.inFrame}, {"out", clip.outFrame}, {"start", clip.startFrame},
                              {"streams", QString::fromLatin1(streamNames[static_cast<int>(clip.streams)])},
                              {"volume", clip.volume}, {"fadeIn", clip.fadeIn}, {"fadeOut", clip.fadeOut}, {"link", clip.link}};
            if (clip.streams == Streams::Title) {
                entry.insert("title", clip.title);
                if (clip.caption)
                    entry.insert("caption", true);
                const auto& style = clip.titleStyle;
                entry.insert("titleStyle", QJsonObject{{"family", style.family}, {"size", style.size},
                    {"textColor", static_cast<qint64>(style.textColor)}, {"backgroundColor", static_cast<qint64>(style.backgroundColor)},
                    {"bold", style.bold}, {"italic", style.italic}, {"alignment", style.alignment}});
            }
            if (!(clip.effects == TimelineLook::Effects{}))
                entry.insert("effects", saveEffects(clip.effects));
            if (clip.speed != 1)
                entry.insert("speed", clip.speed);
            if (clip.crossfade != 0)
                entry.insert("crossfade", clip.crossfade);
            if (clip.video != VideoTransform{}) {
                const auto& v = clip.video;
                entry.insert("video", QJsonObject{{"left", v.cropLeft}, {"top", v.cropTop}, {"right", v.cropRight},
                    {"bottom", v.cropBottom}, {"x", v.x}, {"y", v.y}, {"scale", v.scale}});
            }
            if (clip.isOverlay()) {
                const auto& rect = clip.image.rect;
                entry.insert("image", QJsonObject{{"x", rect.x()}, {"y", rect.y()}, {"width", rect.width()},
                    {"height", rect.height()}, {"stretch", clip.image.stretch}, {"rotation", clip.image.rotation}});
            }
            clips.append(entry);
        }
        lanes.append(QJsonObject{{"clips", clips}, {"muted", track.muted}, {"solo", track.solo},
            {"name", track.name}, {"locked", track.locked}, {"pictureHidden", track.pictureHidden},
            {"gain", track.gain}, {"pan", track.pan}, {"dialogue", track.dialogue}, {"duck", track.duck}});
    }
    const auto& f = format();
    const QJsonObject profile{{"width", f.width}, {"height", f.height}, {"rateNumerator", f.rateNumerator},
                              {"rateDenominator", f.rateDenominator}, {"sampleAspectNumerator", f.sampleAspectNumerator},
                              {"sampleAspectDenominator", f.sampleAspectDenominator}, {"colorspace", f.colorspace},
                              {"matchClip", f.matchClip}, {"scaling", f.scaling == Scaling::Fill ? "fill" : "fit"}};
    QJsonObject root{{"type", "VideoEditorProject"}, {"version", projectVersion}, {"format", profile}, {"tracks", lanes}};
    const auto markers = range();
    root.insert("range", QJsonObject{{"in", markers.in}, {"out", markers.out}});
    QJsonArray namedMarkers;
    for (auto it = timelineMarkers.cbegin(); it != timelineMarkers.cend(); ++it) {
        if (it.key() < frameCount())
            namedMarkers.append(QJsonArray{it.key(), it.value()});
    }
    root.insert("markers", namedMarkers);
    root.insert("limitMaster", limitMaster);
    if (!recoveryLabel.isEmpty())
        root.insert("recoveryLabel", recoveryLabel);

    // Write to a sibling temporary file and commit only after the complete document is on disk.
    QSaveFile file(path);
    const QByteArray text = QJsonDocument(root).toJson();
    if (!file.open(QIODevice::WriteOnly) || file.write(text) != text.size() || !file.commit()) {
        error = file.errorString();
        return false;
    }
    return true;
}

bool TimelineProject::archiveTo(const QString& path, QString& error, const std::function<bool(int)>& progress) const
{
    error.clear();
    const QFileInfo target(path);
    if (path.isEmpty() || target.exists() || !target.dir().exists()) {
        error = projectMessage("Choose a new archive folder inside an existing directory.");
        return false;
    }

    // Copy each distinct source once, even when it appears in cuts or detached A/V pairs.
    QHash<QString, QString> copies;
    QList<QPair<QString, QFileInfo>> sources;
    qint64 totalBytes = 0;
    for (const auto& track : tracks()) {
        for (const auto& clip : track.clips) {
            if (clip.sourcePath.isEmpty() || copies.contains(clip.sourcePath))
                continue;
            QFileInfo source(clip.sourcePath);
            if (!source.isFile() || source.size() > std::numeric_limits<qint64>::max() - totalBytes) {
                error = projectMessage("Cannot archive source: %1").arg(clip.sourcePath);
                return false;
            }
            copies.insert(clip.sourcePath, {});
            // Cache the discovery-time metadata for the check after copying.
            source.stat();
            sources.append({clip.sourcePath, source});
            totalBytes += source.size();
        }
    }

    // Keep an incomplete archive invisible and let the temporary directory clean it up on failure.
    QTemporaryDir staging(target.dir().filePath(QStringLiteral(".videoeditor-archive-XXXXXX")));
    if (!staging.isValid() || !QDir(staging.path()).mkdir(QStringLiteral("Media"))) {
        error = projectMessage("Could not create the archive's temporary folder.");
        return false;
    }
    QByteArray buffer(1024 * 1024, Qt::Uninitialized);
    qint64 copiedBytes = 0;
    int number = 0;
    int lastPercent = -1;
    for (const auto& [sourcePath, source] : sources) {
        const auto suffix = source.suffix().left(30);
        const auto filename = QStringLiteral("Media/%1-%2%3").arg(++number)
            .arg(source.completeBaseName().left(160), suffix.isEmpty() ? QString{} : QStringLiteral(".") + suffix);
        const auto copyPath = staging.filePath(filename);
        QFile input(source.filePath());
        QFile output(copyPath);
        qint64 remaining = source.size();
        if (!input.open(QIODevice::ReadOnly) || !output.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
            error = projectMessage("Could not copy %1 to the archive.").arg(source.fileName());
            return false;
        }
        while (remaining > 0) {
            const auto count = input.read(buffer.data(), qMin<qint64>(buffer.size(), remaining));
            if (count <= 0 || output.write(buffer.constData(), count) != count) {
                error = projectMessage("Could not copy %1 to the archive.").arg(source.fileName());
                return false;
            }
            remaining -= count;
            copiedBytes += count;
            const int percent = static_cast<int>(99.0 * copiedBytes / totalBytes);
            if (progress && (percent != lastPercent || copiedBytes % (16 * 1024 * 1024) < count) && !progress(percent))
                return false;
            lastPercent = percent;
        }
        if (!output.flush() || input.size() != source.size() || QFileInfo(source.filePath()).lastModified() != source.lastModified()) {
            error = projectMessage("Could not finish copying %1. Check that the source stayed unchanged.").arg(source.fileName());
            return false;
        }
        copies[sourcePath] = copyPath;
    }

    TimelineProject archived = *this;
    for (auto& track : archived.timelineTracks) {
        for (auto& clip : track.clips) {
            if (!clip.sourcePath.isEmpty())
                clip.sourcePath = copies.value(clip.sourcePath);
        }
    }
    if (progress && !progress(99))
        return false;
    const auto projectFile = staging.filePath(target.fileName() + QStringLiteral(".veproj"));
    if (!archived.saveFile(projectFile, error))
        return false;
    if (!QDir().rename(staging.path(), target.absoluteFilePath())) {
        error = projectMessage("Could not finish the archive. Check the destination and try a new folder name.");
        return false;
    }
    staging.setAutoRemove(false);
    return true;
}

bool TimelineProject::loadFile(const QString& path, TimelineProject& result, QString& error, QString* recoveryLabel)
{
    error.clear();
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        error = file.errorString();
        return false;
    }
    QJsonParseError parse;
    const auto root = QJsonDocument::fromJson(file.readAll(), &parse).object();
    if (parse.error != QJsonParseError::NoError) {
        error = parse.errorString();
        return false;
    }
    if (root.value("type").toString() != QStringLiteral("VideoEditorProject")) {
        error = projectMessage("This file is not a Video Editor project.");
        return false;
    }
    const int version = root.value("version").toInt();
    if (version < 1 || version > projectVersion) {
        error = projectMessage("This project file version is unsupported.");
        return false;
    }

    const auto profile = root.value("format").toObject();
    TimelineProject loaded;
    auto& f = loaded.projectFormat;
    f = Format{profile.value("width").toInt(), profile.value("height").toInt(), profile.value("rateNumerator").toInt(),
               profile.value("rateDenominator").toInt(), profile.value("sampleAspectNumerator").toInt(),
               profile.value("sampleAspectDenominator").toInt(), profile.value("colorspace").toInt(-1)};
    f.matchClip = profile.value("matchClip").toBool(true);
    f.scaling = profile.value("scaling").toString() == QStringLiteral("fill") ? Scaling::Fill : Scaling::Fit;
    if (f.width <= 0 || f.height <= 0 || f.width > 32768 || f.height > 32768 || f.rateNumerator <= 0
        || f.rateDenominator <= 0 || f.sampleAspectNumerator <= 0 || f.sampleAspectDenominator <= 0 || f.colorspace < 0
        || static_cast<qint64>(f.width) * f.sampleAspectNumerator > std::numeric_limits<int>::max()
        || static_cast<qint64>(f.height) * f.sampleAspectDenominator > std::numeric_limits<int>::max()) {
        error = projectMessage("The timeline format is invalid.");
        return false;
    }

    const auto lanes = root.value("tracks").toArray();
    if (lanes.isEmpty()) {
        error = projectMessage("The project is missing its timeline tracks.");
        return false;
    }
    const QDir base = QFileInfo(path).absoluteDir();
    loaded.timelineTracks.clear();
    for (const auto& lane : lanes) {
        const auto track = lane.toObject();
        if (!track.value("clips").isArray()) {
            error = projectMessage("The project contains an invalid track.");
            return false;
        }
        loaded.addTrack();
        auto& destination = loaded.timelineTracks.last();
        destination.muted = track.value("muted").toBool();
        destination.solo = track.value("solo").toBool();
        destination.name = track.value("name").toString();
        destination.locked = track.value("locked").toBool();
        destination.pictureHidden = track.value("pictureHidden").toBool();
        destination.gain = qBound(0, track.value("gain").toInt(100), 200);
        destination.pan = qBound(-100, track.value("pan").toInt(), 100);
        destination.dialogue = track.value("dialogue").toBool();
        destination.duck = track.value("duck").toBool();
        for (const auto& item : track.value("clips").toArray()) {
            const auto entry = item.toObject();
            const auto source = entry.value("source").toString();
            const auto stream = entry.value("streams").toString();
            const auto streamType = std::find_if(std::begin(streamNames), std::end(streamNames), [&](const char* candidate) {
                return stream == QString::fromLatin1(candidate);
            });
            Clip clip{source.isEmpty() ? QString{} : QDir::cleanPath(base.absoluteFilePath(source)),
                      entry.value("sourceLength").toInt(-1), entry.value("in").toInt(-1), entry.value("out").toInt(-1),
                      entry.value("start").toInt(-1), static_cast<Streams>(streamType - std::begin(streamNames)),
                      entry.value("volume").toInt(-1)};
            clip.title = entry.value("title").toString();
            clip.link = entry.value("link").toString();
            clip.fadeIn = entry.value("fadeIn").toInt(0);
            clip.fadeOut = entry.value("fadeOut").toInt(0);
            clip.speed = entry.value("speed").toDouble(1);
            clip.crossfade = entry.value("crossfade").toInt();
            clip.caption = clip.streams == Streams::Title && entry.value("caption").toBool();
            clip.effects = loadEffects(entry.value("effects").toObject());
            const auto v = entry.value("video").toObject();
            clip.video = VideoTransform{v.value("left").toDouble(), v.value("top").toDouble(), v.value("right").toDouble(),
                v.value("bottom").toDouble(), v.value("x").toDouble(), v.value("y").toDouble(), v.value("scale").toDouble(1)};
            const bool missingSource = clip.streams == Streams::Title ? clip.title.trimmed().isEmpty() : source.isEmpty();
            if (missingSource || streamType == std::end(streamNames) || clip.inFrame < 0 || clip.outFrame <= clip.inFrame
                || clip.sourceLength < clip.outFrame || clip.startFrame < destination.endFrame() || clip.volume < 0
                || clip.volume > 200 || clip.fadeIn < 0 || clip.fadeOut < 0 || clip.speed < 0.25 || clip.speed > 4
                || (clip.isOverlay() && clip.speed != 1) || clip.crossfade < 0 || !validVideoTransform(clip.video)
                || !TimelineLook::valid(clip.effects)
                || !fits(destination, clip)) {
                error = projectMessage("The project contains an invalid or overlapping clip.");
                return false;
            }
            if (clip.isOverlay()) {
                const auto image = entry.value("image").toObject();
                const auto missing = std::numeric_limits<double>::quiet_NaN();
                const double x = image.value("x").toDouble(missing);
                const double y = image.value("y").toDouble(missing);
                const double width = image.value("width").toDouble(missing);
                const double height = image.value("height").toDouble(missing);
                const double rotation = image.value("rotation").toDouble(missing);
                if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(width) || !std::isfinite(height)
                    || width <= 0 || height <= 0 || !std::isfinite(rotation) || !image.value("stretch").isBool()) {
                    error = projectMessage("The project contains an invalid image transform.");
                    return false;
                }
                clip.image = ImageTransform{QRectF(x, y, width, height), image.value("stretch").toBool(), rotation};
            }
            if (clip.streams == Streams::Title) {
                const auto style = entry.value("titleStyle").toObject();
                clip.titleStyle = TitleStyle{style.value("family").toString(), qBound(12, style.value("size").toInt(94), 200),
                    static_cast<quint32>(style.value("textColor").toInteger(0xffffffff)),
                    static_cast<quint32>(style.value("backgroundColor").toInteger()), style.value("bold").toBool(true),
                    style.value("italic").toBool(), qBound(0, style.value("alignment").toInt(1), 2)};
            }
            destination.clips.append(clip);
        }
    }
    const auto markers = root.value("range").toObject();
    loaded.setRange({markers.value("in").toInt(-1), markers.value("out").toInt(-1)});
    for (const auto& item : root.value("markers").toArray()) {
        const auto marker = item.toArray();
        if (marker.size() == 2)
            loaded.setMarker(marker.at(0).toInt(-1), marker.at(1).toString());
    }
    loaded.limitMaster = root.value("limitMaster").toBool();
    loaded.normalizeCrossfades();
    // Only replace the caller's current project after the whole document has passed validation.
    result = std::move(loaded);
    if (recoveryLabel)
        *recoveryLabel = root.value("recoveryLabel").toString();
    return true;
}

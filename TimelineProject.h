#pragma once

#include <functional>

#include "TimelineLook.h"

#include <QList>
#include <QHashFunctions>
#include <QMap>
#include <QRectF>
#include <QString>
#include <QtGlobal>

// Pure editing state. The workspace turns this model into an MLT graph for playback or export.
class TimelineProject
{
public:
    enum class Scaling { Fit, Fill };

    struct Format
    {
        // Keep the rate as a fraction so rates such as 29.97 fps retain frame-accurate timing.
        int width = 1920;
        int height = 1080;
        int rateNumerator = 25;
        int rateDenominator = 1;
        int sampleAspectNumerator = 1;
        int sampleAspectDenominator = 1;
        int colorspace = 709;
        bool matchClip = true;
        Scaling scaling = Scaling::Fit;

        double secondsAtFrame(int frame) const;
        int frameAtSeconds(double seconds, int lastFrame) const;
    };

    enum class Streams { AudioVideo, VideoOnly, AudioOnly, StillImage, Title };

    struct ImageTransform
    {
        // Measure the box relative to the canvas so the same layout scales to other resolutions.
        QRectF rect{0.25, 0.25, 0.5, 0.5};
        bool stretch = false;
        double rotation = 0.0; // Clockwise degrees in display space.

        bool operator==(const ImageTransform& other) const
        {
            return rect == other.rect && stretch == other.stretch && rotation == other.rotation;
        }
    };

    struct TitleStyle
    {
        QString family;
        int size = 94; // Maximum pixel size on the title's 1200 by 250 reference surface.
        quint32 textColor = 0xffffffff;
        quint32 backgroundColor = 0x00000000;
        bool bold = true;
        bool italic = false;
        int alignment = 1; // Left, center, right.
        bool operator==(const TitleStyle& other) const
        {
            return family == other.family && size == other.size && textColor == other.textColor
                && backgroundColor == other.backgroundColor && bold == other.bold && italic == other.italic
                && alignment == other.alignment;
        }
    };

    struct VideoTransform
    {
        // Crop fractions are measured from each source edge. Position is a canvas offset.
        double cropLeft = 0, cropTop = 0, cropRight = 0, cropBottom = 0;
        double x = 0, y = 0, scale = 1;
        bool operator==(const VideoTransform& other) const
        {
            return cropLeft == other.cropLeft && cropTop == other.cropTop && cropRight == other.cropRight
                && cropBottom == other.cropBottom && x == other.x && y == other.y && scale == other.scale;
        }
        bool operator!=(const VideoTransform& other) const { return !(*this == other); }
    };

    struct Range
    {
        int in = -1;
        int out = -1; // Exclusive. An unset marker is -1.
        bool complete() const { return in >= 0 && out > in; }
        bool operator==(const Range& other) const { return in == other.in && out == other.out; }
    };

    struct Clip
    {
        QString sourcePath;
        int sourceLength;
        int inFrame;
        int outFrame;
        int startFrame;
        Streams streams;
        int volume = 100;
        ImageTransform image;
        QString title;
        QString link;
        int fadeIn = 0;
        int fadeOut = 0;
        TitleStyle titleStyle;
        VideoTransform video;
        double speed = 1.0; // Source trim is expressed on this clip's retimed frame clock.
        int crossfade = 0; // Outgoing source frames blended into the next clip at the cut.
        TimelineLook::Effects effects;
        bool caption = false;

        // In/out refer to the source file. Start/end refer to the timeline. Both end points are exclusive.
        int length() const { return outFrame - inFrame; }
        int endFrame() const { return startFrame + length(); }
        bool hasAudio() const { return streams == Streams::AudioOnly || streams == Streams::AudioVideo; }
        bool isOverlay() const { return streams == Streams::StillImage || streams == Streams::Title; }
        bool hasVideo() const { return streams == Streams::AudioVideo || streams == Streams::VideoOnly; }
    };

    struct Track
    {
        // Sorted by timeline start, with gaps allowed and overlaps forbidden within a track.
        QList<Clip> clips;
        bool muted = false;
        bool solo = false;
        QString name;
        bool locked = false;
        bool pictureHidden = false;
        int gain = 100;
        int pan = 0;
        bool dialogue = false;
        bool duck = false;

        int endFrame() const;
        int clipAt(int frame) const;
    };

    struct ClipLocation
    {
        int track;
        int clip;
        bool operator==(const ClipLocation& other) const { return track == other.track && clip == other.clip; }
        friend size_t qHash(const ClipLocation& at, size_t seed = 0) { return qHashMulti(seed, at.track, at.clip); }
    };

    const QList<Track>& tracks() const { return timelineTracks; }
    const Format& format() const { return projectFormat; }
    void setFormat(Format format) { projectFormat = format; }
    int frameCount() const;
    Range range() const;
    bool setRange(Range range);
    const QMap<int, QString>& markers() const { return timelineMarkers; }
    bool setMarker(int frame, const QString& name);
    bool removeMarker(int frame);
    bool masterLimiter() const { return limitMaster; }
    bool setMasterLimiter(bool enabled);
    void addTrack();
    bool renameTrack(int track, const QString& name);
    bool moveTrack(int from, int to);
    bool removeTrack(int track);
    bool toggleTrackLock(int track);
    bool toggleTrackPicture(int track);
    bool canEditTrack(int track) const;
    bool toggleTrackAudio(int trackIndex, bool solo);
    bool setTrackMix(int trackIndex, int gain, int pan, bool dialogue, bool duck);
    bool append(int trackIndex, const QString& sourcePath, int sourceLength, Streams streams = Streams::AudioVideo);
    int insertCopy(int track, Clip clip, int start);
    bool replaceSource(int track, int index, const QString& path, int sourceLength, bool linked);
    bool closeGap(int track, int frame, bool sync);
    bool trim(int trackIndex, int clipIndex, int inFrame, int outFrame, bool ripple = false, bool linked = false, bool sync = false);
    bool trimEdge(int trackIndex, int clipIndex, bool left, int position, bool ripple, bool linked = false, bool sync = false);
    bool split(int trackIndex, int frame, bool linked = false);
    bool remove(int trackIndex, int clipIndex, bool ripple = false, bool linked = false, bool sync = false);
    bool canMove(int fromTrack, int clipIndex, int toTrack, int startFrame, bool linked = false) const;
    int move(int fromTrack, int clipIndex, int toTrack, int startFrame, bool linked = false);
    QList<ClipLocation> moveGroupMembers(const QList<ClipLocation>& selection, bool linked) const;
    bool canMoveGroup(const QList<ClipLocation>& members, int trackDelta, int frameDelta) const;
    QList<ClipLocation> moveGroup(const QList<ClipLocation>& members, int trackDelta, int frameDelta);
    bool detachAudio(int trackIndex, int clipIndex);
    ClipLocation linkedClip(int trackIndex, int clipIndex) const;
    bool linkMatchingClip(int trackIndex, int clipIndex);
    bool unlinkClip(int trackIndex, int clipIndex);
    bool setVolume(int trackIndex, int clipIndex, int percent);
    bool setFades(int trackIndex, int clipIndex, int fadeIn, int fadeOut);
    bool addTitle(int trackIndex, int start, int duration, const QString& text, bool caption = false);
    bool setTitle(int trackIndex, int clipIndex, const QString& text);
    bool setTitle(int trackIndex, int clipIndex, const QString& text, const TitleStyle& style);
    bool setImageTransform(int trackIndex, int clipIndex, ImageTransform transform, int duration);
    bool setVideoTransform(int trackIndex, int clipIndex, const VideoTransform& transform);
    bool setEffects(int trackIndex, int clipIndex, const TimelineLook::Effects& effects);
    bool setSpeed(int trackIndex, int clipIndex, double speed, bool linked);
    int crossfadeLength(int trackIndex, int clipIndex) const;
    bool setCrossfade(int trackIndex, int clipIndex, int frames);
    void normalizeCrossfades();
    bool relinkSource(const QString& previous, const QString& replacement, int mediaLength);

    bool saveFile(const QString& path, QString& error, const QString& recoveryLabel = {}) const;
    bool archiveTo(const QString& path, QString& error, const std::function<bool(int)>& progress = {}) const;
    static bool loadFile(const QString& path, TimelineProject& result, QString& error, QString* recoveryLabel = nullptr);

private:
    const Clip* findClip(int trackIndex, int clipIndex) const;
    static bool fits(const Track& track, const Clip& clip, int ignoredClip = -1);
    static int insert(Track& track, const Clip& clip);
    bool applyTrim(int trackIndex, int clipIndex, const Clip& clip, bool ripple);
    bool trimTogether(int trackIndex, int clipIndex, const Clip& clip, bool ripple, bool linked, bool sync);
    bool shiftTracks(int boundary, int delta, int firstExcluded, int secondExcluded);
    bool splitOne(int trackIndex, int clipIndex, int frame);

    Format projectFormat;
    Range markedRange;
    QMap<int, QString> timelineMarkers;
    bool limitMaster = false;
    QList<Track> timelineTracks{Track{}};
};

#include "TimelineProject.h"

#include <QFile>
#include <QDir>
#include <QTemporaryDir>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
void require(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}
}

int main()
{
    try {
        TimelineProject project;
        TimelineProject::Format ntsc;
        ntsc.rateNumerator = 30000;
        ntsc.rateDenominator = 1001;
        const double trimEnd = ntsc.secondsAtFrame(43);
        require(ntsc.frameAtSeconds(0.480, 50) == 14 && ntsc.frameAtSeconds(trimEnd, 50) == 43,
                "Trim time did not snap to the nearest 29.97 fps frame.");
        require(ntsc.frameAtSeconds(200.0, 50) == 50, "Trim time exceeded the source length.");
        project.setFormat(ntsc);
        const auto base = [&]() -> const auto& { return project.tracks().first(); };
        require(base().clipAt(0) == -1 && !project.split(0, 0), "Empty timeline accepted a split.");
        require(project.append(0, QStringLiteral("first.mp4"), 50), "Could not add the first clip.");
        require(project.append(0, QStringLiteral("second.mp4"), 50), "Could not add the second clip.");
        require(project.trim(0, 0, 12, 36) && project.trim(0, 1, 4, 28), "Could not trim the clips.");
        require(project.frameCount() == 74 && base().clips.at(1).startFrame == 50, "Trim moved a neighboring clip.");
        require(base().clipAt(23) == 0 && base().clipAt(24) == -1 && base().clipAt(50) == 1,
                "Hit testing did not distinguish a cut boundary from a gap.");
        require(!project.trim(0, 0, -1, 24) && !project.trim(0, 0, 0, 51), "Invalid source range was accepted.");
        require(!project.split(0, 24) && project.split(0, 10), "Split did not respect the clip boundary.");
        require(base().clips.at(0).outFrame == 22 && base().clips.at(1).inFrame == 22,
                "The split lost or duplicated a source frame.");
        require(!project.canMove(0, 2, 0, 23), "Two clips could overlap on the same lane.");
        require(project.move(0, 2, 0, 24) == 2 && base().clips.at(2).startFrame == 24,
                "A clip could not be placed against its neighbor.");
        require(project.remove(0, 1) && base().clipAt(10) == -1 && project.frameCount() == 48,
                "Delete shifted another clip or failed to leave a gap.");
        require(project.format().rateDenominator == 1001, "Editing changed the project's frame rate.");

        project.addTrack();
        require(project.append(1, QStringLiteral("music.wav"), 30, TimelineProject::Streams::AudioOnly),
                "Could not add audio to a new track.");
        const auto audio = [&]() -> const auto& { return project.tracks().at(1); };
        require(audio().clips.first().startFrame == 0, "The first import did not start at zero.");
        require(project.move(1, 0, 1, 20) == 0 && project.canMove(0, 0, 1, 0),
                "A mixed-media lane rejected a video clip.");
        require(audio().clipAt(19) == -1 && audio().clipAt(20) == 0 && project.frameCount() == 50,
                "The audio track gap or project duration was incorrect.");
        require(project.split(1, 22) && audio().clips.at(1).startFrame == 22 && base().clips.size() == 2,
                "Editing the audio track changed the video track.");
        require(project.remove(1, 1) && project.remove(1, 0) && audio().endFrame() == 0
                    && project.frameCount() == 48,
                "The empty audio track still contributed to project duration.");

        require(project.detachAudio(0, 0) && !project.detachAudio(0, 0), "A clip was not detached exactly once.");
        const auto& videoPart = base().clips.first();
        const auto& audioPart = audio().clips.first();
        require(videoPart.streams == TimelineProject::Streams::VideoOnly
                    && audioPart.streams == TimelineProject::Streams::AudioOnly
                    && audioPart.startFrame == videoPart.startFrame && audioPart.inFrame == videoPart.inFrame
                    && audioPart.outFrame == videoPart.outFrame,
                "Detaching changed the trim or initial A/V alignment.");
        project.addTrack();
        TimelineProject linked = project;
        require(linked.unlinkClip(0, 0) && linked.linkMatchingClip(0, 0), "A matching detached pair could not be linked again.");
        require(linked.move(0, 0, 2, 30, true) == 0 && linked.tracks().at(1).clipAt(30) == 0,
                "Moving a linked clip did not shift its audio peer.");
        require(project.move(0, 0, 2, 30) == 0 && base().clipAt(0) == -1 && audio().clipAt(0) == 0,
                "Moving video changed the independently placed audio.");
        require(project.frameCount() == 48, "Moving one clip changed another track's duration.");

        TimelineProject ripple;
        require(ripple.append(0, QStringLiteral("one"), 50) && ripple.append(0, QStringLiteral("two"), 20),
                "Could not make a ripple timeline.");
        require(ripple.trimEdge(0, 0, false, 35, true) && ripple.tracks().first().clips.at(1).startFrame == 35,
                "Ripple trim did not shift the following edit.");
        require(ripple.trimEdge(0, 0, true, 5, false) && ripple.tracks().first().clips.first().startFrame == 5
                    && ripple.tracks().first().clips.first().endFrame() == 35, "Leading trim changed the trailing boundary.");
        require(ripple.remove(0, 0, true) && ripple.tracks().first().clips.first().startFrame == 5,
                "Ripple delete did not preserve the earlier gap.");

        TimelineProject maximum;
        require(maximum.append(0, QStringLiteral("max.mp4"), std::numeric_limits<int>::max()),
                "Could not use the maximum timeline length.");
        require(!maximum.append(0, QStringLiteral("extra.mp4"), 1), "Timeline length could overflow.");

        QTemporaryDir folder;
        require(folder.isValid(), "Could not make a project test folder.");
        TimelineProject features;
        const QString featureMovie = folder.filePath(QStringLiteral("movie.mp4"));
        require(features.append(0, featureMovie, 50) && features.append(0, featureMovie, 50)
                    && features.detachAudio(0, 0), "Could not seed a linked pair.");
        require(features.toggleTrackLock(1) && !features.split(0, 20, true)
                    && !features.trim(0, 0, 0, 40, false, true) && !features.remove(0, 0, false, true)
                    && features.tracks().at(0).clips.first().length() == 50 && features.toggleTrackLock(1),
                "Linked edits partially changed a pair with a locked partner.");
        require(features.split(0, 20, true) && features.linkedClip(0, 0).clip == 0 && features.linkedClip(0, 1).clip == 1,
                "Both halves of a linked cut did not receive their own pair.");
        features.addTrack();
        require(features.append(2, featureMovie, 10) && features.move(2, 0, 2, 50) == 0
                    && features.trim(0, 1, 20, 45, true, true, true) && features.tracks().at(2).clips.first().startFrame == 45
                    && features.tracks().at(1).clips.at(1).outFrame == 45
                    && features.remove(0, 1, true, true, true) && features.tracks().at(2).clips.first().startFrame == 20
                    && features.tracks().at(1).clips.size() == 1,
                "Sync ripple or paired trim/delete left clips at the wrong positions.");

        TimelineProject effects;
        const TimelineProject::TitleStyle style{QStringLiteral("Arial"), 72, 0xffe2aa5b, 0x80001122, false, true, 2};
        const TimelineProject::VideoTransform crop{0.12, 0.1, 0.02, 0, 0.1, 0, 1.2};
        require(effects.append(0, featureMovie, 50) && effects.append(0, featureMovie, 50)
                    && effects.setSpeed(0, 1, 2, true) && effects.setCrossfade(0, 0, 10)
                    && effects.frameCount() == 65 && effects.crossfadeLength(0, 0) == 10
                    && effects.setVideoTransform(0, 1, crop) && effects.setRange({40, 58}),
                "Speed, crossfade, crop, or range changed the expected edit boundaries.");
        effects.addTrack();
        require(effects.addTitle(1, 0, 20, QStringLiteral("Title")) && effects.setTitle(1, 0, QStringLiteral("Title"), style)
                    && effects.renameTrack(1, QStringLiteral("Graphics")) && effects.toggleTrackPicture(1)
                    && effects.moveTrack(1, 0) && effects.toggleTrackLock(0) && !effects.removeTrack(0),
                "Track or title styling controls did not update the model.");
        QString featureError;
        TimelineProject featureReload;
        const auto featureFile = folder.filePath(QStringLiteral("features.veproj"));
        require(effects.saveFile(featureFile, featureError) && TimelineProject::loadFile(featureFile, featureReload, featureError)
                    && featureReload.range() == TimelineProject::Range{40, 58} && featureReload.crossfadeLength(1, 0) == 10
                    && featureReload.tracks().at(0).name == QStringLiteral("Graphics") && featureReload.tracks().at(0).pictureHidden
                    && featureReload.tracks().at(0).locked && featureReload.tracks().at(0).clips.first().titleStyle == style
                    && featureReload.tracks().at(1).clips.at(1).speed == 2 && featureReload.tracks().at(1).clips.at(1).video == crop
                    && featureReload.toggleTrackLock(0) && featureReload.removeTrack(0),
                "A project round trip lost the new editing settings.");

        TimelineProject polish;
        TimelineLook::Effects look;
        look.blur = 42;
        look.blurEnabled = false;
        look.temperature = 18;
        look.keys = {{0, {0, 0, 1, 0, 0}, TimelineLook::Easing::In}, {20, {}, TimelineLook::Easing::Linear}};
        require(polish.append(0, featureMovie, 50) && polish.setEffects(0, 0, look)
                && std::abs(TimelineLook::motionAt(look, 10).opacity - 0.25) < 0.001
                && polish.split(0, 15) && polish.tracks().at(0).clips.at(1).effects == look,
                "Motion interpolation or splitting lost the source-based keys.");
        const auto copied = polish.tracks().at(0).clips.first();
        require(polish.insertCopy(0, copied, 65) == 2 && polish.closeGap(0, 55, false)
                && polish.tracks().at(0).clips.at(2).startFrame == 50
                && polish.replaceSource(0, 2, folder.filePath(QStringLiteral("replacement.mp4")), 60, false),
                "Clip duplication, gap removal or media replacement changed placement incorrectly.");
        polish.addTrack();
        require(polish.addTitle(1, 5, 15, QStringLiteral("Caption"), true) && polish.setMarker(5, QStringLiteral("Cue"))
                && polish.setTrackMix(0, 80, -25, false, true) && polish.setMasterLimiter(true)
                && polish.saveFile(featureFile, featureError) && TimelineProject::loadFile(featureFile, featureReload, featureError)
                && featureReload.markers().value(5) == QStringLiteral("Cue") && featureReload.masterLimiter()
                && featureReload.tracks().at(0).clips.first().effects == look && featureReload.tracks().at(0).pan == -25
                && featureReload.tracks().at(0).duck && featureReload.tracks().at(1).clips.first().caption,
                "Project round trip lost effects, caption, marker, or mix settings.");

        TimelineProject group;
        require(group.append(0, featureMovie, 10) && group.append(0, featureMovie, 10)
                && group.detachAudio(0, 0), "Could not seed clips and linked audio for a group move.");
        group.addTrack();
        group.addTrack();
        require(group.append(2, featureMovie, 10) && group.move(2, 0, 2, 30) == 0, "Could not seed an occupied target.");
        const QList<TimelineProject::ClipLocation> selected{{0, 0}, {0, 1}};
        const auto members = group.moveGroupMembers(selected, true);
        require(members == QList<TimelineProject::ClipLocation>{{0, 0}, {0, 1}, {1, 0}}, "Group did not include linked audio exactly once.");
        require(!group.canMoveGroup(members, 1, -1) && group.moveGroup(members, 1, 24).isEmpty()
                && group.tracks().at(0).clips.first().startFrame == 0, "An invalid group placement changed the edit.");
        require(group.toggleTrackLock(1) && group.moveGroup(members, 0, 3).isEmpty() && group.toggleTrackLock(1),
                "Group movement partly applied with a locked linked member.");
        const auto horizontal = group.moveGroup(members, 0, 3);
        require(horizontal == members && group.tracks().at(0).clips.at(1).startFrame == 13
                && group.tracks().at(1).clips.first().startFrame == 3, "Moving across a vacated group position failed.");
        const auto vertical = group.moveGroup(members, 1, 12);
        require(vertical == QList<TimelineProject::ClipLocation>{{1, 0}, {1, 1}, {2, 0}}
                && group.tracks().at(0).clips.isEmpty() && group.tracks().at(1).clips.at(1).startFrame == 25
                && group.linkedClip(1, 0) == TimelineProject::ClipLocation{2, 0}
                && group.tracks().at(2).clips.at(1).startFrame == 30,
                "Vertical group move changed track spacing, a link, or an untouched clip.");
        const QString source = folder.filePath(QStringLiteral("first.mp4"));
        require(project.relinkSource(QStringLiteral("first.mp4"), source, 50), "Could not relink all cut parts.");
        require(project.setVolume(1, 0, 65), "Could not set a retained clip's volume.");
        require(project.setFades(1, 0, 3, 5) && project.toggleTrackAudio(1, true) && project.toggleTrackAudio(2, false),
                "Could not configure fades and track controls.");
        const QString still = folder.filePath(QStringLiteral("overlay.png"));
        const TimelineProject::ImageTransform transform{QRectF(0.1, 0.2, 0.3, 0.4), true, 90};
        require(project.append(2, still, 25, TimelineProject::Streams::StillImage)
                    && project.setImageTransform(2, 1, transform, 15), "Could not add an image transform to test saving.");
        require(project.addTitle(0, 0, 10, QStringLiteral("Opening title")), "Could not add a title to a free gap.");
        auto savedFormat = project.format();
        savedFormat.matchClip = false;
        savedFormat.scaling = TimelineProject::Scaling::Fill;
        project.setFormat(savedFormat);
        const QString path = folder.filePath(QStringLiteral("fixture.veproj"));
        QString error;
        require(project.saveFile(path, error), "Could not write a project file.");
        QFile serialized(path);
        require(serialized.open(QIODevice::ReadOnly), "Could not inspect the project file.");
        const auto json = serialized.readAll();
        serialized.close();
        require(json.contains("\"source\": \"overlay.png\""), "Nearby media was not stored relative to the project.");
        TimelineProject reopened;
        require(TimelineProject::loadFile(path, reopened, error), "Could not reopen the saved project.");
        require(reopened.format().rateNumerator == 30000 && reopened.format().rateDenominator == 1001
                    && !reopened.format().matchClip && reopened.format().scaling == TimelineProject::Scaling::Fill
                    && reopened.frameCount() == project.frameCount() && reopened.tracks().at(0).clipAt(10) == -1,
                "The profile or timeline gaps changed after reopening.");
        require(reopened.tracks().at(1).clips.first().sourcePath == source && reopened.tracks().at(1).clips.first().volume == 65
                    && reopened.tracks().at(2).clips.at(1).image == transform
                    && reopened.tracks().at(2).clips.at(1).sourcePath == still
                    && reopened.tracks().at(1).clips.first().fadeIn == 3 && reopened.tracks().at(1).clips.first().fadeOut == 5
                    && reopened.tracks().at(1).solo && reopened.tracks().at(2).muted
                    && reopened.tracks().at(0).clips.first().title == QStringLiteral("Opening title"),
                "Saving lost the media paths, volume, or image transform.");
        require(serialized.open(QIODevice::WriteOnly | QIODevice::Truncate), "Could not prepare an invalid project.");
        serialized.write("{\"type\":\"VideoEditorProject\",\"version\":999}");
        serialized.close();
        require(!TimelineProject::loadFile(path, reopened, error) && !error.isEmpty()
                    && reopened.frameCount() == project.frameCount(), "An invalid version replaced a loaded project.");
        require(serialized.open(QIODevice::WriteOnly | QIODevice::Truncate), "Could not make a version 1 fixture.");
        serialized.write(R"({"type":"VideoEditorProject","version":1,"format":{"width":320,"height":180,
            "rateNumerator":25,"rateDenominator":1,"sampleAspectNumerator":1,"sampleAspectDenominator":1,"colorspace":709},
            "tracks":[{"kind":"video","clips":[]},{"kind":"audio","clips":[{"source":"sample.wav","sourceLength":25,
            "in":0,"out":25,"start":0,"streams":"audio","volume":100}]}]})");
        serialized.close();
        require(TimelineProject::loadFile(path, reopened, error) && reopened.append(1, QStringLiteral("movie.mp4"), 25),
                "A version 1 audio track did not migrate to a multipurpose track.");
        require(QDir(folder.path()).mkdir(QStringLiteral("first")) && QDir(folder.path()).mkdir(QStringLiteral("second")),
                "Could not make directories for archive fixtures.");
        const auto first = folder.filePath(QStringLiteral("first/shot.mp4"));
        const auto second = folder.filePath(QStringLiteral("second/shot.mp4"));
        for (const auto& clipPath : {first, second}) {
            QFile media(clipPath);
            require(media.open(QIODevice::WriteOnly) && media.write(clipPath.toUtf8()) > 0, "Could not write an archive fixture.");
        }
        TimelineProject archive;
        require(archive.append(0, first, 20) && archive.split(0, 10) && archive.append(0, second, 20), "Could not seed the archive project.");
        const auto archiveDir = folder.filePath(QStringLiteral("Bundle"));
        require(!archive.archiveTo(archiveDir, error, [](int) { return false; }) && error.isEmpty() && !QFile::exists(archiveDir),
                "Cancel left a partial archive.");
        require(archive.archiveTo(archiveDir, error) && !archive.archiveTo(archiveDir, error) && !error.isEmpty(),
                "The archive could not be saved or allowed overwriting.");
        const auto moved = folder.filePath(QStringLiteral("Moved"));
        require(QDir().rename(archiveDir, moved) && TimelineProject::loadFile(moved + QStringLiteral("/Bundle.veproj"), reopened, error),
                "Could not reopen the archive after moving it.");
        const auto& clips = reopened.tracks().first().clips;
        require(clips.at(0).sourcePath == clips.at(1).sourcePath && clips.at(0).sourcePath != clips.at(2).sourcePath
                && clips.at(0).sourcePath.startsWith(moved) && clips.at(2).sourcePath.startsWith(moved)
                && archive.tracks().first().clips.at(0).sourcePath == first, "Archive paths, duplicate names, or the original project changed incorrectly.");
        for (const auto& clip : {clips.at(0), clips.at(2)}) {
            QFile media(clip.sourcePath);
            require(media.open(QIODevice::ReadOnly) && media.readAll() == (clip.startFrame == 0 ? first : second).toUtf8(),
                    "Archived media bytes did not match their source.");
        }
        std::cout << "Timeline model checks passed, including portable project archives.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

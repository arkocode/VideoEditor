#include "TimelineProject.h"
#include "TimelineWorkspace.h"
#include "VideoEditorWindow.h"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QHash>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTimer>
#include <QToolButton>
#include <QUuid>
#include <QtTest/QTest>

#include <iostream>
#include <limits>
#include <stdexcept>
#if defined(_MSC_VER) && defined(_DEBUG)
#include <crtdbg.h>
#endif

namespace {

void check(bool condition, const QString& error)
{
    if (!condition)
        throw std::runtime_error(error.toStdString());
}

QAction* action(VideoEditorWindow& window, const QString& name)
{
    for (auto* item : window.findChildren<QAction*>()) {
        if (QString(item->text()).remove('&').remove(QChar(0x2026)) == name)
            return item;
    }
    throw std::runtime_error((QStringLiteral("File menu action missing: ") + name).toStdString());
}

QPushButton* button(TimelineWorkspace& workspace, const QString& name)
{
    for (auto* item : workspace.findChildren<QPushButton*>()) {
        if (item->accessibleName() == name)
            return item;
    }
    throw std::runtime_error((QStringLiteral("Button missing: ") + name).toStdString());
}

QWidget* surface(TimelineWorkspace& workspace, const QString& name)
{
    for (auto* item : workspace.findChildren<QWidget*>()) {
        if (item->accessibleName() == name)
            return item;
    }
    throw std::runtime_error((QStringLiteral("Surface missing: ") + name).toStdString());
}

bool statusContains(TimelineWorkspace& workspace, const QString& text)
{
    for (auto* label : workspace.findChildren<QLabel*>()) {
        if (label->text().contains(text))
            return true;
    }
    return false;
}

void chooseFile(const QString& path)
{
    // Widget dialogs let the test choose real files without driving the Windows desktop.
    auto* timer = new QTimer(qApp);
    QObject::connect(timer, &QTimer::timeout, timer, [timer, path] {
        auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
        if (!dialog)
            return;
        timer->stop();
        timer->deleteLater();
        const QFileInfo target(path);
        // Keep ExistingFiles selection and the filename field in the same directory.
        // Several fixtures have matching basenames in the editor's working directory.
        dialog->setDirectory(target.absolutePath());
        if (auto* edit = dialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit")))
            edit->setText(target.fileName());
        QTimer::singleShot(1500, dialog, &QDialog::reject);
        QMetaObject::invokeMethod(dialog, "accept", Qt::DirectConnection);
    });
    timer->start(30);
    QTimer::singleShot(4000, timer, &QObject::deleteLater);
}

void refreshFocus(VideoEditorWindow& window, QWidget& widget)
{
    window.activateWindow();
    widget.setFocus();
    QApplication::processEvents();
}

void answerMessage(QTimer& timer, const QString& title, QMessageBox::StandardButton answer, bool& matched)
{
    // Wait for the message itself. Opening a project can take longer than the file picker.
    QObject::connect(&timer, &QTimer::timeout, &timer, [&timer, title, answer, &matched] {
        auto* message = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (!message)
            return;
        timer.stop();
        if (auto* reply = message->button(answer); message->windowTitle() == title && reply) {
            matched = true;
            reply->click();
        } else {
            message->reject();
        }
    });
    timer.start(30);
}

void newProject(VideoEditorWindow& window)
{
    QTimer::singleShot(30, [] {
        if (auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            dialog && dialog->objectName() == QStringLiteral("timelineSettings")) {
            dialog->accept();
        }
    });
    action(window, QStringLiteral("New Project"))->trigger();
}

TimelineProject load(const QString& path)
{
    TimelineProject project;
    QString error;
    check(TimelineProject::loadFile(path, project, error), QStringLiteral("Could not load %1: %2").arg(path, error));
    return project;
}

void save(const TimelineProject& project, const QString& path)
{
    QString error;
    check(project.saveFile(path, error), QStringLiteral("Could not seed %1: %2").arg(path, error));
}

void open(VideoEditorWindow& window, QWidget& focus, const QString& path)
{
    refreshFocus(window, focus);
    chooseFile(path);
    QTest::keyClick(&focus, Qt::Key_O, Qt::ControlModifier);
    check(!window.isWindowModified() && window.windowTitle().contains(QFileInfo(path).completeBaseName()),
          QStringLiteral("Ctrl+O did not open %1").arg(path));
}

void seek(QWidget& track, const TimelineProject& project, int frame)
{
    const int duration = project.frameCount();
    const int twoSeconds = project.format().frameAtSeconds(2, std::numeric_limits<int>::max());
    const int visible = duration + qMax(twoSeconds, duration / 4);
    const int x = qRound(52 + (track.width() - 53) * static_cast<double>(frame) / visible);
    QTest::mouseClick(&track, Qt::LeftButton, Qt::NoModifier, QPoint(x, 12));
}

int playheadPixel(QWidget& track)
{
    const auto frame = track.grab().toImage();
    for (int x = 52; x < frame.width(); ++x) {
        if (frame.pixelColor(x, 22) == QColor(255, 204, 103))
            return x;
    }
    return -1;
}

bool hasPicture(QWidget& preview)
{
    const auto image = preview.grab().toImage();
    for (int y = 0; y < image.height(); y += 6) {
        for (int x = 0; x < image.width(); x += 6) {
            const auto pixel = image.pixelColor(x, y);
            if (qMax(pixel.red(), qMax(pixel.green(), pixel.blue())) > 32)
                return true;
        }
    }
    return false;
}

void startPlayback(VideoEditorWindow& window, TimelineWorkspace& workspace, QWidget& track)
{
    refreshFocus(window, track);
    const int initial = playheadPixel(track);
    QElapsedTimer latency;
    latency.start();
    QTest::keyClick(&track, Qt::Key_Space);
    button(workspace, QStringLiteral("Pause"));
    check(QTest::qWaitFor([&] { const int next = playheadPixel(track); return next >= 0 && next != initial; }, 7000),
          QStringLiteral("The playhead did not advance: %1").arg(window.windowTitle()));
    std::cout << "  playback advanced in " << latency.elapsed() << " ms\n";
}

void play(VideoEditorWindow& window, TimelineWorkspace& workspace, QWidget& track, bool meterExpected)
{
    startPlayback(window, workspace, track);
    if (meterExpected) {
        const auto meters = workspace.findChildren<QProgressBar*>();
        check(meters.size() == 2 && QTest::qWaitFor([&] { return meters.at(0)->value() > 0 && meters.at(1)->value() > 0; }, 4000),
              QStringLiteral("The two audio meters did not respond."));
    }
    workspace.pause();
}

void beginExport(TimelineWorkspace& workspace, const QString& path, int format, int rate = 0, bool checkEven = false)
{
    bool settingsSeen = false;
    bool validated = !checkEven;
    QTimer::singleShot(30, [&] {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!dialog || dialog->objectName() != QStringLiteral("exportSettings"))
            return;
        settingsSeen = true;
        const auto combos = dialog->findChildren<QComboBox*>();
        combos.at(0)->setCurrentIndex(format);
        combos.at(1)->setCurrentIndex(rate);
        if (checkEven) {
            auto* width = dialog->findChildren<QSpinBox*>().first();
            const auto original = width->value();
            width->setValue(original + 1);
            auto* accept = dialog->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok);
            accept->click();
            validated = dialog->isVisible();
            width->setValue(original);
        }
        chooseFile(path);
        dialog->accept();
    });
    button(workspace, QStringLiteral("Export"))->click();
    check(settingsSeen && validated, QStringLiteral("Export settings failed validation."));
}

void requireExport(TimelineWorkspace& workspace, const QString& path)
{
    const bool ready = QTest::qWaitFor([&] {
        return QFileInfo(path).size() > 0 || statusContains(workspace, QStringLiteral("could not"));
    }, 90000);
    if (!ready || QFileInfo(path).size() <= 0) {
        for (auto* label : workspace.findChildren<QLabel*>())
            std::cerr << label->text().toStdString() << '\n';
        check(false, QStringLiteral("Export failed: %1").arg(path));
    }
    check(QTest::qWaitFor([&] {
        for (auto* item : workspace.findChildren<QPushButton*>()) {
            if (item->accessibleName() == QStringLiteral("Export"))
                return statusContains(workspace, QStringLiteral("Exported"));
        }
        return false;
    }, 2000),
          QStringLiteral("Export completion was not reported."));
    std::cout << "  exported " << QFileInfo(path).fileName().toStdString() << '\n';
}

TimelineProject importAsset(VideoEditorWindow& window, TimelineWorkspace& workspace, QWidget& track,
                            QWidget& preview, const QFileInfo& media, const QString& projectPath)
{
    newProject(window);
    refreshFocus(window, track);
    QElapsedTimer timer;
    timer.start();
    chooseFile(media.absoluteFilePath());
    QTest::keyClick(&track, Qt::Key_I, Qt::ControlModifier);
    std::cout << "Imported " << media.fileName().toStdString() << " in " << timer.elapsed() << " ms\n";
    check(window.isWindowModified() && button(workspace, QStringLiteral("Play"))->isEnabled(),
          QStringLiteral("Could not import %1").arg(media.fileName()));
    refreshFocus(window, track);
    chooseFile(projectPath);
    QTest::keyClick(&track, Qt::Key_S, Qt::ControlModifier);
    auto project = load(projectPath);
    const auto& clips = project.tracks().first().clips;
    check(clips.size() == 1 && clips.first().sourcePath == media.absoluteFilePath(),
          QStringLiteral("Wrong source or number of clips for %1 (%2 clips).").arg(media.fileName()).arg(clips.size()));
    const auto& clip = clips.first();
    if (clip.isOverlay()) {
        check(hasPicture(preview), QStringLiteral("Still image preview was blank: %1").arg(media.fileName()));
    } else {
        bool picture = false;
        for (int frame : {0, project.frameCount() / 3, project.frameCount() * 3 / 4}) {
            seek(track, project, frame);
            picture |= hasPicture(preview);
        }
        check(picture == (clip.streams != TimelineProject::Streams::AudioOnly),
              QStringLiteral("The preview did not match the source's streams: %1").arg(media.fileName()));
        if (clip.streams != TimelineProject::Streams::AudioOnly) {
            const int landmark = project.frameCount() / 3;
            seek(track, project, landmark);
            const auto first = preview.grab().toImage();
            seek(track, project, project.frameCount() / 2);
            seek(track, project, landmark);
            check(first == preview.grab().toImage(), QStringLiteral("Repeated seeks gave different frames for %1.").arg(media.fileName()));
        }
        seek(track, project, 0);
        play(window, workspace, track, clip.hasAudio() && clip.streams == TimelineProject::Streams::AudioOnly);
    }
    return project;
}

int durationAt(const TimelineProject& source, const TimelineProject::Format& output)
{
    return output.frameAtSeconds(source.format().secondsAtFrame(source.frameCount()), std::numeric_limits<int>::max());
}

void checkTrackMix(VideoEditorWindow& window, TimelineWorkspace& workspace, QWidget& track,
                   const TimelineProject& music, const TimelineProject& still, const QDir& output)
{
    TimelineProject timeline;
    timeline.setFormat(music.format());
    const auto& clip = music.tracks().first().clips.first();
    const auto& picture = still.tracks().first().clips.first();
    const int first = timeline.format().frameAtSeconds(6.0, clip.sourceLength);
    const int last = timeline.format().frameAtSeconds(10.0, clip.sourceLength);
    check(timeline.append(0, clip.sourcePath, clip.sourceLength, clip.streams) && timeline.trim(0, 0, first, last),
          QStringLiteral("Could not make a short audio fixture."));
    timeline.addTrack();
    check(timeline.append(1, picture.sourcePath, last - first, picture.streams),
          QStringLiteral("Could not add a silent visual track."));
    const auto path = output.filePath(QStringLiteral("track-audio.veproj"));
    save(timeline, path);
    open(window, track, path);

    check(QTest::qWaitFor([&] {
        // The lower row contains the audio-only clip. Look for its waveform below the label.
        const auto image = track.grab().toImage();
        for (int x = 120; x < image.width() / 2; ++x) {
            const auto ink = image.pixelColor(x, 104);
            if (ink.red() >= 85 && ink.red() <= 112 && ink.green() >= 135 && ink.green() <= 162
                && ink.blue() >= 120 && ink.blue() <= 150)
                return true;
        }
        return false;
    }, 5000), QStringLiteral("The MP3 waveform did not draw."));
    play(window, workspace, track, true);

    const auto meters = workspace.findChildren<QProgressBar*>();
    const auto checkSilent = [&] {
        seek(track, timeline, 0);
        startPlayback(window, workspace, track);
        QTest::qWait(250);
        check(meters.at(0)->value() == 0 && meters.at(1)->value() == 0,
              QStringLiteral("Track mute or solo allowed audio through."));
        workspace.pause();
    };
    const QPoint muteLower(12, 104);
    const QPoint soloUpper(34, 58);
    QTest::mouseClick(&track, Qt::LeftButton, Qt::NoModifier, muteLower);
    checkSilent();
    QTest::mouseClick(&track, Qt::LeftButton, Qt::NoModifier, muteLower);
    QTest::mouseClick(&track, Qt::LeftButton, Qt::NoModifier, soloUpper);
    checkSilent();
    QTest::mouseClick(&track, Qt::LeftButton, Qt::NoModifier, soloUpper);
    seek(track, timeline, 0);
    play(window, workspace, track, true);
    action(window, QStringLiteral("Save Project"))->trigger();
    check(!window.isWindowModified(), QStringLiteral("Could not save the track audio edits."));
    std::cout << "  waveform, mute and solo passed\n";
}

void mixedExport(VideoEditorWindow& window, TimelineWorkspace& workspace, QWidget& track,
                 const QHash<QString, TimelineProject>& assets, const QString& unicodeImage, const QDir& output)
{
    TimelineProject timeline;
    TimelineProject::Format profile{360, 640, 30, 1, 1, 1, 709, false, TimelineProject::Scaling::Fill};
    timeline.setFormat(profile);
    const QStringList sources{QStringLiteral("Dicaprio.mp4"), QStringLiteral("4k.mp4"), QStringLiteral("1080p.mp4"),
        QStringLiteral("MAtrix.mp4"), QStringLiteral("video_2025-10-10_10-43-33.mp4")};
    for (int index = 0; index < sources.size(); ++index) {
        check(assets.contains(sources.at(index)), QStringLiteral("Missing required asset: %1").arg(sources.at(index)));
        const auto& source = assets.constFind(sources.at(index)).value();
        const auto& clip = source.tracks().first().clips.first();
        check(timeline.append(0, clip.sourcePath, durationAt(source, profile), clip.streams)
                  && timeline.trim(0, index, 15, 33), QStringLiteral("Could not add mixed video."));
    }
    timeline.addTrack();
    const auto& music = assets.constFind(QStringLiteral("5.mp3")).value();
    check(timeline.append(1, music.tracks().first().clips.first().sourcePath, durationAt(music, profile), TimelineProject::Streams::AudioOnly)
              && timeline.trim(1, 0, 60, 150) && timeline.setFades(1, 0, 12, 14) && timeline.setVolume(1, 0, 45),
          QStringLiteral("Could not add mixed audio and fades."));
    timeline.addTrack();
    const auto& still = assets.constFind(QStringLiteral("EDIN.jpg")).value();
    check(timeline.append(2, still.tracks().first().clips.first().sourcePath, 20, TimelineProject::Streams::StillImage)
              && timeline.append(2, assets.constFind(unicodeImage).value().tracks().first().clips.first().sourcePath, 22,
                                 TimelineProject::Streams::StillImage)
              && timeline.setImageTransform(2, 1, {QRectF(0.10, 0.1, 0.45, 0.35), false, 23.0}, 22),
          QStringLiteral("Could not add the two real image overlays."));
    timeline.addTrack();
    check(timeline.addTitle(3, 10, 60, QStringLiteral("Mixed footage check")), QStringLiteral("Could not add the title."));
    const auto projectPath = output.filePath(QStringLiteral("mixed.veproj"));
    save(timeline, projectPath);
    open(window, track, projectPath);
    play(window, workspace, track, true);
    const QStringList extensions{QStringLiteral("mp4"), QStringLiteral("mov"), QStringLiteral("mkv"), QStringLiteral("webm")};
    const QList<int> rates{0, 4, 6, 8}; // 30, 29.97, 50, and 60 fps.
    for (int i = 0; i < extensions.size(); ++i) {
        const auto path = output.filePath(QStringLiteral("mixed.") + extensions.at(i));
        beginExport(workspace, path, i, rates.at(i), i == 0);
        requireExport(workspace, path);
    }
    const auto existing = output.filePath(QStringLiteral("existing.mp4"));
    QFile marker(existing);
    check(marker.open(QIODevice::WriteOnly) && marker.write("keep") == 4, QStringLiteral("Could not create overwrite fixture."));
    marker.close();
    beginExport(workspace, existing, 0);
    check(statusContains(workspace, QStringLiteral("new filename")) && marker.open(QIODevice::ReadOnly)
              && marker.readAll() == "keep", QStringLiteral("The export overwrite guard failed."));
}

void uhdExport(VideoEditorWindow& window, TimelineWorkspace& workspace, QWidget& track,
               const TimelineProject& original, const QDir& output)
{
    TimelineProject shortEdit = original;
    check(shortEdit.trim(0, 0, 90, 150), QStringLiteral("Could not make the UHD excerpt."));
    const auto path = output.filePath(QStringLiteral("uhd.veproj"));
    save(shortEdit, path);
    open(window, track, path);
    auto* quality = workspace.findChild<QComboBox*>(QStringLiteral("playbackQuality"));
    for (int mode = 0; mode < quality->count(); ++mode) {
        quality->setCurrentIndex(mode);
        seek(track, shortEdit, 0);
        std::cout << "  UHD " << quality->currentText().toStdString() << '\n';
        play(window, workspace, track, false);
    }
    const auto exported = output.filePath(QStringLiteral("uhd.mp4"));
    beginExport(workspace, exported, 0);
    requireExport(workspace, exported);

    const auto longPath = output.filePath(QStringLiteral("cancel-source.veproj"));
    save(original, longPath);
    open(window, track, longPath);
    const auto canceled = output.filePath(QStringLiteral("cancel.mp4"));
    beginExport(workspace, canceled, 0);
    button(workspace, QStringLiteral("Cancel Export"))->click();
    check(QTest::qWaitFor([&] { return statusContains(workspace, QStringLiteral("Export canceled")); }, 16000)
              && !QFileInfo::exists(canceled), QStringLiteral("Cancel left a partial export or failed to return."));
}

void checkRejectedInputAndClose(VideoEditorWindow& window, TimelineWorkspace& workspace, QWidget& track, const QDir& output)
{
    const auto badMedia = output.filePath(QStringLiteral("invalid.mp4"));
    const auto badProject = output.filePath(QStringLiteral("invalid.veproj"));
    for (const auto& path : {badMedia, badProject}) {
        QFile file(path);
        check(file.open(QIODevice::WriteOnly) && file.write("invalid test fixture") == 20,
              QStringLiteral("Could not create an invalid-input fixture."));
    }
    const auto title = window.windowTitle();
    chooseFile(badMedia);
    action(window, QStringLiteral("Import Media"))->trigger();
    check(statusContains(workspace, QStringLiteral("Could not import")) && !window.isWindowModified()
              && button(workspace, QStringLiteral("Play"))->isEnabled(), QStringLiteral("Invalid media changed the current edit."));

    {
        QTimer responder;
        bool warning = false;
        answerMessage(responder, QStringLiteral("Could Not Open Project"), QMessageBox::Ok, warning);
        chooseFile(badProject);
        action(window, QStringLiteral("Open Project"))->trigger();
        check(warning && window.windowTitle() == title && !window.isWindowModified(),
              QStringLiteral("The editor did not reject invalid project data and preserve the open project."));
    }

    for (auto* tool : workspace.findChildren<QToolButton*>()) {
        if (tool->text() == QStringLiteral("Add Track")) {
            tool->click();
            break;
        }
    }
    check(window.isWindowModified(), QStringLiteral("The test did not create an unsaved edit."));
    refreshFocus(window, track);
    {
        QTimer responder;
        bool canceled = false;
        answerMessage(responder, QStringLiteral("Unsaved Edits"), QMessageBox::Cancel, canceled);
        check(!window.close() && canceled && window.isVisible() && window.isWindowModified(),
              QStringLiteral("Cancel did not keep the dirty window open."));
    }
    {
        QTimer responder;
        bool discarded = false;
        answerMessage(responder, QStringLiteral("Unsaved Edits"), QMessageBox::Discard, discarded);
        check(window.close() && discarded, QStringLiteral("Discard did not close the dirty window."));
    }
}

} // namespace

int main(int argc, char** argv)
{
#if defined(_MSC_VER) && defined(_DEBUG)
    _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
#endif
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    std::cout << std::unitbuf;
    const auto args = app.arguments();
    if (args.size() != 3) {
        std::cerr << "Usage: VideoEditorAssetCheck test-assets output-directory\n";
        return 2;
    }
    QStandardPaths::setTestModeEnabled(true);
    app.setApplicationName(QStringLiteral("VideoEditorAssetCheck-") + QUuid::createUuid().toString(QUuid::WithoutBraces));

    try {
        const QDir inputs(args.at(1));
        const QDir output(args.at(2));
        check(inputs.exists() && QDir().mkpath(output.absolutePath()), QStringLiteral("Test directories are unavailable."));
        check(output.entryList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot).isEmpty(),
              QStringLiteral("Choose a new or empty output directory for the test fixtures and exports."));
        const auto initial = output.filePath(QStringLiteral("Startup Project.veproj"));
        const auto archiveDir = output.filePath(QStringLiteral("Travel Edit"));
        TimelineProject startup;
        check(startup.append(0, inputs.filePath(QStringLiteral("1080p.mp4")), 10), QStringLiteral("Could not seed the startup edit."));
        save(startup, initial);
        VideoEditorWindow window(nullptr, initial);
        window.resize(960, 620);
        window.show();
        QApplication::processEvents();
        auto* central = dynamic_cast<TimelineWorkspace*>(window.centralWidget());
        check(central && central->isEnabled(), QStringLiteral("The main window did not initialize its MLT workspace."));
        auto& workspace = *central;
        auto& track = *surface(workspace, QStringLiteral("Video timeline"));
        auto& preview = *surface(workspace, QStringLiteral("Timeline preview"));
        check(window.windowTitle().startsWith(QStringLiteral("Startup Project")), QStringLiteral("An explicit startup project did not open."));
        chooseFile(archiveDir);
        action(window, QStringLiteral("Archive Project with Media"))->trigger();
        check(QFileInfo::exists(archiveDir + QStringLiteral("/Travel Edit.veproj")) && window.windowTitle().startsWith(QStringLiteral("Startup Project")),
              QStringLiteral("The archive action did not create an independent project."));
        const auto moved = output.filePath(QStringLiteral("Moved Edit"));
        check(QDir().rename(archiveDir, moved), QStringLiteral("Could not move the saved project archive."));
        open(window, track, moved + QStringLiteral("/Travel Edit.veproj"));
        check(window.windowTitle().startsWith(QStringLiteral("Travel Edit")) && button(workspace, QStringLiteral("Play"))->isEnabled(),
              QStringLiteral("The moved project did not reopen with its archived media."));
        std::cout << "Startup project and moved media archive passed.\n";
        QHash<QString, TimelineProject> assets;
        QString image;
        int index = 0;
        for (const auto& media : inputs.entryInfoList({QStringLiteral("*.mp4"), QStringLiteral("*.mp3"),
                 QStringLiteral("*.jpg"), QStringLiteral("*.png")}, QDir::Files, QDir::Name)) {
            const auto seed = output.filePath(QStringLiteral("asset-%1.veproj").arg(++index));
            assets.insert(media.fileName(), importAsset(window, workspace, track, preview, media, seed));
            if (media.suffix() == QStringLiteral("png") && image.isEmpty())
                image = media.fileName();
        }
        const auto validUhd = assets.constFind(QStringLiteral("4k.mp4"));
        check(assets.size() >= 12 && !image.isEmpty() && validUhd != assets.cend()
                  && validUhd->format().width == 3840 && validUhd->format().rateDenominator == 1001,
              QStringLiteral("The asset inventory or UHD Match Clip profile was incomplete."));
        check(assets.contains(QStringLiteral("5.mp3")) && assets.contains(QStringLiteral("EDIN.jpg")),
              QStringLiteral("The track mix requires 5.mp3 and EDIN.jpg."));
        checkTrackMix(window, workspace, track, assets.value(QStringLiteral("5.mp3")), assets.value(QStringLiteral("EDIN.jpg")), output);
        mixedExport(window, workspace, track, assets, image, output);
        uhdExport(window, workspace, track, validUhd.value(), output);
        checkRejectedInputAndClose(window, workspace, track, output);
        std::cout << "Real-asset import, preview, shortcuts, save/open, track mix, mixed and UHD exports, invalid input, overwrite protection, and cancellation passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

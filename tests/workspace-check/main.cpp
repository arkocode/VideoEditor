#include "TimelineWorkspace.h"
#include "TimelineProject.h"
#include "TimelineCaptions.h"
#include "TimelineExport.h"
#include "TimelineMediaTools.h"

#include <QApplication>
#include <QComboBox>
#include <QCheckBox>
#include <QColorDialog>
#include <QContextMenuEvent>
#include <QDeadlineTimer>
#include <QDataStream>
#include <QDir>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QFile>
#include <QFileInfo>
#include <QFontComboBox>
#include <QFontDatabase>
#include <QLabel>
#include <QInputDialog>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QProgressBar>
#include <QScrollArea>
#include <QScrollBar>
#include <QSlider>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTabWidget>
#include <QThread>
#include <QTimer>
#include <QToolButton>
#include <QWheelEvent>
#include <QtCore/qendian.h>
#include <QtTest/QTest>

#include <iostream>
#include <algorithm>
#include <bit>
#include <cmath>
#include <stdexcept>
#ifdef _MSC_VER
#include <crtdbg.h>
#endif

namespace {

void require(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

QPushButton* findButton(TimelineWorkspace& workspace, const QString& text)
{
    for (auto* button : workspace.findChildren<QPushButton*>()) {
        if (button->accessibleName() == text || button->text() == text)
            return button;
    }
    throw std::runtime_error("A workspace button was not found.");
}

QToolButton* findTool(TimelineWorkspace& workspace, const QString& text)
{
    for (auto* control : workspace.findChildren<QToolButton*>()) {
        if (control->text() == text)
            return control;
    }
    throw std::runtime_error("A workspace tool was not found.");
}

bool writeTone(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return false;
    QDataStream out(&file);
    out.setByteOrder(QDataStream::LittleEndian);
    constexpr quint32 rate = 48000;
    constexpr quint32 bytes = rate * 2 * sizeof(qint16);
    out.writeRawData("RIFF", 4);
    out << quint32(bytes + 36);
    out.writeRawData("WAVEfmt ", 8);
    out << quint32(16) << quint16(1) << quint16(1) << rate << quint32(rate * 2) << quint16(2) << quint16(16);
    out.writeRawData("data", 4);
    out << bytes;
    for (quint32 sample = 0; sample < rate * 2; ++sample)
        out << qint16(std::sin(sample * (6.28318530718 * 880 / rate)) * 4100);
    return out.status() == QDataStream::Ok;
}

QByteArray wavSamples(const QString& path, int expectedSamples)
{
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), "Could not read the exported WAV.");
    require(file.read(4) == "RIFF" && file.seek(8) && file.read(4) == "WAVE", "Invalid WAV header.");
    QDataStream chunks(&file);
    chunks.setByteOrder(QDataStream::LittleEndian);
    while (!file.atEnd()) {
        const auto id = file.read(4);
        quint32 size = 0;
        chunks >> size;
        if (id == "data") {
            require(size == expectedSamples * 2 * sizeof(float), "WAV sample count did not match the timeline range.");
            const auto buffer = file.read(size);
            require(buffer.size() == size, "The WAV data is truncated.");
            return buffer;
        }
        require(file.seek(file.pos() + size + size % 2), "Invalid WAV chunk size.");
    }
    throw std::runtime_error("The WAV data chunk is missing.");
}

float wavPeak(const QByteArray& buffer, int start, int end, int channel)
{
    float peak = 0;
    for (int i = start; i < end; ++i) {
        const auto bits = qFromLittleEndian<quint32>(buffer.constData() + (i * 2 + channel) * sizeof(float));
        const auto sample = std::bit_cast<float>(bits);
        require(std::isfinite(sample), "The WAV contained a non-finite sample.");
        peak = std::max(peak, std::abs(sample));
    }
    return peak;
}

void chooseFileAfterDialogOpens(const QString& file)
{
    auto* timer = new QTimer(qApp);
    QObject::connect(timer, &QTimer::timeout, timer, [timer, file] {
        for (auto* window : QApplication::topLevelWidgets()) {
            auto* dialog = qobject_cast<QFileDialog*>(window);
            if (!dialog || !dialog->isVisible())
                continue;
            timer->stop();
            timer->deleteLater();
            auto* edit = dialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"));
            if (edit)
                edit->setText(QDir::toNativeSeparators(file));
            std::cerr << "Confirming " << dialog->selectedFiles().join(QStringLiteral(", ")).toStdString() << '\n';
            QTimer::singleShot(1'500, dialog, &QDialog::reject);
            QMetaObject::invokeMethod(dialog, "accept", Qt::DirectConnection);
            return;
        }
    });
    timer->start(50);
}

QPoint lanePoint(QWidget& track, qreal fraction, int y)
{
    return QPoint(qRound(52 + (track.width() - 53) * fraction), y);
}

void seekTo(QWidget& track, qreal fraction, int y = 44)
{
    QTest::mouseClick(&track, Qt::LeftButton, Qt::NoModifier, lanePoint(track, fraction, y));
}

void dragClip(QWidget& track, const QPoint& from, const QPoint& to, Qt::KeyboardModifiers modifiers = Qt::NoModifier)
{
    QTest::mousePress(&track, Qt::LeftButton, modifiers, from);
    QMouseEvent move(QEvent::MouseMove, to, track.mapToGlobal(to),
                     Qt::NoButton, Qt::LeftButton, modifiers);
    QApplication::sendEvent(&track, &move);
    QTest::mouseRelease(&track, Qt::LeftButton, modifiers, to);
}

void clipAction(QWidget& track, const QPoint& point, const QString& title)
{
    QTimer::singleShot(50, [title] {
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        if (!menu)
            return;
        for (auto* action : menu->actions()) {
            if (action->text() == title) {
                menu->close();
                action->trigger();
                return;
            }
        }
        menu->close();
    });
    QContextMenuEvent event(QContextMenuEvent::Mouse, point, track.mapToGlobal(point));
    QApplication::sendEvent(&track, &event);
}

QString recoveryDirectory()
{
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)).filePath(QStringLiteral("Recovery"));
}

void replyToSavePrompt(QMessageBox::StandardButton answer, int delay = 50)
{
    QTimer::singleShot(delay, [answer] {
        if (auto* message = qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
            message->button(answer)->click();
    });
}

void createProject(TimelineWorkspace& workspace, const QString& mode = {})
{
    QTimer::singleShot(50, [mode] {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!dialog || dialog->objectName() != QStringLiteral("timelineSettings"))
            return;
        if (!mode.isEmpty()) {
            dialog->findChild<QCheckBox*>()->setChecked(false);
            const auto combos = dialog->findChildren<QComboBox*>();
            combos.at(0)->setCurrentIndex(5);
            combos.at(2)->setCurrentIndex(mode == QStringLiteral("fill") ? 1 : 0);
            const auto dimensions = dialog->findChildren<QSpinBox*>();
            dimensions.at(0)->setValue(360);
            dimensions.at(1)->setValue(360);
        }
        dialog->accept();
    });
    workspace.newProject();
}

void checkProjects(TimelineWorkspace& workspace, const QString& fixture, const QStringList& arguments)
{
    QTemporaryDir files;
    require(files.isValid(), "Could not make a project test folder.");
    const auto oldMedia = files.filePath(QStringLiteral("source.mp4"));
    const auto movedMedia = files.filePath(QStringLiteral("moved.mp4"));
    const auto path = files.filePath(QStringLiteral("edit.veproj"));
    const auto savedCopy = files.filePath(QStringLiteral("copy.veproj"));
    require(QFile::copy(fixture, oldMedia), "Could not copy the edit fixture.");
    chooseFileAfterDialogOpens(oldMedia);
    workspace.importMedia();
    require(workspace.isWindowModified(), "Import did not mark the project dirty.");
    chooseFileAfterDialogOpens(path);
    workspace.saveProject();
    require(QFileInfo(path).isFile() && !workspace.isWindowModified(), "Save did not create and mark the project clean.");
    createProject(workspace);
    require(!findButton(workspace, QStringLiteral("Play"))->isEnabled(), "New did not clear the timeline.");
    chooseFileAfterDialogOpens(path);
    workspace.openProject();
    require(findButton(workspace, QStringLiteral("Play"))->isEnabled() && !workspace.isWindowModified(),
            "Open did not restore playback and a clean state.");
    createProject(workspace);
    require(QFile::rename(oldMedia, movedMedia), "Could not move fixture media away from its saved location.");
    chooseFileAfterDialogOpens(path);
    workspace.openProject();
    require(!findButton(workspace, QStringLiteral("Play"))->isEnabled(), "A missing source appeared playable.");
    chooseFileAfterDialogOpens(movedMedia);
    workspace.relinkMissingMedia();
    require(findButton(workspace, QStringLiteral("Play"))->isEnabled() && workspace.isWindowModified(),
            "Relinking did not restore the sequence and mark the project dirty.");
    replyToSavePrompt(QMessageBox::Cancel, 120);
    createProject(workspace);
    require(findButton(workspace, QStringLiteral("Play"))->isEnabled(), "Cancel discarded the active project.");
    chooseFileAfterDialogOpens(savedCopy);
    workspace.saveProjectAs();
    require(QFileInfo(savedCopy).isFile() && !workspace.isWindowModified(), "Save As did not persist the relink.");
    createProject(workspace);

    // Let a second process write a snapshot, then kill the test child to leave its real stale lock.
    QProcess writer;
    writer.setProgram(QCoreApplication::applicationFilePath());
    writer.setArguments({fixture, arguments.at(2), arguments.at(3), QStringLiteral("autosave-child")});
    writer.start();
    require(writer.waitForStarted(4000), "The recovery test child did not start.");
    require(QTest::qWaitFor([] {
        return !QDir(recoveryDirectory()).entryList({QStringLiteral("*.veproj")}, QDir::Files).isEmpty();
    }, 12000), "The dirty child did not write an autosave.");
    workspace.recoverProject();
    require(!workspace.isWindowModified(), "A live editor's autosave could be claimed by another session.");
    writer.kill();
    require(writer.waitForFinished(5000), "Could not stop the recovery test child.");
    workspace.recoverProject();
    require(workspace.isWindowModified() && findButton(workspace, QStringLiteral("Play"))->isEnabled(),
            "The interrupted project's autosave could not be recovered.");
    const auto recovered = files.filePath(QStringLiteral("recovered.veproj"));
    chooseFileAfterDialogOpens(recovered);
    workspace.saveProject();
    require(QFileInfo(recovered).isFile() && !workspace.isWindowModified()
                && QDir(recoveryDirectory()).entryList({QStringLiteral("*.veproj")}, QDir::Files).isEmpty(),
            "Saving a recovery did not save its own file or remove the autosave.");
    require(workspace.canCloseProject(), "The clean project could not close.");
    std::cout << "Project save/open, relinking, close protection, and crash recovery passed.\n";
}

void checkFeatures(TimelineWorkspace& workspace, QWidget& track, const QString& first, const QString& second,
                   const QString& output)
{
    QWidget* preview = nullptr;
    for (auto* child : workspace.findChildren<QWidget*>()) {
        if (child->accessibleName() == QStringLiteral("Timeline preview"))
            preview = child;
    }
    require(preview && preview->accessibleName() == QStringLiteral("Timeline preview"), "The preview surface was not found.");
    const auto seekFrame = [&](int frame, int total) { seekTo(track, frame / double(total + qMax(50, total / 4)), 12); };
    const auto pixel = [&] { return preview->grab().toImage().pixelColor(preview->width() / 2, preview->height() / 2); };

    QTemporaryDir directory;
    require(directory.isValid(), "Could not make a feature test folder.");
    const auto filename = directory.filePath(QStringLiteral("features.veproj"));
    TimelineProject project;
    project.setFormat({320, 180, 25, 1, 1, 1, 709, false});
    QString error;
    require(project.append(0, first, 50) && project.append(0, second, 50) && project.saveFile(filename, error),
            "Could not create the feature project.");
    chooseFileAfterDialogOpens(filename);
    workspace.openProject();
    require(!workspace.isWindowModified(), "The feature fixture did not open.");

    QTimer::singleShot(130, [] {
        if (auto* dialog = qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) {
            dialog->setDoubleValue(2.0);
            dialog->accept();
        }
    });
    clipAction(track, lanePoint(track, 60.0 / 150, 44), QStringLiteral("Speed…"));
    workspace.saveProject();
    require(TimelineProject::loadFile(filename, project, error) && project.frameCount() == 75
                && project.tracks().at(0).clips.at(1).speed == 2, "Changing clip speed did not save its new duration.");

    QTimer::singleShot(130, [] {
        if (auto* dialog = qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) {
            dialog->setDoubleValue(0.4);
            dialog->accept();
        }
    });
    clipAction(track, lanePoint(track, 20.0 / 125, 44), QStringLiteral("Crossfade to Next Clip…"));
    seekFrame(35, 65);
    const auto red = pixel();
    seekFrame(45, 65);
    const auto blend = pixel();
    seekFrame(55, 65);
    const auto blue = pixel();
    require(red.red() > 150 && red.blue() < 60 && blue.blue() > 150 && blue.red() < 60
                && blend.red() > 65 && blend.blue() > 65, "The preview did not dissolve between red and blue.");

    QTimer::singleShot(130, [] {
        if (auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget())) {
            const auto fields = dialog->findChildren<QDoubleSpinBox*>();
            fields.at(0)->setValue(10);
            fields.at(6)->setValue(50);
            dialog->accept();
        }
    });
    clipAction(track, lanePoint(track, 55.0 / 115, 44), QStringLiteral("Crop & Position…"));
    seekFrame(55, 65);
    const auto transformed = preview->grab().toImage();
    const int canvasWidth = qMin(preview->width(), preview->height() * 16 / 9);
    const auto middle = transformed.pixelColor(preview->width() / 2, preview->height() / 2);
    const auto outside = transformed.pixelColor(preview->width() / 2 + canvasWidth * 3 / 8, preview->height() / 2);
    if (middle.blue() <= 150 || outside.blue() >= 70)
        std::cerr << "Crop sample blue values: " << middle.blue() << ", " << outside.blue() << '\n';
    require(middle.blue() > 150 && outside.blue() < 70,
            "The video did not render inside its scaled bounds.");

    clipAction(track, QPoint(19, 38), QStringLiteral("Hide Picture"));
    require(pixel().blue() < 60, "Hiding a track left its picture visible.");
    findButton(workspace, QStringLiteral("Play"))->click();
    require(QTest::qWaitFor([&] {
        return workspace.findChild<QProgressBar*>()->value() > 0;
    }, 1000), "Hiding a track also hid its audio.");
    workspace.pause();
    clipAction(track, QPoint(19, 38), QStringLiteral("Show Picture"));
    seekFrame(55, 65);
    require(pixel().blue() > 150, "Showing a track did not restore its picture.");
    clipAction(track, QPoint(19, 38), QStringLiteral("Lock Track"));
    QTest::mouseClick(&track, Qt::LeftButton, Qt::NoModifier, lanePoint(track, 55.0 / 115, 44));
    QTest::keyClick(&track, Qt::Key_Delete);
    workspace.saveProject();
    require(TimelineProject::loadFile(filename, project, error) && project.tracks().at(0).locked
                && project.tracks().at(0).clips.size() == 2, "A locked track allowed its clip to be deleted.");
    clipAction(track, QPoint(19, 38), QStringLiteral("Unlock Track"));

    seekFrame(40, 65);
    QTimer::singleShot(60, [] {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!dialog || dialog->objectName() != QStringLiteral("titleStyle"))
            return;
        dialog->findChild<QPlainTextEdit*>()->setPlainText(QStringLiteral("Styled title"));
        dialog->findChild<QFontComboBox*>()->setCurrentFont(QFont(QStringLiteral("Arial")));
        dialog->findChild<QSpinBox*>()->setValue(72);
        const auto colorButton = std::find_if(dialog->children().cbegin(), dialog->children().cend(), [](QObject* child) {
            auto* button = qobject_cast<QPushButton*>(child);
            return button && button->accessibleName() == QStringLiteral("Text color");
        });
        if (colorButton != dialog->children().cend()) {
            QTimer::singleShot(60, [] {
                if (auto* colors = qobject_cast<QColorDialog*>(QApplication::activeModalWidget())) {
                    colors->setCurrentColor(QColor(48, 240, 32));
                    colors->accept();
                }
            });
            qobject_cast<QPushButton*>(*colorButton)->click();
        }
        dialog->accept();
    });
    findTool(workspace, QStringLiteral("Title"))->click();
    // Widget popups can leave the offscreen window inactive. Restore shortcut focus explicitly.
    workspace.activateWindow();
    track.setFocus();
    QApplication::processEvents();
    const int duration = 115;
    seekFrame(44, duration);
    QTest::keyClick(&track, Qt::Key_I);
    seekFrame(57, duration);
    QTest::keyClick(&track, Qt::Key_O);
    workspace.saveProject();
    require(TimelineProject::loadFile(filename, project, error) && project.tracks().size() == 2,
            "The styled title was not saved on its own track.");
    const auto& style = project.tracks().at(1).clips.first().titleStyle;
    std::cout << "Read markers " << project.range().in << " to " << project.range().out
              << " with title size " << style.size << " and color " << std::hex << style.textColor << std::dec << '\n';
    require(project.range() == TimelineProject::Range{44, 58}, "The marked range did not survive saving.");
    require(style.textColor == 0xff30f020 && style.size == 72, "The title style did not survive saving.");

    for (auto* action : findTool(workspace, QStringLiteral("Range"))->menu()->actions()) {
        if (action->text() == QStringLiteral("Loop Marked Range"))
            action->setChecked(true);
    }
    auto* play = findButton(workspace, QStringLiteral("Play"));
    play->click();
    const auto atFrame = [&] {
        const auto image = track.grab().toImage();
        const int visible = duration + qMax(50, duration / 4);
        for (int x = 52; x < image.width(); ++x) {
            if (image.pixelColor(x, 22) == QColor(255, 204, 103))
                return qRound((x - 52) * static_cast<double>(visible) / (track.width() - 53));
        }
        return -1;
    };
    require(QTest::qWaitFor([&] { const int f = atFrame(); return f >= 52 && f <= 57; }, 2500)
                && QTest::qWaitFor([&] { const int f = atFrame(); return f >= 44 && f <= 48; }, 2500)
                && play->accessibleName() == QStringLiteral("Pause"), "Playback did not wrap back into the marked range.");
    workspace.pause();

    const auto exportRange = [&](const QString& destination, bool convert) {
        auto* control = findButton(workspace, QStringLiteral("Export"));
        QTimer::singleShot(60, [&] {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!dialog || dialog->objectName() != QStringLiteral("exportSettings"))
                return;
            dialog->findChild<QCheckBox*>(QStringLiteral("exportMarkedRange"))->setChecked(true);
            if (convert) {
                dialog->findChildren<QComboBox*>().at(1)->setCurrentIndex(6); // 50 fps.
                const auto dimensions = dialog->findChildren<QSpinBox*>();
                dimensions.at(0)->setValue(640);
                dimensions.at(1)->setValue(360);
            }
            chooseFileAfterDialogOpens(destination);
            dialog->accept();
        });
        control->click();
        require(QTest::qWaitFor([&] { return control->accessibleName() == QStringLiteral("Export"); }, 12000),
                "The marked range export did not return.");
        if (QFileInfo(destination).size() <= 0) {
            for (auto* label : workspace.findChildren<QLabel*>())
                std::cerr << label->text().toStdString() << '\n';
            require(false, "The marked range export did not finish.");
        }
    };
    exportRange(output, false);
    const auto converted = QFileInfo(output).absolutePath() + '/' + QFileInfo(output).completeBaseName() + QStringLiteral("-converted.mp4");
    exportRange(converted, true);
    std::cout << "Styled titles, track picture and lock, speed, crop, dissolve, marked looping and range export passed.\n";
}

void checkRoadmap(TimelineWorkspace& workspace, QWidget& track, const QString& red, const QString& blue, const QString& output)
{
    const auto systemFont = QDir(qEnvironmentVariable("WINDIR")).filePath(QStringLiteral("Fonts/segoeui.ttf"));
    if (QFileInfo(systemFont).isFile()) {
        const auto font = QFontDatabase::addApplicationFont(systemFont);
        const auto families = QFontDatabase::applicationFontFamilies(font);
        if (!families.isEmpty())
            QApplication::setFont(QFont(families.first(), 9));
    }
    QTemporaryDir directory;
    require(directory.isValid(), "Could not make a roadmap test folder.");
    auto* preview = workspace.findChild<QWidget*>(QString{}, Qt::FindDirectChildrenOnly);
    for (auto* child : workspace.findChildren<QWidget*>()) {
        if (child->accessibleName() == QStringLiteral("Timeline preview"))
            preview = child;
    }
    require(preview && preview->accessibleName() == QStringLiteral("Timeline preview"), "No timeline preview was found.");
    TimelineProject project;
    project.setFormat({320, 180, 25, 1, 1, 1, 709, false});
    require(project.append(0, red, 50), "Could not seed the lower video track.");
    project.addTrack();
    TimelineLook::Effects animation;
    animation.keys = {{0, {0, 0, 1, 0, 0}, TimelineLook::Easing::Linear}, {24, {}, TimelineLook::Easing::Linear}};
    require(project.append(1, blue, 50) && project.setEffects(1, 0, animation), "Could not seed the upper animated video.");
    project.addTrack();
    require(project.addTitle(2, 5, 28, QStringLiteral("Roadmap caption"), true), "Could not seed the caption.");
    auto style = project.tracks().at(2).clips.first().titleStyle;
    style.backgroundColor = 0xff19e72b;
    require(project.setTitle(2, 0, QStringLiteral("Roadmap caption"), style), "Could not style the cue.");
    const auto projectFile = directory.filePath(QStringLiteral("roadmap.veproj"));
    QString error;
    require(project.saveFile(projectFile, error), "Could not save the roadmap seed.");
    chooseFileAfterDialogOpens(projectFile);
    workspace.openProject();
    if (!findButton(workspace, QStringLiteral("Play"))->isEnabled()) {
        for (auto* label : workspace.findChildren<QLabel*>())
            std::cerr << label->text().toStdString() << '\n';
        require(false, "The animated project could not build a playback graph.");
    }
    const auto center = [&] { return preview->grab().toImage().pixelColor(preview->width() / 2, preview->height() / 2); };
    seekTo(track, 2.0 / 100, 12);
    const auto nearFirst = center();
    seekTo(track, 12.0 / 100, 12);
    const auto blend = center();
    seekTo(track, 32.0 / 100, 12);
    const auto last = center();
    if (!(nearFirst.red() > 150 && nearFirst.blue() < 65 && blend.red() > 65 && blend.blue() > 65 && last.blue() > 150)) {
        std::cerr << "Motion samples " << nearFirst.name().toStdString() << ", " << blend.name().toStdString()
                  << ", " << last.name().toStdString() << '\n';
        workspace.grab().save(output + QStringLiteral("-failed.png"));
        require(false, "Animated opacity did not blend over the underlying video.");
    }

    workspace.resize(980, 670);
    QApplication::processEvents();
    seekTo(track, 35.0 / 100, 90); // Top is captions, then blue, then red.
    findButton(workspace, QStringLiteral("Inspector"))->click();
    auto* inspector = workspace.findChild<QWidget*>(QStringLiteral("clipInspector"));
    require(inspector && inspector->isVisible() && inspector->width() >= 264, "Inspector was clipped or would not open.");
    inspector->findChild<QTabWidget*>()->setCurrentIndex(1);
    auto* color = workspace.findChild<QComboBox*>(QStringLiteral("colorPreset"));
    require(color && QMetaObject::invokeMethod(color, "activated", Qt::DirectConnection, Q_ARG(int, 3)),
            "The inspector color preset was unavailable.");
    seekTo(track, 37.0 / 100, 12);
    const auto grey = center();
    require(std::abs(grey.red() - grey.blue()) < 18 && std::abs(grey.green() - grey.blue()) < 18,
            "Applying the color preset to video did not update its preview.");
    QMetaObject::invokeMethod(color, "activated", Qt::DirectConnection, Q_ARG(int, 1));
    seekTo(track, 25.0 / 100, 12);
    QApplication::processEvents();
    require(workspace.grab().save(output + QStringLiteral(".png")), "Could not capture the offscreen editor layout.");

    const auto subtitle = directory.filePath(QStringLiteral("captions.srt"));
    require(TimelineCaptions::writeSrt(subtitle, project, error), "Could not save SRT captions.");
    const auto cues = TimelineCaptions::readSrt(subtitle, project.format(), error);
    require(cues && cues->size() == 1 && cues->first().start == 5 && cues->first().end == 33
                && cues->first().text == QStringLiteral("Roadmap caption"), "SRT timing or text changed in the round trip.");
    constexpr TimelineExport::ExportFormat format{"mp4", "mp4", "libopenh264", "aac", "h264"};
    TimelineExport::ExportSettings settings{project.format(), format, 0, 128000, false};
    require(TimelineExport::renderExport(project, settings, output).isEmpty(), "The caption burn-in export failed.");
    settings.burnCaptions = false;
    require(TimelineExport::renderExport(project, settings, output + QStringLiteral("-clean.mp4")).isEmpty(), "Export without burned captions failed.");
    if (TimelineMediaTools::ffmpegAvailable()) {
        const auto proxy = directory.filePath(QStringLiteral("proxy.mp4"));
        if (!TimelineMediaTools::makeProxy(red, proxy, error)) {
            std::cerr << error.toStdString() << '\n';
            require(false, "Could not create a preview proxy.");
        }
        const auto hdr = qEnvironmentVariable("VIDEO_EDITOR_TEST_HDR");
        if (!hdr.isEmpty()) {
            TimelineProject source;
            source.setFormat({320, 180, 25, 1, 1, 1, 2020, false});
            require(source.append(0, hdr, 12), "Could not set up the short HDR export.");
            settings.output = source.format();
            settings.toneMapHdr = true;
            const auto result = TimelineExport::renderExport(source, settings, output + QStringLiteral("-sdr.mp4"));
            if (!result.isEmpty())
                std::cerr << result.toStdString() << '\n';
            require(result.isEmpty(), "Could not tone-map the HDR source during export.");
        }
    }
    std::cout << "Inspector, animated video opacity, captions, and export controls passed.\n";
}

void checkGroupExport(TimelineWorkspace& workspace, QWidget& track, const QString& red, const QString& blue,
                      const QString& output)
{
    QTemporaryDir directory;
    require(directory.isValid(), "Could not make a group export test folder.");
    TimelineProject project;
    project.setFormat({320, 180, 25, 1, 1, 1, 709, false});
    require(project.append(0, red, 50) && project.setTrackMix(0, 100, -100, false, false), "Could not add the first clip.");
    project.addTrack();
    require(project.append(1, blue, 50) && project.move(1, 0, 1, 15) == 0
            && project.setTrackMix(1, 100, 100, false, false), "Could not add the second clip.");
    project.addTrack();
    require(project.addTitle(2, 5, 28, QStringLiteral("PNG caption"), true), "Could not add the PNG overlay.");
    auto style = project.tracks().at(2).clips.first().titleStyle;
    style.backgroundColor = 0xff19e72b;
    require(project.setTitle(2, 0, QStringLiteral("PNG caption"), style) && project.setRange({20, 32}), "Could not set the fixture range.");
    const auto projectFile = directory.filePath(QStringLiteral("group.veproj"));
    QString error;
    require(project.saveFile(projectFile, error), "Could not seed the group project.");
    chooseFileAfterDialogOpens(projectFile);
    workspace.openProject();
    workspace.activateWindow();
    track.setFocus();
    QApplication::processEvents();

    seekTo(track, 10.0 / 115, 136);
    QTest::mouseClick(&track, Qt::LeftButton, Qt::ControlModifier, lanePoint(track, 30.0 / 115, 90));
    dragClip(track, lanePoint(track, 30.0 / 115, 90), lanePoint(track, 42.0 / 115, 90), Qt::ShiftModifier);
    const auto verifyPositions = [&](int redStart, int blueStart) {
        workspace.saveProject();
        require(TimelineProject::loadFile(projectFile, project, error) && project.tracks().at(0).clips.first().startFrame == redStart
                && project.tracks().at(1).clips.first().startFrame == blueStart && project.tracks().at(2).clips.first().startFrame == 5,
                "Group drag did not preserve the time offset or moved the unselected caption.");
    };
    verifyPositions(12, 27);
    findButton(workspace, QStringLiteral("Undo"))->click();
    verifyPositions(0, 15);
    findButton(workspace, QStringLiteral("Redo"))->click();
    verifyPositions(12, 27);

    const auto base = QFileInfo(output).absolutePath() + '/' + QFileInfo(output).completeBaseName();
    const auto png = base + QStringLiteral(".png");
    const auto wav = base + QStringLiteral(".wav");
    workspace.findChild<QComboBox*>(QStringLiteral("playbackQuality"))->setCurrentIndex(2);
    seekTo(track, 20.0 / 127, 12);
    chooseFileAfterDialogOpens(png);
    workspace.exportFrame();
    require(QTest::qWaitFor([&] { return QFileInfo(png).size() > 0; }, 12000), "PNG export did not create an image.");
    const QImage still(png);
    require(still.size() == QSize(320, 180) && still.pixelColor(160, 90).red() > 150
            && still.pixelColor(40, 150).green() > 150, "PNG did not contain the playhead picture and caption at project resolution.");

    const auto exportWav = [&](const QString& path, bool marked) {
        auto* button = findButton(workspace, QStringLiteral("Export"));
        QTimer::singleShot(60, [&] {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!dialog || dialog->objectName() != QStringLiteral("exportSettings"))
                return;
            dialog->findChildren<QComboBox*>().first()->setCurrentIndex(4);
            dialog->findChild<QCheckBox*>(QStringLiteral("exportMarkedRange"))->setChecked(marked);
            chooseFileAfterDialogOpens(path);
            dialog->accept();
        });
        button->click();
        require(QTest::qWaitFor([&] { return button->accessibleName() == QStringLiteral("Export"); }, 12000), "WAV export did not finish.");
        if (QFileInfo(path).size() <= 44) {
            for (auto* label : workspace.findChildren<QLabel*>()) {
                if (label->isVisible())
                    std::cerr << label->text().toStdString() << '\n';
            }
            require(false, "WAV mix was missing or empty.");
        }
    };
    require(QTest::qWaitFor([&] {
        const auto buttons = workspace.findChildren<QPushButton*>();
        return std::any_of(buttons.cbegin(), buttons.cend(),
            [](const QPushButton* button) { return button->accessibleName() == QStringLiteral("Export"); });
    }, 2000), "PNG export did not return the export controls to idle.");
    exportWav(wav, true);
    exportWav(base + QStringLiteral("-full.wav"), false);
    constexpr int samplesPerFrame = 48000 / 25;
    const auto markedSamples = wavSamples(wav, 12 * samplesPerFrame);
    const auto fullSamples = wavSamples(base + QStringLiteral("-full.wav"), 77 * samplesPerFrame);
    const float left = wavPeak(markedSamples, 0, 2 * samplesPerFrame, 0);
    const float right = wavPeak(markedSamples, 9 * samplesPerFrame, 12 * samplesPerFrame, 1);
    require(left > 0.02f && left < 0.5f && right > 0.02f && right < 0.5f,
            "The WAV mix lost or distorted the source tones.");
    require(wavPeak(markedSamples, 0, 2 * samplesPerFrame, 1) == 0
            && wavPeak(fullSamples, 0, 10 * samplesPerFrame, 0) == 0
            && wavPeak(fullSamples, 0, 10 * samplesPerFrame, 1) == 0,
            "The WAV mix lost the starting gap or channel pan.");
    std::cout << "Group drag and undo, PNG frame, marked WAV, and full WAV passed.\n";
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
    if (argc != 4 && argc != 5)
        return 2;
    const auto arguments = app.arguments();
    const auto mode = arguments.value(4);
    QStandardPaths::setTestModeEnabled(true);
    app.setApplicationName(QStringLiteral("VideoEditorCheck-") + QFileInfo(arguments.at(3)).completeBaseName());

    try {
        TimelineWorkspace workspace;
        workspace.resize(800, 520);
        workspace.show();
        workspace.activateWindow();
        app.processEvents();
        require(workspace.isEnabled(), "The timeline workspace failed to initialize MLT.");

        if (mode == QStringLiteral("projects")) {
            checkProjects(workspace, arguments.at(1), arguments);
            return 0;
        }
        if (mode == QStringLiteral("autosave-child")) {
            chooseFileAfterDialogOpens(arguments.at(1));
            workspace.importMedia();
            return app.exec();
        }
        if (mode == QStringLiteral("fill") || mode == QStringLiteral("fit"))
            createProject(workspace, mode);

        QWidget* track = nullptr;
        for (auto* child : workspace.findChildren<QWidget*>()) {
            if (child->accessibleName() == QStringLiteral("Video timeline"))
                track = child;
        }
        require(track, "The seek surface was not found.");
        if (mode == QStringLiteral("features")) {
            checkFeatures(workspace, *track, arguments.at(1), arguments.at(2), arguments.at(3));
            return 0;
        }
        if (mode == QStringLiteral("roadmap")) {
            checkRoadmap(workspace, *track, arguments.at(1), arguments.at(2), arguments.at(3));
            return 0;
        }
        if (mode == QStringLiteral("group-export")) {
            checkGroupExport(workspace, *track, arguments.at(1), arguments.at(2), arguments.at(3));
            return 0;
        }

        auto* import = findButton(workspace, QStringLiteral("Import"));
        require(!import->icon().pixmap(20, 20).isNull(), "The import icon could not load.");
        chooseFileAfterDialogOpens(QString::fromLocal8Bit(argv[1]));
        import->click();
        chooseFileAfterDialogOpens(QString::fromLocal8Bit(argv[2]));
        import->click();
        require(findButton(workspace, QStringLiteral("Play"))->isEnabled(), "The fixtures were not imported.");
        workspace.activateWindow();
        track->setFocus();
        app.processEvents();
        QTest::qWait(150); // Let short fixture waveforms settle before comparing rendered timeline pixels.

        auto* ripple = findTool(workspace, QStringLiteral("Ripple"));
        ripple->setChecked(true);
        const auto untrimmed = track->grab().toImage();
        dragClip(*track, lanePoint(*track, 50.0 / 150.0, 44) - QPoint(4, 0),
                 lanePoint(*track, 40.0 / 150.0, 44) - QPoint(4, 0));
        require(untrimmed != track->grab().toImage(), "The draggable trim edge did not update the timeline.");
        findButton(workspace, QStringLiteral("Undo"))->click();
        ripple->setChecked(false);
        seekTo(*track, 0.1);
        bool secondsTrimmed = false;
        QTimer::singleShot(50, [&secondsTrimmed] {
            auto* dialog = QApplication::activeModalWidget();
            if (!dialog)
                return;
            const auto spins = dialog->findChildren<QDoubleSpinBox*>();
            if (spins.size() == 2 && spins.at(0)->suffix() == QStringLiteral(" s")) {
                spins.at(1)->setValue(1.440);
                spins.at(0)->setValue(0.480);
                secondsTrimmed = true;
            }
            QMetaObject::invokeMethod(dialog, "accept", Qt::DirectConnection);
        });
        findButton(workspace, QStringLiteral("Trim"))->click();
        require(secondsTrimmed, "The trim dialog did not accept seconds.");
        workspace.activateWindow();
        track->setFocus();
        app.processEvents();
        seekTo(*track, 0.10);
        const QImage beforeCut = track->grab().toImage();
        QTest::keyClick(track, Qt::Key_C);
        const QImage afterCut = track->grab().toImage();
        require(beforeCut != afterCut, "C did not split the clip.");
        QTest::keyClick(track, Qt::Key_Delete);
        require(afterCut != track->grab().toImage(), "Delete did not remove the selected clip.");
        QTest::keyClick(track, Qt::Key_Z, Qt::ControlModifier);
        require(afterCut == track->grab().toImage(), "Undo did not restore the deleted clip and selection.");
        QTest::keyClick(track, Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
        require(afterCut != track->grab().toImage(), "Ctrl+Shift+Z did not redo the deletion.");
        findButton(workspace, QStringLiteral("Undo"))->click();
        findButton(workspace, QStringLiteral("Undo"))->click();
        findButton(workspace, QStringLiteral("Redo"))->click();
        auto* play = findButton(workspace, QStringLiteral("Play"));
        require(!play->icon().pixmap(20, 20).isNull(), "The play icon could not load.");
        workspace.activateWindow();
        track->setFocus();
        app.processEvents();
        const QImage stationary = track->grab().toImage();
        QElapsedTimer startLatency;
        startLatency.start();
        QTest::keyClick(track, Qt::Key_Space);
        if (play->accessibleName() != QStringLiteral("Pause")) {
            for (const auto* label : workspace.findChildren<QLabel*>())
                std::cerr << "Playback status: " << label->text().toStdString() << '\n';
        }
        require(play->accessibleName() == QStringLiteral("Pause"), "Space did not start playback.");
        require(QTest::qWaitFor([&] { return track->grab().toImage() != stationary; }, 1200),
                "The playhead did not advance after Space.");
        auto* meter = workspace.findChild<QProgressBar*>();
        require(meter && QTest::qWaitFor([&] { return meter->value() > 0; }, 500), "The master audio peak meter did not update.");
        std::cout << "First playhead movement took " << startLatency.elapsed() << " ms.\n";
        QTest::keyClick(track, Qt::Key_Space);
        require(play->accessibleName() == QStringLiteral("Play"), "Space did not pause playback.");
        auto* quality = workspace.findChild<QComboBox*>(QStringLiteral("playbackQuality"));
        require(quality && quality->currentData().toInt() == 1 && quality->count() == 3,
                "Full playback quality is not the default.");
        quality->setCurrentIndex(1);
        play->setFocus();
        QTest::keyClick(play, Qt::Key_Space);
        require(play->accessibleName() == QStringLiteral("Pause"), "Space failed with the button focused.");
        QTest::keyClick(play, Qt::Key_Space);
        require(play->accessibleName() == QStringLiteral("Play"), "Space did not pause with the button focused.");
        seekTo(*track, 0.5);

        auto* zoom = workspace.findChild<QSlider*>();
        auto* scroll = workspace.findChild<QScrollArea*>();
        require(zoom && scroll, "Timeline zoom was unavailable.");
        zoom->setValue(200);
        app.processEvents();
        require(scroll->horizontalScrollBar()->maximum() > 0, "Timeline zoom did not make the track scrollable.");
        zoom->setValue(100);
        app.processEvents();
        QTest::keyClick(track, Qt::Key_Plus, Qt::ShiftModifier);
        require(zoom->value() > 100, "Shift+Plus did not zoom in.");
        QTest::keyClick(track, Qt::Key_Minus, Qt::ShiftModifier);
        require(zoom->value() == 100, "Shift+Minus did not zoom out.");
        QTest::keyClick(track, Qt::Key_Equal, Qt::ShiftModifier);
        require(zoom->value() > 100, "Using the shifted equals key did not zoom in.");
        QTest::keyClick(track, Qt::Key_Underscore, Qt::ShiftModifier);
        require(zoom->value() == 100, "Using the shifted underscore key did not zoom out.");
        const QPoint wheelPoint(270, 38);
        QWheelEvent wheel(wheelPoint, track->mapToGlobal(wheelPoint), {}, QPoint(0, 120), Qt::NoButton,
                          Qt::ShiftModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(track, &wheel);
        require(zoom->value() > 100, "Shift+mouse wheel did not zoom in.");
        zoom->setValue(100);
        app.processEvents();

        QTemporaryDir images;
        if (mode == QStringLiteral("tracks")) {
            auto* addTrack = findTool(workspace, QStringLiteral("Add Track"));
            const QString audio = images.filePath(QStringLiteral("tone.wav"));
            require(writeTone(audio), "Could not make a tone fixture.");
            const int oneTrackHeight = track->height();
            // Import the first clip on a general-purpose lane with the playhead away from zero.
            seekTo(*track, 0.50, 10);
            addTrack->click();
            chooseFileAfterDialogOpens(audio);
            import->click();
            seekTo(*track, 8.0 / 150.0, 90);
            auto* detach = findButton(workspace, QStringLiteral("Detach Audio"));
            require(detach->isEnabled(), "The selected clip was missing its audio action.");
            clipAction(*track, lanePoint(*track, 8.0 / 150.0, 90), QStringLiteral("Detach Audio"));
            require(!detach->isEnabled() && track->height() > 2 * oneTrackHeight,
                    "Detach did not create an audio lane when the first lane was occupied.");
            findButton(workspace, QStringLiteral("Undo"))->click();
            require(detach->isEnabled(), "Undo did not restore the combined clip.");
            findButton(workspace, QStringLiteral("Redo"))->click();
            require(!detach->isEnabled(), "Redo did not detach the audio again.");
            addTrack->click();
            findTool(workspace, QStringLiteral("Link A/V"))->setChecked(false);
            // The cursor asks for frame 29. Dropping near the playhead snaps the clip to frame 30.
            seekTo(*track, 30.0 / 150.0, 10);
            dragClip(*track, lanePoint(*track, 8.0 / 150.0, 182), lanePoint(*track, 37.0 / 150.0, 44));
            require(play->isEnabled(), "The multitrack sequence could not load.");
            QTest::keyClick(track, Qt::Key_Space);
            require(play->accessibleName() == QStringLiteral("Pause"), "The multitrack sequence did not play.");
            QTest::qWait(160);
            QTest::keyClick(track, Qt::Key_Space);
            require(play->accessibleName() == QStringLiteral("Play"), "Could not pause the multitrack sequence.");

            bool volumeEdited = false;
            QTimer::singleShot(120, [&volumeEdited] {
                auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                if (dialog) {
                    auto* volume = dialog->findChild<QSpinBox*>();
                    if (volume) {
                        volume->setValue(50);
                        for (auto* fade : dialog->findChildren<QDoubleSpinBox*>())
                            fade->setValue(0.5);
                        volumeEdited = true;
                    }
                    dialog->accept();
                }
            });
            clipAction(*track, lanePoint(*track, 8.0 / 150.0, 136), QStringLiteral("Clip Volume…"));
            require(volumeEdited, "The per-clip volume dialog did not open.");

            require(images.isValid(), "Could not create a fixture directory.");
            QImage picture(40, 20, QImage::Format_RGBA8888);
            picture.fill(Qt::transparent);
            for (int y = 0; y < picture.height(); ++y) {
                for (int x = 0; x < picture.width() / 2; ++x)
                    picture.setPixelColor(x, y, Qt::green);
            }
            const QString path = images.filePath(QStringLiteral("overlay.png"));
            require(picture.save(path), "Could not save the transparent fixture image.");
            addTrack->click();
            chooseFileAfterDialogOpens(path);
            import->click();
            bool imageEdited = false;
            QTimer::singleShot(120, [&imageEdited] {
                auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                if (!dialog)
                    return;
                const auto fields = dialog->findChildren<QDoubleSpinBox*>();
                auto* stretch = dialog->findChild<QCheckBox*>();
                if (fields.size() == 6 && stretch) {
                    fields.at(0)->setValue(10);
                    fields.at(1)->setValue(20);
                    fields.at(2)->setValue(30);
                    fields.at(3)->setValue(50);
                    fields.at(4)->setValue(2);
                    stretch->setChecked(true);
                    imageEdited = true;
                }
                dialog->accept();
            });
            clipAction(*track, lanePoint(*track, 0.1, 44), QStringLiteral("Image Size & Position…"));
            require(imageEdited, "The image transform dialog did not open.");

            // Work in display space so the test behaves identically on a letterboxed monitor.
            seekTo(*track, 18.0 / 150.0, 10);
            QWidget* preview = nullptr;
            for (auto* widget : workspace.findChildren<QWidget*>()) {
                if (widget->accessibleName() == QStringLiteral("Timeline preview"))
                    preview = widget;
            }
            require(preview, "The timeline monitor was not found.");
            const auto fit = QSizeF(16.0 / 9.0, 1.0).scaled(preview->size(), Qt::KeepAspectRatio);
            const auto point = [&](double x, double y) {
                return QPoint(qRound((preview->width() - fit.width()) / 2 + x * fit.width()),
                              qRound((preview->height() - fit.height()) / 2 + y * fit.height()));
            };
            QTest::mouseClick(preview, Qt::LeftButton, Qt::NoModifier, point(0.8, 0.5));
            // Clicking an image in the preview selects it and can start a move immediately.
            dragClip(*preview, point(0.25, 0.45), point(0.35, 0.53));
            dragClip(*preview, point(0.50, 0.78), point(0.60, 0.82));
            const auto center = point(0.40, 0.55);
            const auto handle = point(0.40, 0.28) - QPoint(0, 24);
            const auto release = center + QPoint(center.y() - handle.y(), 0);

            // Test a live draft and Escape before recording any rotation in undo history.
            const auto beforeRotation = preview->grab().toImage();
            QTest::mousePress(preview, Qt::LeftButton, Qt::ShiftModifier, handle);
            QMouseEvent draftMove(QEvent::MouseMove, release, preview->mapToGlobal(release), Qt::NoButton,
                                  Qt::LeftButton, Qt::ShiftModifier);
            QApplication::sendEvent(preview, &draftMove);
            const auto duringRotation = preview->grab().toImage();
            require(beforeRotation.pixelColor(point(0.45, 0.4)).red() > 200
                        && duringRotation.pixelColor(point(0.45, 0.4)).green() > 200,
                    "The live draft did not rotate the actual picture.");
            QTest::keyClick(preview, Qt::Key_Escape);
            QTest::mouseRelease(preview, Qt::LeftButton, Qt::ShiftModifier, release);
            require(beforeRotation == preview->grab().toImage(), "Escape did not restore the committed transform.");
            workspace.activateWindow();
            preview->setFocus();
            app.processEvents();

            dragClip(*preview, handle, release, Qt::ShiftModifier);
            const auto rotated = preview->grab().toImage();
            require(rotated != beforeRotation, "The rotation handle did not commit.");
            QTest::keyClick(preview, Qt::Key_Z, Qt::ControlModifier);
            require(beforeRotation == preview->grab().toImage(), "Undo did not revert the preview gesture.");
            QTest::keyClick(preview, Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
            require(rotated == preview->grab().toImage(), "Redo did not restore the preview gesture.");

            bool transformConfirmed = false;
            QTimer::singleShot(120, [&transformConfirmed] {
                auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                if (!dialog)
                    return;
                const auto fields = dialog->findChildren<QDoubleSpinBox*>();
                if (fields.size() == 6) {
                    const double expected[] = {20, 28, 40, 54, 2, 90};
                    transformConfirmed = true;
                    for (int i = 0; i < fields.size(); ++i)
                        transformConfirmed &= qAbs(fields.at(i)->value() - expected[i]) <= 1.0;
                }
                dialog->reject();
            });
            clipAction(*track, lanePoint(*track, 0.1, 44), QStringLiteral("Image Size & Position…"));
            require(transformConfirmed, "Moving, resizing, and rotating did not commit the expected transform.");

            // Solo the WAV lane and place an editable title over the existing picture layers.
            QTest::mouseClick(track, Qt::LeftButton, Qt::NoModifier, QPoint(34, 196));
            QTimer::singleShot(50, [] {
                if (auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget())) {
                    dialog->findChild<QPlainTextEdit*>()->setPlainText(QStringLiteral("Opening title"));
                    dialog->accept();
                }
            });
            const int heightBeforeTitle = track->height();
            findTool(workspace, QStringLiteral("Title"))->click();
            require(track->height() > heightBeforeTitle, "The title did not open an overlay lane.");
        }

        const QString output = QString::fromLocal8Bit(argv[3]);
        bool exportConfigured = false;
        QTimer::singleShot(50, [&] {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            if (dialog->objectName() != QStringLiteral("exportSettings")) {
                dialog->reject();
                return;
            }
            if (output.endsWith(QStringLiteral(".webm")) || output.endsWith(QStringLiteral(".mkv"))) {
                const auto combos = dialog->findChildren<QComboBox*>();
                combos.at(0)->setCurrentIndex(output.endsWith(QStringLiteral(".webm")) ? 3 : 2);
                combos.at(1)->setCurrentIndex(5); // 30 fps.
                const auto fields = dialog->findChildren<QSpinBox*>();
                fields.at(0)->setValue(output.endsWith(QStringLiteral(".webm")) ? 640 : 360);
                fields.at(1)->setValue(360);
                fields.at(2)->setValue(128);
                dialog->findChild<QDoubleSpinBox*>()->setValue(2.0);
            }
            if (output.endsWith(QStringLiteral(".mov")))
                dialog->findChild<QComboBox*>()->setCurrentIndex(1);
            chooseFileAfterDialogOpens(output);
            exportConfigured = true;
            dialog->accept();
        });
        findButton(workspace, QStringLiteral("Export"))->click();
        require(exportConfigured, "The export settings were not found.");
        QDeadlineTimer deadline(45'000);
        while (!QFileInfo::exists(output) && !deadline.hasExpired()) {
            app.processEvents();
            bool failed = false;
            for (const auto* label : workspace.findChildren<QLabel*>()) {
                if (label->text().startsWith(QStringLiteral("Could not")) || label->text().startsWith(QStringLiteral("The ")))
                    failed = true;
            }
            if (failed)
                break;
            QThread::msleep(20);
        }
        for (const auto* label : workspace.findChildren<QLabel*>())
            std::cerr << "Status: " << label->text().toStdString() << '\n';
        require(QFileInfo(output).size() > 0, "The workspace did not produce its MP4.");
        require(QTest::qWaitFor([&] {
            for (const auto* label : workspace.findChildren<QLabel*>()) {
                if (label->text().startsWith(QStringLiteral("Exported ")))
                    return true;
            }
            return false;
        }, 1500), "The export completion was not reported.");
        std::cout << "The offscreen workspace imported, trimmed, split, undid, played, scrubbed, and exported.\n";
        replyToSavePrompt(QMessageBox::Discard);
        require(workspace.canCloseProject(), "The fixture project could not be discarded.");
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

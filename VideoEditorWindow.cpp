#include "VideoEditorWindow.h"
#include <QCloseEvent>
#include <QCoreApplication>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>

#ifdef VIDEO_EDITOR_HAS_MLT
#include "TimelineWorkspace.h"
#include <QAction>
#include <QFileInfo>
#else
#include <QLabel>
#endif

VideoEditorWindow::VideoEditorWindow(QWidget* parent, const QString& startupProject) : QMainWindow(parent)
{
    ui.setupUi(this);

#ifdef VIDEO_EDITOR_HAS_MLT
    // The monitor follows the timeline playhead, so all media enters through one import path.
    auto* timeline = new TimelineWorkspace(this, startupProject);
    setCentralWidget(timeline);
    auto* file = menuBar()->addMenu(tr("&File"));
    file->addAction(tr("&New Project"), QKeySequence::New, timeline, &TimelineWorkspace::newProject);
    file->addAction(tr("&Open Project…"), QKeySequence::Open, timeline, &TimelineWorkspace::openProject);
    auto* recent = file->addMenu(tr("Open Recent"));
    QObject::connect(recent, &QMenu::aboutToShow, this, [this, recent, timeline] {
        recent->clear();
        for (const auto& path : timeline->recentProjects()) {
            auto* action = recent->addAction(QFileInfo(path).fileName(), timeline, [timeline, path] { timeline->openProjectPath(path); });
            action->setToolTip(path);
        }
        if (recent->isEmpty())
            recent->addAction(tr("No recent projects"))->setEnabled(false);
    });
    file->addAction(tr("&Save Project"), QKeySequence::Save, timeline, &TimelineWorkspace::saveProject);
    file->addAction(tr("Save Project &As…"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_S), timeline, &TimelineWorkspace::saveProjectAs);
    file->addAction(tr("Archive Project with Media…"), timeline, &TimelineWorkspace::archiveProject);
    file->addAction(tr("Recover &Autosave…"), timeline, &TimelineWorkspace::recoverProject);
    file->addSeparator();
    auto* import = file->addAction(tr("&Import Media…"), timeline, &TimelineWorkspace::importMedia);
    import->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_I));
    file->addAction(tr("&Relink Missing Media…"), timeline, &TimelineWorkspace::relinkMissingMedia);
    file->addAction(tr("Relink From Folder…"), timeline, &TimelineWorkspace::relinkFolder);
    file->addSeparator();
    file->addAction(tr("Export Current Frame as PNG…"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_P),
                    timeline, &TimelineWorkspace::exportFrame);
#else
    auto* message = new QLabel(tr("Build with the MLT SDK to open the video editor."), this);
    message->setAlignment(Qt::AlignCenter);
    message->setWordWrap(true);
    setCentralWidget(message);
#endif
    auto* help = menuBar()->addMenu(tr("&Help"));
    help->addAction(tr("&About VideoEditor"), this, [this] {
        QMessageBox::about(this, tr("About VideoEditor"),
            tr("<b>VideoEditor %1</b><p>A Windows timeline editor for video, sound, stills, and captions.</p>"
               "<p>Uses Qt, MLT, and FFmpeg. See the third-party notices shipped with the app.</p>")
                .arg(QCoreApplication::applicationVersion()));
    });
}

void VideoEditorWindow::closeEvent(QCloseEvent* event)
{
#ifdef VIDEO_EDITOR_HAS_MLT
    auto* timeline = static_cast<TimelineWorkspace*>(centralWidget());
    if (timeline && !timeline->canCloseProject()) {
        event->ignore();
        return;
    }
#endif
    QMainWindow::closeEvent(event);
}

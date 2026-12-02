#include "VideoEditorWindow.h"
#include <QtWidgets/QApplication>
#include <QCommandLineParser>
#include <QFileInfo>
#include <QStandardPaths>
#include <QUuid>
#ifdef VIDEO_EDITOR_HAS_MLT
#include <QAudioDevice>
#include <QMediaDevices>
#endif

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("VideoEditor"));
#ifdef VIDEO_EDITOR_VERSION
    app.setApplicationVersion(QStringLiteral(VIDEO_EDITOR_VERSION));
#else
    app.setApplicationVersion(QStringLiteral("0.1.0"));
#endif
    QCommandLineParser options;
    options.setApplicationDescription(QStringLiteral("VideoEditor for Windows"));
    options.addHelpOption();
    options.addVersionOption();
    options.addOption(QCommandLineOption(QStringLiteral("runtime-check"), QStringLiteral("Verify the packaged runtime.")));
    options.addPositionalArgument(QStringLiteral("project"), QStringLiteral("Path to a .veproj project file."), QStringLiteral("[project]"));
    options.process(app);
    if (options.isSet(QStringLiteral("runtime-check"))) {
        QStandardPaths::setTestModeEnabled(true);
        app.setApplicationName(QStringLiteral("VideoEditorRuntimeCheck-") + QUuid::createUuid().toString(QUuid::WithoutBraces));
        VideoEditorWindow window;
#ifdef VIDEO_EDITOR_HAS_MLT
        // Initialize the packaged audio backend without opening any microphone or speaker.
        QMediaDevices::audioInputs();
        return window.centralWidget() && window.centralWidget()->isEnabled() ? 0 : 1;
#else
        return 2;
#endif
    }
    const auto arguments = options.positionalArguments();
    if (arguments.size() > 1)
        options.showHelp(2);
    const QString project = arguments.isEmpty() ? QString{} : QFileInfo(arguments.first()).absoluteFilePath();
    VideoEditorWindow window(nullptr, project);
    window.show();
    return app.exec();
}

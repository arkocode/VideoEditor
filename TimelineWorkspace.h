#pragma once

#include <QWidget>
#include <QStringList>

#include <memory>

class TimelineWorkspace final : public QWidget
{
public:
    explicit TimelineWorkspace(QWidget* parent = nullptr, const QString& startupProject = {});
    ~TimelineWorkspace() override;
    void pause();
    void importMedia();
    void newProject();
    void openProject();
    void openProjectPath(const QString& path);
    QStringList recentProjects() const;
    void saveProject();
    void saveProjectAs();
    void archiveProject();
    void recoverProject();
    void relinkMissingMedia();
    void relinkFolder();
    void exportFrame();
    bool canCloseProject();

private:
    class Session;
    std::unique_ptr<Session> session;
};

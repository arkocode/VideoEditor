#pragma once

#include <QtWidgets/QMainWindow>
#include "ui_VideoEditorWindow.h"

class VideoEditorWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit VideoEditorWindow(QWidget* parent = nullptr, const QString& startupProject = {});

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    Ui::VideoEditorWindow ui;
};

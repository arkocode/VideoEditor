#include "TimelineWorkspace.h"

#include "TimelineProject.h"
#include "TimelineEffectDialogs.h"
#include "TimelineExport.h"
#include "TimelineInspector.h"
#include "TimelineCaptions.h"
#include "TimelineMediaTools.h"
#include "TimelineVoice.h"
#include "TimelineRender.h"

#include <Mlt.h>

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCache>
#include <QComboBox>
#include <QCheckBox>
#include <QContextMenuEvent>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QEvent>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QIcon>
#include <QImage>
#include <QImageReader>
#include <QHash>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QSettings>
#include <QSplitter>
#include <QStyle>
#include <QUrl>
#include <QProgressBar>
#include <QProgressDialog>
#include <QLockFile>
#include <QMenu>
#include <QMetaObject>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPaintEvent>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QShortcut>
#include <QSet>
#include <QSlider>
#include <QSpinBox>
#include <QStandardPaths>
#include <QThread>
#include <QTimer>
#include <QToolButton>
#include <QUndoCommand>
#include <QUndoStack>
#include <QUuid>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <functional>
#include <limits>
#include <optional>
#include <utility>

namespace {

using TimelineExport::exportSettings;
using TimelineExport::renderExport;
using TimelineRender::ImageDraft;
using TimelineRender::ImageTransform;
using TimelineRender::aroundImageCenter;
using TimelineRender::configureProfile;
using TimelineRender::fittedImageBox;
using TimelineRender::imageBox;
using TimelineRender::isImageFile;
using TimelineRender::makeSequence;
using TimelineRender::openMedia;
using TimelineRender::overlayKey;
using TimelineRender::previewImage;
using TimelineRender::readWaveform;
using TimelineRender::stereoPeaks;
using TimelineRender::videoFormat;

QSettings localSettings()
{
    return QSettings(QStringLiteral("VideoEditor"), QCoreApplication::applicationName());
}

void setButtonIcon(QPushButton* button, const QString& action, const QString& icon,
                   const QString& shortcut = {})
{
    button->setIcon(QIcon(QStringLiteral(":/icons/%1.svg").arg(icon)));
    button->setAccessibleName(action);
    button->setToolTip(shortcut.isEmpty() ? action : QStringLiteral("%1 (%2)").arg(action, shortcut));
}

struct MltRuntime
{
    // Initialize the plugin factory before creating any producers or consumers.
    const bool loaded = mlt_factory_init(nullptr) != nullptr;
    ~MltRuntime()
    {
        if (loaded)
            mlt_factory_close();
    }
};

class Preview final : public QWidget
{
public:
    explicit Preview(QWidget* parent) : QWidget(parent)
    {
        setAccessibleName(tr("Timeline preview"));
        setFocusPolicy(Qt::ClickFocus);
        setMouseTracking(true);
    }

    std::function<void(const ImageTransform&)> previewTransform;
    std::function<void(const ImageTransform&)> commitTransform;
    std::function<void()> cancelTransform;
    std::function<void(const QPointF&, const QSizeF&)> selectAt;

    void setDisplayAspect(qreal aspect) { displayAspect = aspect; }
    qreal guideAspect = 0;

    void showImageControls(std::optional<ImageTransform> transform = {}, QSize source = {})
    {
        gesture.reset();
        overlay = transform;
        sourceSize = source;
        unsetCursor();
        update();
    }

    void present(const QImage& frame)
    {
        image = frame;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.fillRect(rect(), Qt::black);
        if (image.isNull())
            return;

        // Scale the decoded picture to the monitor while preserving its display aspect.
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        const auto canvas = canvasRect();
        painter.drawImage(canvas, image);
        if (guideAspect > 0) {
            const auto framed = QSizeF(guideAspect, 1).scaled(canvas.size(), Qt::KeepAspectRatio);
            const QRectF guide(canvas.center() - QPointF(framed.width() / 2, framed.height() / 2), framed);
            painter.setPen(QPen(QColor(0, 0, 0, 170), 3));
            painter.drawRect(guide.adjusted(1, 1, -1, -1));
            painter.setPen(QPen(QColor(230, 238, 250, 210), 1, Qt::DashLine));
            painter.drawRect(guide.adjusted(1, 1, -1, -1));
        }
        if (!overlay)
            return;

        const QRectF box = overlayBox(*overlay);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setWorldTransform(aroundImageCenter(box, overlay->rotation));
        // A shadow keeps the controls readable over both light and dark footage.
        painter.setPen(QPen(QColor(15, 23, 34), 3));
        painter.drawRect(box);
        painter.setPen(QPen(QColor(120, 207, 255), 1.5));
        painter.drawRect(box);
        painter.drawLine(QPointF(box.center().x(), box.top()), rotationHandle(box));
        painter.setBrush(QColor(242, 249, 255));
        for (const auto& corner : corners(box))
            painter.drawEllipse(corner, 4.5, 4.5);
        painter.drawEllipse(rotationHandle(box), 4.5, 4.5);
    }

    void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() != Qt::LeftButton) {
            QWidget::mousePressEvent(event);
            return;
        }
        int handle = hitTest(event->position());
        if (handle == outside && selectAt) {
            const auto canvas = canvasRect();
            selectAt(event->position() - canvas.topLeft(), canvas.size());
            handle = hitTest(event->position());
        }
        if (handle == outside)
            return;
        setFocus(Qt::MouseFocusReason);
        gesture = Gesture{*overlay, overlayBox(*overlay), event->position(), handle};
        event->accept();
    }

    void mouseMoveEvent(QMouseEvent* event) override
    {
        if (!gesture) {
            switch (hitTest(event->position())) {
            case moveHandle: setCursor(Qt::SizeAllCursor); break;
            case rotateHandle: setCursor(Qt::CrossCursor); break;
            case 0: case 2: setCursor(Qt::SizeFDiagCursor); break;
            case 1: case 3: setCursor(Qt::SizeBDiagCursor); break;
            default:
                unsetCursor();
            }
            return;
        }
        updateGesture(event->position(), event->modifiers());
        event->accept();
    }

    void mouseReleaseEvent(QMouseEvent* event) override
    {
        if (!gesture || event->button() != Qt::LeftButton)
            return;
        updateGesture(event->position(), event->modifiers());
        const bool changed = *overlay != gesture->original;
        const auto result = *overlay;
        gesture.reset();
        if (changed && commitTransform)
            commitTransform(result);
        event->accept();
    }

    void keyPressEvent(QKeyEvent* event) override
    {
        if (event->key() == Qt::Key_Escape && gesture) {
            overlay = gesture->original;
            gesture.reset();
            if (cancelTransform)
                cancelTransform();
            update();
            return;
        }
        QWidget::keyPressEvent(event);
    }

private:
    static constexpr int outside = -1;
    static constexpr int moveHandle = 4;
    static constexpr int rotateHandle = 5;

    struct Gesture
    {
        ImageTransform original;
        QRectF box;
        QPointF down;
        int handle;
    };

    QRectF canvasRect() const
    {
        const QSizeF scaled = QSizeF(displayAspect, 1.0).scaled(size(), Qt::KeepAspectRatio);
        return QRectF(QPointF((width() - scaled.width()) / 2, (height() - scaled.height()) / 2), scaled);
    }

    QRectF overlayBox(const ImageTransform& transform) const
    {
        const auto canvas = canvasRect();
        return fittedImageBox(transform, sourceSize, canvas.size()).translated(canvas.topLeft());
    }

    static std::array<QPointF, 4> corners(const QRectF& box)
    {
        return {box.topLeft(), box.topRight(), box.bottomRight(), box.bottomLeft()};
    }

    static QPointF rotationHandle(const QRectF& box) { return QPointF(box.center().x(), box.top() - 24); }

    int hitTest(const QPointF& position) const
    {
        if (!overlay || image.isNull())
            return outside;
        const auto box = overlayBox(*overlay);
        const auto local = aroundImageCenter(box, -overlay->rotation).map(position);
        if (QLineF(local, rotationHandle(box)).length() <= 8)
            return rotateHandle;
        const auto handles = corners(box);
        for (int i = 0; i < static_cast<int>(handles.size()); ++i) {
            if (QLineF(local, handles[i]).length() <= 8)
                return i;
        }
        return box.contains(local) ? moveHandle : outside;
    }

    void updateGesture(const QPointF& position, Qt::KeyboardModifiers modifiers)
    {
        const auto canvas = canvasRect();
        if (canvas.isEmpty())
            return;
        const auto& drag = *gesture;
        const auto delta = position - drag.down;
        ImageTransform next = drag.original;
        if (drag.handle == moveHandle) {
            next.rect.translate(delta.x() / canvas.width(), delta.y() / canvas.height());
        } else if (drag.handle == rotateHandle) {
            const auto from = drag.down - drag.box.center();
            const auto to = position - drag.box.center();
            if (!to.isNull()) {
                constexpr double degrees = 57.29577951308232;
                next.rotation += (std::atan2(to.y(), to.x()) - std::atan2(from.y(), from.x())) * degrees;
                if (modifiers.testFlag(Qt::ShiftModifier))
                    next.rotation = std::round(next.rotation / 15) * 15;
                next.rotation = std::remainder(next.rotation, 360.0);
            }
        } else if (!delta.isNull()) {
            // Inverse rotation gives the drag in the image's local axes. Keep the opposite corner fixed.
            const auto handles = corners(drag.box);
            const int opposite = (drag.handle + 2) % 4;
            const QPointF diagonal = handles[drag.handle] - handles[opposite];
            QTransform rotation;
            rotation.rotate(drag.original.rotation);
            const QPointF wanted = diagonal + rotation.inverted().map(delta);
            double scaleX = wanted.x() / diagonal.x();
            double scaleY = wanted.y() / diagonal.y();
            const bool preserve = !next.stretch || modifiers.testFlag(Qt::ShiftModifier);
            if (preserve) {
                const double uniform = QPointF::dotProduct(wanted, diagonal) / QPointF::dotProduct(diagonal, diagonal);
                const double minimum = qMax(0.001 / next.rect.width(), 0.001 / next.rect.height());
                const double maximum = qMin(4.0 / next.rect.width(), 4.0 / next.rect.height());
                scaleX = scaleY = qBound(minimum, uniform, maximum);
            } else {
                scaleX = qBound(0.001 / next.rect.width(), scaleX, 4.0 / next.rect.width());
                scaleY = qBound(0.001 / next.rect.height(), scaleY, 4.0 / next.rect.height());
            }
            const auto fixed = aroundImageCenter(drag.box, drag.original.rotation).map(handles[opposite]);
            const auto center = fixed + rotation.map(QPointF(diagonal.x() * scaleX, diagonal.y() * scaleY) / 2);
            next.rect.setSize(QSizeF(next.rect.width() * scaleX, next.rect.height() * scaleY));
            next.rect.moveCenter(QPointF((center.x() - canvas.left()) / canvas.width(),
                                         (center.y() - canvas.top()) / canvas.height()));
        }
        if (next == *overlay)
            return;
        overlay = next;
        if (previewTransform)
            previewTransform(next);
        update();
    }

    QImage image;
    qreal displayAspect = 1.0;
    std::optional<ImageTransform> overlay;
    QSize sourceSize;
    std::optional<Gesture> gesture;
};

class TrackView final : public QWidget
{
public:
    TrackView(const TimelineProject& timeline, QWidget* parent)
        : QWidget(parent), project(timeline)
    {
        setAccessibleName(tr("Video timeline"));
        setFocusPolicy(Qt::StrongFocus);
        setMouseTracking(true);
        setAcceptDrops(true);
        syncProject();
    }

    int playhead = 0;
    int activeTrack = 0;
    int selectedClip = -1;
    bool ripple = false;
    bool syncRipple = false;
    bool linked = true;
    QList<TimelineProject::ClipLocation> selectedGroup;
    QHash<QString, QList<float>> waveforms;
    QHash<QString, QImage> thumbnails;
    bool showThumbnails = false;
    std::function<void(int)> seekTo;
    std::function<void()> togglePlayback;
    std::function<void()> selectionChanged;
    std::function<void()> dragStarted;
    std::function<void(int, int, int, int)> dropClip;
    std::function<void(const QList<TimelineProject::ClipLocation>&, int, int)> dropGroup;
    std::function<void(int, int, bool, int)> trimClip;
    std::function<void(int, int, int, int)> adjustAudioHandle;
    std::function<void(int, bool)> toggleTrackAudio;
    std::function<void(const QPoint&)> openClipMenu;
    std::function<void(int, const QPoint&)> openTrackMenu;
    std::function<void(int, int, const QPoint&)> openGapMenu;
    std::function<void(QStringList, int)> dropFiles;
    std::function<void(int, int)> wheelZoom;

    int frameForZoom(int x) const { return frameAtX(x); }
    int xForZoom(int frame) const { return xForFrame(frame, visibleFrames()); }

    void setZoom(int percent, int baseWidth)
    {
        zoom = percent;
        setMinimumWidth(qMax(1, baseWidth) * qMax(100, zoom) / 100);
        update();
    }

    void syncProject()
    {
        const auto& tracks = project.tracks();
        activeTrack = qMin(activeTrack, static_cast<int>(tracks.size()) - 1);
        if (selectedClip >= tracks.at(activeTrack).clips.size())
            selectedClip = -1;
        drag.reset();
        audioDrag.reset();
        scrubbing = false;

        // All lanes accept all media. Later tracks are drawn above earlier tracks.
        rows.clear();
        for (int index = static_cast<int>(tracks.size()) - 1; index >= 0; --index)
            rows.append(index);
        setFixedHeight(rulerHeight + static_cast<int>(rows.size()) * rowHeight);
        update();
    }

    int activeRowCenter() const { return rulerHeight + rows.indexOf(activeTrack) * rowHeight + rowHeight / 2; }
    int trackAt(int y) const { return laneAt(y); }

protected:
    void paintEvent(QPaintEvent* event) override
    {
        QPainter painter(this);
        const QRect dirty = event->rect();
        painter.fillRect(dirty, QColor(24, 31, 41));
        const int duration = project.frameCount();
        const int length = visibleFrames();
        const QFontMetrics metrics = painter.fontMetrics();
        const auto range = project.range();
        if (range.complete()) {
            const int from = xForFrame(range.in, length);
            const int to = xForFrame(range.out, length);
            painter.fillRect(QRect(from, 0, qMax(1, to - from), rulerHeight), QColor(37, 71, 72));
        }
        painter.setBrush(QColor(241, 165, 100));
        painter.setPen(Qt::NoPen);
        const auto& markers = project.markers();
        for (auto it = markers.cbegin(); it != markers.cend(); ++it) {
            if (it.key() < duration) {
                const int x = xForFrame(it.key(), length);
                painter.drawPolygon(QPolygon{{x - 4, 1}, {x + 4, 1}, {x, 7}});
            }
        }
        QList<int> gridLines;
        if (duration > 0) {
            // Use round time increments and draw light minor divisions between labeled ticks.
            const double ideal = project.format().secondsAtFrame(length) * 96 / laneWidth();
            const double power = std::pow(10.0, std::floor(std::log10(ideal)));
            const double units = ideal / power;
            const double seconds = power * (units <= 1 ? 1 : units <= 2 ? 2 : units <= 5 ? 5 : 10);
            const int major = qMax(1, project.format().frameAtSeconds(seconds, length));
            const int minor = qMax(1, major / 5);
            for (qint64 at = 0; at <= length; at += major) {
                const int frame = static_cast<int>(at);
                const int x = xForFrame(frame, length);
                gridLines.append(x);
                const int decimals = seconds < 0.1 ? 2 : 1;
                const QString time = tr("%1 s").arg(project.format().secondsAtFrame(frame), 0, 'f', decimals);
                painter.setPen(QColor(154, 169, 190));
                painter.drawLine(x, 17, x, rulerHeight);
                painter.drawText(qMin(x + 3, width() - metrics.horizontalAdvance(time) - 3), 14, time);
                painter.setPen(QColor(47, 60, 78));
                for (int division = 1; division <= 4 && division * minor < major && at + division * minor <= length; ++division) {
                    const int mark = xForFrame(static_cast<int>(at + division * minor), length);
                    painter.drawLine(mark, 20, mark, rulerHeight);
                    gridLines.append(mark);
                }
            }
        }

        const auto peer = linked ? project.linkedClip(activeTrack, selectedClip) : TimelineProject::ClipLocation{-1, -1};
        const QSet<TimelineProject::ClipLocation> selected(selectedGroup.cbegin(), selectedGroup.cend());
        for (int row = 0; row < rows.size(); ++row) {
            const int index = rows.at(row);
            const auto& track = project.tracks().at(index);
            const bool active = index == activeTrack;
            const int y = rulerHeight + row * rowHeight;
            if (y + rowHeight <= dirty.top() || y > dirty.bottom())
                continue;
            const QRect header(0, y, headerWidth - 1, rowHeight - 1);
            const QRect lane(headerWidth, y, width() - headerWidth, rowHeight - 1);
            painter.fillRect(header, active ? QColor(52, 78, 106) : QColor(35, 44, 59));
            painter.fillRect(lane, active ? QColor(33, 46, 62) : QColor(28, 37, 50));
            if (duration > 0) {
                // Small vertical marks continue the visual rhythm through otherwise empty lanes.
                painter.setPen(QColor(42, 53, 69));
                for (const int x : gridLines)
                    painter.drawLine(x, y + 1, x, y + rowHeight - 3);
            }
            painter.setPen(Qt::white);
            const QString name = track.name.isEmpty() ? tr("T%1").arg(index + 1) : track.name;
            const QString mark = track.locked ? QStringLiteral("🔒 ") : track.pictureHidden ? QStringLiteral("− ") : QString{};
            painter.drawText(header.adjusted(0, 0, 0, -16), Qt::AlignCenter,
                             metrics.elidedText(mark + name, Qt::ElideRight, header.width() - 3));
            for (int control = 0; control < 2; ++control) {
                const QRect button(control == 0 ? 5 : 27, y + rowHeight - 18, 19, 14);
                const bool on = control == 0 ? track.muted : track.solo;
                painter.fillRect(button, on ? QColor(154, 90, 38) : QColor(45, 54, 68));
                painter.drawText(button, Qt::AlignCenter, control == 0 ? tr("M") : tr("S"));
            }
            if (track.clips.isEmpty() && active) {
                painter.setPen(QColor(180, 193, 210));
                painter.drawText(lane.adjusted(8, 0, 0, 0), Qt::AlignVCenter, tr("Import media here"));
            }
            for (int i = 0; i < track.clips.size(); ++i) {
                const auto& clip = track.clips.at(i);
                const int left = xForFrame(clip.startFrame, length);
                const int end = clip.endFrame();
                const QRect clipRect(left, y + 3, qMax(1, xForFrame(end, length) - left - 1), rowHeight - 7);
                // Include a few pixels for the keyframe diamonds and audio handles at the edges.
                if (!clipRect.adjusted(-4, -4, 4, 4).intersects(dirty))
                    continue;
                const bool highlighted = (active && i == selectedClip) || (index == peer.track && i == peer.clip)
                    || selected.contains({index, i});
                const QColor clipColor = track.locked ? QColor(61, 64, 71) : clip.streams == TimelineProject::Streams::AudioOnly ? QColor(45, 76, 69)
                    : clip.isOverlay() ? QColor(78, 64, 105) : QColor(53, 67, 86);
                painter.fillRect(clipRect, highlighted ? clipColor.lighter(147) : clipColor);
                if (showThumbnails && clipRect.width() > 60) {
                    const auto thumbnail = thumbnails.constFind(clip.sourcePath);
                    if (thumbnail != thumbnails.cend() && !thumbnail->isNull()) {
                        const auto size = thumbnail->size().scaled(QSize(50, clipRect.height() - 6), Qt::KeepAspectRatio);
                        painter.setOpacity(0.7);
                        painter.drawImage(QRect(clipRect.right() - size.width() - 4, clipRect.top() + 3, size.width(), size.height()), *thumbnail);
                        painter.setOpacity(1);
                    }
                }
                drawWaveform(painter, clipRect, clip, dirty);
                painter.setPen(Qt::white);
                if (clipRect.width() > 10) {
                    const QString name = clip.streams == TimelineProject::Streams::Title ? clip.title : QFileInfo(clip.sourcePath).fileName();
                    painter.drawText(clipRect.adjusted(5, 0, -5, 0), Qt::AlignVCenter,
                                     metrics.elidedText(name, Qt::ElideRight, clipRect.width() - 10));
                }
                if (highlighted && clipRect.width() >= 16) {
                    painter.setPen(QColor(160, 215, 255));
                    painter.drawLine(clipRect.left() + 2, clipRect.top() + 5, clipRect.left() + 2, clipRect.bottom() - 5);
                    painter.drawLine(clipRect.right() - 2, clipRect.top() + 5, clipRect.right() - 2, clipRect.bottom() - 5);
                    painter.setBrush(QColor(243, 181, 91));
                    painter.setPen(Qt::NoPen);
                    for (const auto& key : clip.effects.keys) {
                        if (key.frame >= clip.inFrame && key.frame < clip.outFrame) {
                            const int x = xForFrame(clip.startFrame + key.frame - clip.inFrame, length);
                            const int y = clipRect.bottom() - 2;
                            painter.drawPolygon(QPolygon{{x - 3, y}, {x, y - 3}, {x + 3, y}, {x, y + 3}});
                        }
                    }
                    if (clip.hasAudio() && active && i == selectedClip && !track.locked && clipRect.width() >= 36) {
                        painter.setPen(QPen(QColor(123, 212, 192, 155), 1));
                        painter.setBrush(QColor(161, 232, 214));
                        const auto knobs = audioKnobs(clip, index, length);
                        painter.drawLine(clipRect.left() + 2, knobs[2].y(), clipRect.right() - 2, knobs[2].y());
                        for (const auto& knob : knobs)
                            painter.drawEllipse(knob, 3, 3);
                    }
                }
            }
            // Draw the overlap after every clip so the incoming clip cannot cover its marker.
            for (int i = 0; i < track.clips.size(); ++i) {
                if (const int fade = project.crossfadeLength(index, i); fade > 0) {
                    const int frame = track.clips.at(i).endFrame();
                    const int cut = xForFrame(frame, length);
                    const int end = xForFrame(frame + fade, length);
                    painter.fillRect(QRect(cut, y + 3, qMax(2, end - cut), 5), QColor(175, 140, 229));
                }
            }
        }
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QColor(119, 222, 209));
        for (const int marker : {range.in, range.out}) {
            if (marker >= 0) {
                const int x = xForFrame(marker, length);
                painter.drawLine(x, 0, x, rulerHeight - 1);
            }
        }
        if (duration > 0) {
            const int x = xForFrame(playhead, length);
            painter.setPen(QPen(QColor(255, 204, 103), 2));
            painter.drawLine(x, rulerHeight - 4, x, height());
        }
        // Draw a ghost at the proposed destination. The timeline itself changes only on release.
        if (drag && drag->moving && drag->target >= 0) {
            const QColor color = drag->valid ? QColor(103, 192, 255) : QColor(252, 118, 118);
            painter.setPen(color);
            const auto ghost = [&](int lane, qint64 from, qint64 to) {
                const auto row = rows.indexOf(lane);
                if (row < 0 || from > length || to < 0)
                    return;
                const int start = xForFrame(static_cast<int>(std::clamp<qint64>(from, 0, length)), length);
                const int end = xForFrame(static_cast<int>(std::clamp<qint64>(to, 0, length)), length);
                const QRect box(start, rulerHeight + row * rowHeight + 3, qMax(1, end - start), rowHeight - 7);
                painter.fillRect(box, QColor(color.red(), color.green(), color.blue(), 80));
                painter.drawRect(box.adjusted(0, 0, -1, -1));
            };
            if (drag->group.isEmpty()) {
                const auto& clip = project.tracks().at(drag->source).clips.at(drag->clip);
                const int start = drag->trim == 0 || (drag->trim < 0 && !ripple) ? drag->start : clip.startFrame;
                const qint64 end = drag->trim == 0 ? static_cast<qint64>(drag->start) + clip.length() : drag->trim > 0 ? drag->start
                    : ripple ? static_cast<qint64>(clip.endFrame()) + clip.startFrame - drag->start : clip.endFrame();
                ghost(drag->target, start, end);
            } else {
                const int laneDelta = drag->target - drag->source;
                for (const auto& member : drag->group) {
                    const auto& clip = project.tracks().at(member.track).clips.at(member.clip);
                    ghost(member.track + laneDelta, static_cast<qint64>(clip.startFrame) + drag->frameDelta,
                        static_cast<qint64>(clip.endFrame()) + drag->frameDelta);
                }
            }
            if (drag->guide >= 0) {
                const int x = xForFrame(drag->guide, length);
                painter.drawLine(x, rulerHeight - 4, x, height());
            }
        }
    }

    void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() != Qt::LeftButton)
            return;
        setFocus(Qt::MouseFocusReason);
        const QPointF position = event->position();
        const int target = laneAt(position.y());
        const int frame = frameAtX(position.x());
        bool groupDrag = false;
        if (target >= 0) {
            const int rowY = static_cast<int>(position.y()) - rulerHeight - rows.indexOf(target) * rowHeight;
            if (rowY >= rowHeight - 18 && position.x() >= 5 && position.x() < 46 && toggleTrackAudio) {
                toggleTrackAudio(target, position.x() >= 27);
                return;
            }
            const auto prior = TimelineProject::ClipLocation{activeTrack, selectedClip};
            activeTrack = target;
            selectedClip = clipAtPointer(project.tracks().at(target), position.x());
            if (event->modifiers().testFlag(Qt::ControlModifier) && selectedClip >= 0) {
                if (selectedGroup.isEmpty() && prior.clip >= 0 && (prior.track != target || prior.clip != selectedClip))
                    selectedGroup.append(prior);
                const auto existing = std::find_if(selectedGroup.begin(), selectedGroup.end(), [&](const auto& item) {
                    return item.track == target && item.clip == selectedClip;
                });
                if (existing == selectedGroup.end())
                    selectedGroup.append({target, selectedClip});
                else {
                    selectedGroup.erase(existing);
                    if (!selectedGroup.isEmpty()) {
                        activeTrack = selectedGroup.last().track;
                        selectedClip = selectedGroup.last().clip;
                    } else {
                        selectedClip = -1;
                    }
                }
                if (selectionChanged)
                    selectionChanged();
                update();
                return;
            }
            groupDrag = selectedGroup.size() > 1 && selectedGroup.contains({target, selectedClip});
            if (!groupDrag)
                selectedGroup.clear();
            if (!groupDrag && selectedClip >= 0 && prior.track == target && prior.clip == selectedClip && project.canEditTrack(target)) {
                const auto& clip = project.tracks().at(target).clips.at(selectedClip);
                if (clip.hasAudio() && xForZoom(clip.endFrame()) - xForZoom(clip.startFrame) >= 36) {
                    const auto knobs = audioKnobs(clip, target, visibleFrames());
                    for (int kind = 0; kind < static_cast<int>(knobs.size()); ++kind) {
                        if ((position - knobs[kind]).manhattanLength() <= 6) {
                            const std::array<int, 3> values{clip.fadeIn, clip.fadeOut, clip.volume};
                            audioDrag = AudioDrag{target, selectedClip, kind, position, values[kind], values[kind]};
                            if (dragStarted)
                                dragStarted();
                            return;
                        }
                    }
                }
            }
            if (selectionChanged)
                selectionChanged();
            update();
        }
        if (target >= 0 && selectedClip >= 0 && (groupDrag || project.canEditTrack(target))) {
            // Keep the original playhead available as a snap point while dragging a clip.
            const auto& clip = project.tracks().at(target).clips.at(selectedClip);
            const int edge = groupDrag ? 0 : edgeAt(clip, position.x());
            const int anchor = edge > 0 ? clip.endFrame() : clip.startFrame;
            drag = Drag{position, target, selectedClip, frame - anchor, edge};
            if (groupDrag) {
                auto selection = selectedGroup;
                const TimelineProject::ClipLocation primary{target, selectedClip};
                selection.removeOne(primary);
                selection.prepend(primary);
                drag->group = project.moveGroupMembers(selection, linked);
                if (!drag->group.isEmpty())
                    prepareGroupSnapping(*drag);
            }
        } else if (position.x() >= headerWidth) {
            scrubbing = true;
            seekAt(frame);
        }
    }

    void contextMenuEvent(QContextMenuEvent* event) override
    {
        if (event->reason() != QContextMenuEvent::Keyboard) {
            const int lane = laneAt(event->pos().y());
            if (lane < 0)
                return;
            if (event->pos().x() < headerWidth) {
                if (openTrackMenu) {
                    openTrackMenu(lane, event->globalPos());
                    event->accept();
                }
                return;
            }
            const int index = project.tracks().at(lane).clipAt(frameAtX(event->pos().x()));
            if (index < 0) {
                if (openGapMenu)
                    openGapMenu(lane, frameAtX(event->pos().x()), event->globalPos());
                return;
            }
            activeTrack = lane;
            selectedClip = index;
        }
        if (selectedClip >= 0 && openClipMenu) {
            setFocus(Qt::MouseFocusReason);
            if (selectionChanged)
                selectionChanged();
            update();
            openClipMenu(event->globalPos());
            event->accept();
        }
    }

    void dragEnterEvent(QDragEnterEvent* event) override
    {
        if (dropFiles && event->mimeData()->hasUrls())
            event->acceptProposedAction();
    }

    void dropEvent(QDropEvent* event) override
    {
        QStringList files;
        const int lane = laneAt(event->position().y());
        for (const auto& url : event->mimeData()->urls()) {
            if (url.isLocalFile() && QFileInfo(url.toLocalFile()).isFile())
                files.append(url.toLocalFile());
        }
        if (lane >= 0 && !files.isEmpty() && dropFiles) {
            activeTrack = lane;
            dropFiles(files, frameAtX(event->position().x()));
            event->acceptProposedAction();
        }
    }

    void wheelEvent(QWheelEvent* event) override
    {
        if (!wheelZoom || !event->modifiers().testFlag(Qt::ShiftModifier)) {
            wheelRemainder = 0;
            QWidget::wheelEvent(event);
            return;
        }
        // Some Windows drivers report a shifted wheel as horizontal scrolling.
        const QPoint angle = event->angleDelta();
        wheelRemainder += angle.y() != 0 ? angle.y() : angle.x();
        const int steps = wheelRemainder / 120;
        wheelRemainder %= 120;
        if (steps != 0)
            wheelZoom(steps, qRound(event->position().x()));
        else if (angle.isNull() && !event->pixelDelta().isNull())
            wheelZoom((event->pixelDelta().y() != 0 ? event->pixelDelta().y() : event->pixelDelta().x()) > 0 ? 1 : -1,
                      qRound(event->position().x()));
        if (event->phase() == Qt::ScrollEnd)
            wheelRemainder = 0;
        event->accept();
    }

    void mouseMoveEvent(QMouseEvent* event) override
    {
        if (audioDrag && event->buttons().testFlag(Qt::LeftButton)) {
            auto& handle = *audioDrag;
            const auto& clip = project.tracks().at(handle.lane).clips.at(handle.index);
            const int delta = frameAtX(event->position().x()) - frameAtX(handle.origin.x());
            handle.value = handle.kind == 2 ? qBound(0, handle.initial + qRound((handle.origin.y() - event->position().y()) * 8), 200)
                : qBound(0, handle.initial + (handle.kind == 0 ? delta : -delta), clip.length());
            update();
            return;
        }
        if (!event->buttons().testFlag(Qt::LeftButton)) {
            const int lane = laneAt(event->position().y());
            const int clip = lane >= 0 ? clipAtPointer(project.tracks().at(lane), event->position().x()) : -1;
            if (clip >= 0 && event->position().x() >= headerWidth
                && edgeAt(project.tracks().at(lane).clips.at(clip), event->position().x()) != 0)
                setCursor(Qt::SizeHorCursor);
            else
                unsetCursor();
            return;
        }
        if (drag) {
            if (!drag->moving) {
                if ((event->position() - drag->origin).manhattanLength() < QApplication::startDragDistance())
                    return;
                drag->moving = true;
                if (dragStarted)
                    dragStarted();
            }
            updateDrop(event->position(), event->modifiers());
        } else if (scrubbing) {
            seekAt(frameAtX(event->position().x()));
        }
    }

    void mouseReleaseEvent(QMouseEvent* event) override
    {
        if (event->button() != Qt::LeftButton)
            return;
        scrubbing = false;
        if (audioDrag) {
            const auto done = *audioDrag;
            audioDrag.reset();
            update();
            if (done.value != done.initial && adjustAudioHandle)
                adjustAudioHandle(done.lane, done.index, done.kind, done.value);
            return;
        }
        if (!drag)
            return;

        if (drag->moving)
            updateDrop(event->position(), event->modifiers());
        const auto finished = *drag;
        drag.reset();
        update();
        if (!finished.moving)
            seekAt(frameAtX(finished.origin.x()));
        else if (finished.valid) {
            if (finished.trim != 0 && trimClip)
                trimClip(finished.source, finished.clip, finished.trim < 0, finished.start);
            else if (!finished.group.isEmpty() && dropGroup)
                dropGroup(finished.group, finished.target - finished.source, finished.frameDelta);
            else if (dropClip)
                dropClip(finished.source, finished.clip, finished.target, finished.start);
        }
    }

    void keyPressEvent(QKeyEvent* event) override
    {
        if (event->key() == Qt::Key_Escape && (drag || audioDrag)) {
            drag.reset();
            audioDrag.reset();
            update();
            return;
        }
        if (event->key() == Qt::Key_Space && event->modifiers() == Qt::NoModifier && togglePlayback) {
            if (!event->isAutoRepeat())
                togglePlayback();
            return;
        }
        if (seekTo && project.frameCount() > 0 && (event->key() == Qt::Key_Left || event->key() == Qt::Key_Right)) {
            seekTo(playhead + (event->key() == Qt::Key_Left ? -1 : 1));
            return;
        }
        QWidget::keyPressEvent(event);
    }

private:
    struct AudioDrag { int lane; int index; int kind; QPointF origin; int initial; int value; };

    std::array<QPoint, 3> audioKnobs(const TimelineProject::Clip& clip, int lane, int visible) const
    {
        int in = clip.fadeIn, out = clip.fadeOut, gain = clip.volume;
        if (audioDrag && audioDrag->lane == lane && audioDrag->index == selectedClip) {
            std::array<int*, 3> fields{&in, &out, &gain};
            *fields[audioDrag->kind] = audioDrag->value;
        }
        const int x = xForFrame(clip.startFrame, visible);
        const int end = xForFrame(clip.endFrame(), visible);
        const int y = rulerHeight + rows.indexOf(lane) * rowHeight + 3;
        return {QPoint(qBound(x + 6, xForFrame(clip.startFrame + in, visible), end - 6), y + 7),
                QPoint(qBound(x + 6, xForFrame(clip.endFrame() - out, visible), end - 6), y + 7),
                QPoint(x + (end - x) / 2, y + qBound(11, 25 - (gain - 100) / 8, 36))};
    }

    struct Drag
    {
        QPointF origin;
        int source;
        int clip;
        int offset;
        int trim = 0;
        bool moving = false;
        int target = -1;
        int start = 0;
        bool valid = false;
        int guide = -1;
        int frameDelta = 0;
        QList<TimelineProject::ClipLocation> group;
        QList<int> groupEdges;
        QList<int> snapEdges;
    };

    int edgeAt(const TimelineProject::Clip& clip, qreal x) const
    {
        const int left = xForZoom(clip.startFrame);
        const int right = xForZoom(clip.endFrame());
        if (right - left < 16 || x < left - 2 || x > right + 2)
            return 0;
        if (x - left <= 5)
            return -1;
        return right - x <= 5 ? 1 : 0;
    }

    int clipAtPointer(const TimelineProject::Track& lane, qreal x) const
    {
        if (x < headerWidth)
            return -1;
        const int frame = frameAtX(x);
        const int selected = lane.clipAt(frame);
        const int previous = lane.clipAt(qMax(0, frame - 1));
        // Frame rounding can pick the next clip even on the visible left side of a cut.
        // Let the drawn trim handle win when the pointer is still on that side.
        if (previous >= 0 && previous != selected) {
            const auto& clip = lane.clips.at(previous);
            if (edgeAt(clip, x) == 1 && (selected < 0 || x < xForZoom(clip.endFrame())))
                return previous;
        }
        return selected;
    }

    void drawWaveform(QPainter& painter, const QRect& box, const TimelineProject::Clip& clip, const QRect& dirty) const
    {
        if (!clip.hasAudio() || box.width() < 9)
            return;
        const auto wave = waveforms.constFind(clip.sourcePath);
        if (wave == waveforms.cend() || wave->isEmpty())
            return;
        painter.setPen(QColor(141, 208, 192, 125));
        const int baseline = box.bottom() - 7;
        // Keep the stroke grid tied to the clip while visiting only the columns being repainted.
        const int first = qMax(3, dirty.left() - box.left());
        const int last = qMin(box.width() - 4, dirty.right() - box.left());
        for (int x = first | 1; x <= last; x += 2) {
            const double at = clip.inFrame + clip.length() * (x / static_cast<double>(box.width()));
            const int bin = qMin(static_cast<int>(wave->size()) - 1, static_cast<int>(at * wave->size() / clip.sourceLength));
            const int size = qRound(std::sqrt(qBound(0.0f, wave->at(bin), 1.0f)) * 7);
            painter.drawLine(box.left() + x, baseline - size, box.left() + x, baseline + size);
        }
    }

    void seekAt(int frame)
    {
        const int length = project.frameCount();
        if (seekTo && length > 0)
            seekTo(qMin(length - 1, frame));
    }

    int laneAt(qreal y) const
    {
        if (y < rulerHeight || y >= height())
            return -1;
        return rows.at((static_cast<int>(y) - rulerHeight) / rowHeight);
    }

    int visibleFrames() const
    {
        // Leave visible space beyond the last edit so a clip can be moved later in time.
        const qint64 duration = project.frameCount();
        const int twoSeconds = project.format().frameAtSeconds(2.0, std::numeric_limits<int>::max());
        const qint64 padded = duration + qMax<qint64>(twoSeconds, duration / 4);
        return static_cast<int>(qMin<qint64>(std::numeric_limits<int>::max(), padded * 100 / qMin(100, zoom)));
    }

    int frameAtX(qreal x) const
    {
        const qreal fraction = qBound(0.0, (x - headerWidth) / laneWidth(), 1.0);
        return static_cast<int>(std::round(fraction * visibleFrames()));
    }

    int xForFrame(int frame, int length) const
    {
        return headerWidth + static_cast<int>(static_cast<qint64>(frame) * laneWidth() / length);
    }

    int laneWidth() const { return qMax(1, width() - headerWidth - 1); }

    void prepareGroupSnapping(Drag& move) const
    {
        const QSet<TimelineProject::ClipLocation> members(move.group.cbegin(), move.group.cend());
        move.snapEdges = {0, playhead};
        for (int lane = 0; lane < project.tracks().size(); ++lane) {
            const auto& clips = project.tracks().at(lane).clips;
            for (int i = 0; i < clips.size(); ++i) {
                const auto& clip = clips.at(i);
                auto& edges = members.contains({lane, i}) ? move.groupEdges : move.snapEdges;
                edges.append(clip.startFrame);
                edges.append(clip.endFrame());
            }
        }
        for (auto* edges : {&move.snapEdges, &move.groupEdges}) {
            std::sort(edges->begin(), edges->end());
            edges->erase(std::unique(edges->begin(), edges->end()), edges->end());
        }
    }

    void updateGroupDrop(Drag& move, int frame, int anchor, bool snap)
    {
        constexpr int maximumFrame = std::numeric_limits<int>::max();
        const int delta = static_cast<int>(std::clamp<qint64>(static_cast<qint64>(frame) - move.offset - anchor,
                                                              -maximumFrame, maximumFrame));
        move.frameDelta = delta;
        move.guide = -1;
        move.valid = false;
        if (move.target < 0)
            return;
        const int laneDelta = move.target - move.source;
        move.valid = project.canMoveGroup(move.group, laneDelta, delta);
        if (!snap)
            return;

        const qreal pixelsPerFrame = static_cast<qreal>(laneWidth()) / visibleFrames();
        qint64 best = static_cast<qint64>(std::ceil(8.0 / pixelsPerFrame));
        for (const int edge : move.groupEdges) {
            const qint64 translated = static_cast<qint64>(edge) + delta;
            auto next = std::lower_bound(move.snapEdges.cbegin(), move.snapEdges.cend(), translated - best);
            for (; next != move.snapEdges.cend() && *next < translated + best; ++next) {
                const qint64 distance = std::abs(*next - translated);
                if (distance < best && distance * pixelsPerFrame < 8.0
                    && project.canMoveGroup(move.group, laneDelta, *next - edge)) {
                    best = distance;
                    move.frameDelta = *next - edge;
                    move.guide = *next;
                    move.valid = true;
                    if (best == 0)
                        return;
                }
            }
        }
    }

    void updateDrop(const QPointF& position, Qt::KeyboardModifiers modifiers)
    {
        auto& move = *drag;
        const auto& clip = project.tracks().at(move.source).clips.at(move.clip);
        if (!move.group.isEmpty()) {
            move.target = laneAt(position.y());
            updateGroupDrop(move, frameAtX(position.x()), clip.startFrame, !modifiers.testFlag(Qt::ShiftModifier));
            update();
            return;
        }
        const int length = clip.length();
        if (move.trim != 0) {
            move.start = static_cast<int>(std::clamp<qint64>(static_cast<qint64>(frameAtX(position.x())) - move.offset,
                                                              0, std::numeric_limits<int>::max()));
            move.target = move.source;
            TimelineProject draft = project;
            move.valid = draft.trimEdge(move.source, move.clip, move.trim < 0, move.start, ripple, linked, syncRipple);
            update();
            return;
        }
        const int wanted = qBound(0, frameAtX(position.x()) - move.offset, std::numeric_limits<int>::max() - length);
        move.target = laneAt(position.y());
        move.start = wanted;
        move.guide = -1;
        move.valid = project.canMove(move.source, move.clip, move.target, wanted, linked);
        if (move.target < 0 || modifiers.testFlag(Qt::ShiftModifier)) {
            update();
            return;
        }

        // Snap either edge within eight screen pixels. Check placement before accepting a guide
        // so snapping never overwrites a clip. Distances are compared against the raw mouse position.
        qreal best = 8.0;
        const qreal pixelsPerFrame = static_cast<qreal>(laneWidth()) / visibleFrames();
        const auto consider = [&](int edge) {
            for (const int start : {edge, edge - length}) {
                const qreal distance = qAbs(static_cast<qint64>(wanted) - start) * pixelsPerFrame;
                if (distance < best && project.canMove(move.source, move.clip, move.target, start, linked)) {
                    best = distance;
                    move.start = start;
                    move.guide = edge;
                    move.valid = true;
                }
            }
        };
        consider(0);
        consider(playhead);
        const auto& tracks = project.tracks();
        for (int lane = 0; lane < tracks.size(); ++lane) {
            const auto& clips = tracks.at(lane).clips;
            for (int index = 0; index < clips.size(); ++index) {
                if (lane != move.source || index != move.clip) {
                    consider(clips.at(index).startFrame);
                    consider(clips.at(index).endFrame());
                }
            }
        }
        update();
    }

    static constexpr int rulerHeight = 24;
    static constexpr int rowHeight = 46;
    static constexpr int headerWidth = 52;
    const TimelineProject& project;
    QList<int> rows;
    int zoom = 100;
    int wheelRemainder = 0;
    std::optional<Drag> drag;
    std::optional<AudioDrag> audioDrag;
    bool scrubbing = false;
};

class TimelineScrollArea final : public QScrollArea
{
public:
    using QScrollArea::QScrollArea;
    std::function<void()> resized;

protected:
    void resizeEvent(QResizeEvent* event) override
    {
        QScrollArea::resizeEvent(event);
        if (resized)
            resized();
    }
};

// Store selection with each model snapshot so undo can restore a clip moved to another lane.
struct TimelineState
{
    TimelineProject project;
    int activeTrack;
    int selectedClip;
    QList<TimelineProject::ClipLocation> group;
};

std::optional<TimelineProject::Format> chooseTimelineFormat(QWidget& parent)
{
    QDialog dialog(&parent);
    dialog.setObjectName(QStringLiteral("timelineSettings"));
    dialog.setWindowTitle(QObject::tr("New Project"));
    QFormLayout form(&dialog);
    QCheckBox match(QObject::tr("Match the first video clip"), &dialog);
    match.setChecked(true);
    QComboBox presets(&dialog);
    const QList<QSize> dimensions{{1920, 1080}, {3840, 2160}, {1080, 1920}, {1080, 1080}, {1280, 720}};
    presets.addItems({QObject::tr("1080p landscape"), QObject::tr("4K landscape"), QObject::tr("1080p portrait"),
                      QObject::tr("1080 square"), QObject::tr("720p landscape"), QObject::tr("Custom")});
    QSpinBox width(&dialog), height(&dialog);
    for (auto* field : {&width, &height}) {
        field->setRange(16, 8192);
        field->setSingleStep(2);
    }
    width.setValue(1920);
    height.setValue(1080);
    QComboBox rates(&dialog);
    const QList<QPair<int, int>> frameRates{{24000, 1001}, {24, 1}, {25, 1}, {30000, 1001}, {30, 1}, {50, 1}, {60000, 1001}, {60, 1}};
    for (const auto& rate : frameRates)
        rates.addItem(QString::number(static_cast<double>(rate.first) / rate.second, 'f', rate.second == 1 ? 0 : 3));
    rates.setCurrentIndex(2);
    QComboBox scaling(&dialog);
    scaling.addItems({QObject::tr("Fit inside canvas"), QObject::tr("Fill canvas (center crop)")});
    QLabel error(&dialog);
    QDialogButtonBox buttons(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    form.addRow(&match);
    form.addRow(QObject::tr("Canvas preset"), &presets);
    form.addRow(QObject::tr("Width"), &width);
    form.addRow(QObject::tr("Height"), &height);
    form.addRow(QObject::tr("Frame rate"), &rates);
    form.addRow(QObject::tr("Mixed footage"), &scaling);
    form.addRow(&error);
    form.addRow(&buttons);
    const auto refresh = [&] {
        const bool manual = !match.isChecked();
        presets.setEnabled(manual);
        rates.setEnabled(manual);
        const bool custom = manual && presets.currentIndex() == dimensions.size();
        width.setEnabled(custom);
        height.setEnabled(custom);
        if (presets.currentIndex() < dimensions.size()) {
            const auto size = dimensions.at(presets.currentIndex());
            width.setValue(size.width());
            height.setValue(size.height());
        }
    };
    QObject::connect(&match, &QCheckBox::toggled, &dialog, refresh);
    QObject::connect(&presets, &QComboBox::currentIndexChanged, &dialog, refresh);
    QObject::connect(&buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        if (width.value() % 2 || height.value() % 2)
            error.setText(QObject::tr("Enter even canvas dimensions."));
        else
            dialog.accept();
    });
    QObject::connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    refresh();
    if (dialog.exec() != QDialog::Accepted)
        return std::nullopt;
    TimelineProject::Format format;
    format.width = width.value();
    format.height = height.value();
    format.rateNumerator = frameRates.at(rates.currentIndex()).first;
    format.rateDenominator = frameRates.at(rates.currentIndex()).second;
    format.matchClip = match.isChecked();
    format.scaling = scaling.currentIndex() == 0 ? TimelineProject::Scaling::Fit : TimelineProject::Scaling::Fill;
    return format;
}

class TimelineEdit final : public QUndoCommand
{
public:
    TimelineEdit(const QString& description, TimelineState before, TimelineState after,
                 std::function<void(const TimelineState&)> change)
        : QUndoCommand(description), previous(std::move(before)), next(std::move(after)), apply(std::move(change))
    {}

    void undo() override { apply(previous); }
    void redo() override { apply(next); }

private:
    TimelineState previous;
    TimelineState next;
    std::function<void(const TimelineState&)> apply;
};

} // namespace

class TimelineWorkspace::Session
{
public:
    explicit Session(TimelineWorkspace& widget, const QString& startupProject) : page(widget)
    {
        // The monitor fills the available space. The timeline scrolls vertically if tracks accumulate.
        auto* layout = new QVBoxLayout(&page);
        page.setObjectName(QStringLiteral("editorWorkspace"));
        page.setAttribute(Qt::WA_StyledBackground);
        page.setStyleSheet(QStringLiteral(
            "QWidget#editorWorkspace { background: #10161f; color: #dce5ef; }"
            "QWidget#editorWorkspace > QLabel, QWidget#timelineTools QLabel, QWidget#clipInspector QLabel { color: #dce5ef; }"
            "QWidget#editorWorkspace QToolButton { color: #d6e2ef; background: #1d2735; border: 1px solid #293747;"
            " border-radius: 4px; padding: 3px 6px; min-height: 20px; }"
            "QWidget#editorWorkspace QToolButton:hover { background: #2b3d51; }"
            "QWidget#editorWorkspace QToolButton:checked { color: #b8eee2; background: #214842; border-color: #3b746a; }"
            "QWidget#timelineTools QComboBox, QWidget#clipInspector QComboBox, QWidget#clipInspector QAbstractSpinBox { background: #202c3b; color: #edf3fa;"
            " border: 1px solid #34465c; border-radius: 3px; padding: 2px 6px; min-height: 18px; }"
            "QWidget#clipInspector QCheckBox { color: #dce5ef; }"
            "QWidget#editorWorkspace QSplitter::handle { background: #253244; }"));
        monitorRow = new QSplitter(Qt::Horizontal, &page);
        monitor = new Preview(monitorRow);
        monitor->setMinimumHeight(120);
        monitorRow->addWidget(monitor);
        inspector = new TimelineInspector(monitorRow);
        monitorRow->addWidget(inspector);
        monitorRow->setStretchFactor(0, 1);
        monitorRow->setChildrenCollapsible(false);
        inspector->hide();
        layout->addWidget(monitorRow, 1);

        status = new QLabel(&page);
        status->setWordWrap(true);
        layout->addWidget(status);
        trackScroll = new TimelineScrollArea(&page);
        trackScroll->setWidgetResizable(true);
        track = new TrackView(project, trackScroll);
        trackScroll->setWidget(track);
        trackScroll->setFixedHeight(track->height() + 2 * trackScroll->frameWidth());
        layout->addWidget(trackScroll);

        auto* tools = new QWidget(&page);
        tools->setObjectName(QStringLiteral("timelineTools"));
        tools->setAttribute(Qt::WA_StyledBackground);
        tools->setStyleSheet(QStringLiteral(
            "QWidget#timelineTools { background: #181f29; border-radius: 6px; }"
            "QPushButton { background: transparent; border: 1px solid transparent; border-radius: 5px; }"
            "QPushButton:hover { background: #344458; }"
            "QPushButton:pressed { background: #465b74; }"
            "QPushButton:focus { border-color: #8bb9ff; }"));
        auto* toolRow = new QHBoxLayout(tools);
        toolRow->setContentsMargins(4, 2, 4, 2);
        toolRow->setSpacing(2);
        auto* editing = new QHBoxLayout;
        editing->setContentsMargins(2, 0, 2, 0);
        editing->setSpacing(5);
        layout->addLayout(editing);
        layout->addWidget(tools);
        auto addButton = [this, tools, toolRow](const QString& title, const QString& icon, auto action) {
            auto* button = new QPushButton(tools);
            button->setFixedSize(32, 32);
            button->setIconSize(QSize(19, 19));
            setButtonIcon(button, title, icon);
            toolRow->addWidget(button);
            QObject::connect(button, &QPushButton::clicked, &page, action);
            return button;
        };
        auto* import = addButton(page.tr("Import"), QStringLiteral("open"), [this] { importClips(); });
        setButtonIcon(import, page.tr("Import"), QStringLiteral("open"), page.tr("Ctrl+I"));
        const auto togglePlayback = [this] {
            if (play->isEnabled())
                playing ? pause() : start();
        };
        play = addButton(page.tr("Play"), QStringLiteral("play"), togglePlayback);
        updatePlayButton();
        toolRow->addSpacing(4);
        addButton(page.tr("Trim"), QStringLiteral("trim"), [this] { trim(); });
        auto* split = addButton(page.tr("Split"), QStringLiteral("split"), [this] { cut(); });
        setButtonIcon(split, page.tr("Split"), QStringLiteral("split"), page.tr("C"));
        auto* remove = addButton(page.tr("Delete"), QStringLiteral("delete"), [this] { removeClip(); });
        setButtonIcon(remove, page.tr("Delete"), QStringLiteral("delete"), page.tr("Delete"));
        detach = addButton(page.tr("Detach Audio"), QStringLiteral("volume"), [this] {
            detachAudio();
        });
        auto* undoButton = addButton(page.tr("Undo"), QStringLiteral("back"), [this] { undo.undo(); });
        auto* redoButton = addButton(page.tr("Redo"), QStringLiteral("forward"), [this] { undo.redo(); });
        undoButton->setEnabled(false);
        redoButton->setEnabled(false);
        QObject::connect(&undo, &QUndoStack::canUndoChanged, undoButton, &QWidget::setEnabled);
        QObject::connect(&undo, &QUndoStack::canRedoChanged, redoButton, &QWidget::setEnabled);
        setButtonIcon(undoButton, page.tr("Undo"), QStringLiteral("back"), page.tr("Ctrl+Z"));
        setButtonIcon(redoButton, page.tr("Redo"), QStringLiteral("forward"), page.tr("Ctrl+Shift+Z"));
        auto* trackButton = new QToolButton(tools);
        trackButton->setText(page.tr("Add Track"));
        QObject::connect(trackButton, &QToolButton::clicked, &page, [this] { addTrack(); });
        editing->addWidget(trackButton);
        auto* titleButton = new QToolButton(tools);
        titleButton->setText(page.tr("Title"));
        QObject::connect(titleButton, &QToolButton::clicked, &page, [this] { addTitle(); });
        editing->addWidget(titleButton);
        const auto addToggle = [&](const QString& label, const QString& tip, bool& setting) {
            auto* control = new QToolButton(tools);
            control->setText(label);
            control->setToolTip(tip);
            control->setCheckable(true);
            control->setChecked(setting);
            QObject::connect(control, &QToolButton::toggled, &page, [this, &setting](bool checked) {
                setting = checked;
                track->update();
            });
            editing->addWidget(control);
        };
        addToggle(page.tr("Ripple"), page.tr("Shift later clips on this track when trimming or deleting"), track->ripple);
        addToggle(page.tr("Sync"), page.tr("With Ripple on, also shift later clips on unlocked tracks"), track->syncRipple);
        addToggle(page.tr("Link A/V"), page.tr("Edit detached audio and video together"), track->linked);
        auto* rangeButton = new QToolButton(tools);
        rangeButton->setText(page.tr("Range"));
        rangeButton->setPopupMode(QToolButton::InstantPopup);
        auto* rangeMenu = new QMenu(rangeButton);
        rangeButton->setMenu(rangeMenu);
        rangeMenu->addAction(page.tr("Set In (I)"), &page, [this] { markRange(true); });
        rangeMenu->addAction(page.tr("Set Out (O)"), &page, [this] { markRange(false); });
        rangeMenu->addAction(page.tr("Clear Range"), &page, [this] { changeRange({}); });
        loopAction = rangeMenu->addAction(page.tr("Loop Marked Range"));
        loopAction->setCheckable(true);
        loopAction->setEnabled(false);
        editing->addWidget(rangeButton);
        auto* more = new QToolButton(tools);
        more->setText(page.tr("More"));
        more->setPopupMode(QToolButton::InstantPopup);
        auto* commands = new QMenu(more);
        more->setMenu(commands);
        commands->addAction(page.tr("Copy (Ctrl+C)"), &page, [this] { copyClips(); });
        commands->addAction(page.tr("Paste at Playhead (Ctrl+V)"), &page, [this] { pasteClips(); });
        commands->addAction(page.tr("Duplicate (Ctrl+D)"), &page, [this] { duplicateClips(); });
        commands->addSeparator();
        commands->addAction(page.tr("Add or Rename Marker (M)"), &page, [this] { editMarker(); });
        commands->addAction(page.tr("Jump to Marker…"), &page, [this] { jumpMarker(); });
        commands->addAction(page.tr("Remove Marker at Playhead"), &page, [this] {
            change(page.tr("Remove marker"), [this](TimelineState& edited) { return edited.project.removeMarker(track->playhead); });
        });
        commands->addSeparator();
        commands->addAction(page.tr("Add Caption…"), &page, [this] { addCaption(); });
        commands->addAction(page.tr("Import SRT…"), &page, [this] { importCaptions(); });
        commands->addAction(page.tr("Save SRT…"), &page, [this] { saveCaptions(); });
        commands->addAction(page.tr("Export Current Frame as PNG…"), &page, [this] { exportFrame(); });
        auto* framing = commands->addMenu(page.tr("Framing Guides"));
        auto* guides = new QActionGroup(framing);
        const QList<QPair<QString, qreal>> aspectChoices{{page.tr("Off"), 0}, {QStringLiteral("16:9"), 16.0 / 9},
            {QStringLiteral("9:16"), 9.0 / 16}, {QStringLiteral("1:1"), 1.0}};
        for (const auto& entry : aspectChoices) {
            auto* action = framing->addAction(entry.first);
            guides->addAction(action);
            action->setCheckable(true);
            action->setChecked(entry.second == 0);
            QObject::connect(action, &QAction::triggered, &page, [this, ratio = entry.second] {
                monitor->guideAspect = ratio;
                monitor->update();
            });
        }
        framing->addSeparator();
        framing->addAction(page.tr("Set Canvas to Guide (Center Crop)"), &page, [this] {
            const double ratio = monitor->guideAspect;
            if (ratio <= 0) {
                status->setText(page.tr("Choose a framing guide first."));
                return;
            }
            change(page.tr("Reframe project"), [ratio](TimelineState& edited) {
                auto format = edited.project.format();
                const int side = qMax(format.width, format.height);
                const auto even = [](double size) { return qMax(16, 2 * qRound(size / 2)); };
                format.width = even(ratio >= 1 ? side : side * ratio);
                format.height = even(ratio >= 1 ? side / ratio : side);
                format.sampleAspectNumerator = format.sampleAspectDenominator = 1;
                format.matchClip = false;
                format.scaling = TimelineProject::Scaling::Fill;
                edited.project.setFormat(format);
                return true;
            });
        });
        auto* performance = commands->addMenu(page.tr("Preview Performance"));
        performance->addAction(page.tr("Create Proxy for Selected Clip"), &page, [this] { createProxy(); });
        proxyAction = performance->addAction(page.tr("Use Available Proxies"));
        proxyAction->setCheckable(true);
        QObject::connect(proxyAction, &QAction::toggled, &page, [this](bool) { reloadPreview(); });
        auto* thumbnails = performance->addAction(page.tr("Timeline Thumbnails"));
        thumbnails->setCheckable(true);
        QObject::connect(thumbnails, &QAction::toggled, &page, [this](bool enabled) {
            track->showThumbnails = enabled;
            track->update();
            queueThumbnail();
        });
        performance->addAction(page.tr("Locate FFmpeg…"), &page, [this] { locateFfmpeg(); });
        recordingAction = commands->addAction(page.tr("Record Voiceover…"), &page, [this] { toggleVoiceover(); });
        commands->addSeparator();
        commands->addAction(page.tr("Master Limiter"), &page, [this] {
            change(page.tr("Toggle limiter"), [](TimelineState& edited) { return edited.project.setMasterLimiter(!edited.project.masterLimiter()); });
        })->setCheckable(true);
        QObject::connect(commands, &QMenu::aboutToShow, &page, [this, commands] {
            if (!commands->actions().isEmpty())
                commands->actions().last()->setChecked(project.masterLimiter());
        });
        editing->addWidget(more);
        editing->addStretch();
        inspectorButton = addButton(page.tr("Inspector"), QStringLiteral("inspector"), [this] {
            showInspector(inspectorButton->isChecked());
        });
        inspectorButton->setCheckable(true);
        inspectorButton->setToolTip(page.tr("Show or hide clip inspector (F4)"));
        trackButton->setIcon(QIcon(QStringLiteral(":/icons/add-track.svg")));
        titleButton->setIcon(QIcon(QStringLiteral(":/icons/title.svg")));
        trackButton->setToolTip(page.tr("Add a new track"));
        titleButton->setToolTip(page.tr("Add a title at the playhead"));
        toolRow->addStretch();
        auto* meterBox = new QWidget(tools);
        auto* levels = new QVBoxLayout(meterBox);
        levels->setContentsMargins(0, 0, 0, 0);
        levels->setSpacing(2);
        for (int channel = 0; channel < 2; ++channel) {
            auto* meter = new QProgressBar(meterBox);
            meter->setRange(0, 60);
            meter->setValue(0);
            meter->setTextVisible(false);
            meter->setFixedSize(64, 8);
            meter->setAccessibleName(channel == 0 ? page.tr("Master left peak") : page.tr("Master right peak"));
            meter->setToolTip(meter->accessibleName());
            meters[channel] = meter;
            levels->addWidget(meter);
        }
        toolRow->addWidget(meterBox, 0, Qt::AlignVCenter);
        zoomSlider = new QSlider(Qt::Horizontal, tools);
        zoomSlider->setRange(25, 400);
        zoomSlider->setValue(100);
        zoomSlider->setFixedWidth(90);
        zoomSlider->setAccessibleName(page.tr("Timeline zoom"));
        zoomSlider->setToolTip(page.tr("Timeline zoom (Shift+Plus, Shift+Minus, or Shift+mouse wheel)"));
        toolRow->addWidget(zoomSlider);
        zoomLabel = new QLabel(page.tr("100%"), tools);
        zoomLabel->setMinimumWidth(38);
        toolRow->addWidget(zoomLabel);
        QObject::connect(zoomSlider, &QSlider::valueChanged, &page, [this] {
            updateZoom();
            updateTimelineHeight();
        });
        trackScroll->resized = [this] { updateZoom(); };
        QObject::connect(trackScroll->verticalScrollBar(), &QScrollBar::rangeChanged, &page, [this] { updateZoom(); });
        previewQuality = new QComboBox(tools);
        previewQuality->setObjectName(QStringLiteral("playbackQuality"));
        previewQuality->setAccessibleName(page.tr("Playback quality"));
        previewQuality->setToolTip(page.tr("Playback resolution. Scrubbing and export always use full resolution."));
        previewQuality->addItem(page.tr("Full"), 1);
        previewQuality->addItem(page.tr("Half"), 2);
        previewQuality->addItem(page.tr("Quarter"), 4);
        toolRow->addWidget(previewQuality);
        QObject::connect(previewQuality, &QComboBox::currentIndexChanged, &page, [this] {
            if (playing) {
                pause();
                start();
            }
        });
        exportButton = addButton(page.tr("Export"), QStringLiteral("export"), [this] {
            if (exportThread)
                exportThread->requestInterruption();
            else
                exportFile();
        });
        // Use the same handlers for toolbar clicks and shortcuts, scoped to this workspace.
        const auto addShortcut = [this](const QKeySequence& key, auto action) {
            auto* shortcut = new QShortcut(key, &page);
            shortcut->setContext(Qt::WidgetWithChildrenShortcut);
            shortcut->setAutoRepeat(false);
            QObject::connect(shortcut, &QShortcut::activated, &page, action);
        };
        addShortcut(QKeySequence(Qt::Key_Space), togglePlayback);
        addShortcut(QKeySequence(Qt::Key_C), [split] { split->click(); });
        addShortcut(QKeySequence(Qt::Key_Delete), [remove] { remove->click(); });
        addShortcut(QKeySequence(Qt::Key_I), [this] { markRange(true); });
        addShortcut(QKeySequence(Qt::Key_O), [this] { markRange(false); });
        addShortcut(QKeySequence(Qt::Key_F4), [this] { inspectorButton->click(); });
        addShortcut(QKeySequence(Qt::CTRL | Qt::Key_C), [this] { if (track->hasFocus()) copyClips(); });
        addShortcut(QKeySequence(Qt::CTRL | Qt::Key_V), [this] { if (track->hasFocus()) pasteClips(); });
        addShortcut(QKeySequence(Qt::CTRL | Qt::Key_D), [this] { if (track->hasFocus()) duplicateClips(); });
        addShortcut(QKeySequence(Qt::Key_M), [this] { if (track->hasFocus()) editMarker(); });
        addShortcut(QKeySequence(Qt::SHIFT | Qt::Key_Left), [this] { jumpCut(-1); });
        addShortcut(QKeySequence(Qt::SHIFT | Qt::Key_Right), [this] { jumpCut(1); });
        addShortcut(QKeySequence(Qt::CTRL | Qt::Key_Z), [undoButton] { undoButton->click(); });
        addShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Z), [redoButton] { redoButton->click(); });
        const auto addZoomShortcuts = [this](const QList<QKeySequence>& keys, int direction) {
            // Layouts report the shifted key as Plus/Underscore, or as Shift with Equal/Minus.
            auto* shortcut = new QShortcut(&page);
            shortcut->setKeys(keys);
            shortcut->setContext(Qt::WidgetWithChildrenShortcut);
            QObject::connect(shortcut, &QShortcut::activated, &page, [this, direction] { stepZoom(direction); });
        };
        addZoomShortcuts({QKeySequence(Qt::Key_Plus), QKeySequence(Qt::SHIFT | Qt::Key_Plus),
                          QKeySequence(Qt::SHIFT | Qt::Key_Equal)}, 1);
        addZoomShortcuts({QKeySequence(Qt::Key_Underscore), QKeySequence(Qt::SHIFT | Qt::Key_Underscore),
                          QKeySequence(Qt::SHIFT | Qt::Key_Minus)}, -1);
        track->togglePlayback = togglePlayback;
        track->seekTo = [this](int frame) { pause(); seek(frame); };
        track->selectionChanged = [this] { updateDetachButton(); updateImageControls(); refreshInspector(); };
        track->dragStarted = [this] { pause(); };
        track->dropClip = [this](int from, int index, int target, int start) { moveClip(from, index, target, start); };
        track->dropGroup = [this](const QList<TimelineProject::ClipLocation>& members, int tracks, int frames) {
            moveClips(members, tracks, frames);
        };
        track->trimClip = [this](int lane, int clip, bool left, int position) {
            change(page.tr("Trim edge"), [&](TimelineState& edited) {
                return edited.project.trimEdge(lane, clip, left, position, track->ripple, track->linked, track->syncRipple);
            });
        };
        track->adjustAudioHandle = [this](int lane, int index, int kind, int value) {
            const auto item = project.tracks().at(lane).clips.at(index);
            applyClipAudio(kind == 2 ? value : item.volume, kind == 0 ? value : item.fadeIn,
                           kind == 1 ? value : item.fadeOut);
        };
        track->openTrackMenu = [this](int lane, const QPoint& at) { trackMenu(lane, at); };
        track->openGapMenu = [this](int lane, int frame, const QPoint& at) {
            QMenu menu(&page);
            menu.addAction(page.tr("Delete Gap"), &page, [&, lane, frame] {
                change(page.tr("Delete gap"), [&](TimelineState& edited) { return edited.project.closeGap(lane, frame, track->syncRipple); });
            });
            menu.exec(at);
        };
        track->dropFiles = [this](const QStringList& paths, int frame) { importPaths(paths, frame); };
        track->toggleTrackAudio = [this](int lane, bool solo) {
            change(solo ? page.tr("Toggle solo") : page.tr("Toggle mute"), [&](TimelineState& edited) {
                return edited.project.toggleTrackAudio(lane, solo);
            });
        };
        track->openClipMenu = [this](const QPoint& point) { clipMenu(point); };
        track->wheelZoom = [this](int steps, int x) { stepZoom(steps, x); };
        monitor->previewTransform = [this](const ImageTransform& transform) {
            ImageDraft draft{track->activeTrack, track->selectedClip, transform};
            presentFrame(&draft);
        };
        monitor->commitTransform = [this](const ImageTransform& transform) {
            change(page.tr("Transform image"), [&](TimelineState& edited) {
                const int duration = activeTrack().clips.at(track->selectedClip).length();
                return edited.project.setImageTransform(edited.activeTrack, edited.selectedClip, transform, duration);
            });
        };
        monitor->cancelTransform = [this] { presentFrame(); };
        monitor->selectAt = [this](const QPointF& point, const QSizeF& canvas) { selectImageAt(point, canvas); };
        inspector->seek = [this](int frame) { pause(); seek(frame); };
        inspector->applyEffects = [this](const TimelineLook::Effects& effects) {
            change(page.tr("Adjust clip effects"), [&](TimelineState& edited) {
                return edited.project.setEffects(edited.activeTrack, edited.selectedClip, effects);
            });
        };
        inspector->applyAudio = [this](int gain, int in, int out) { applyClipAudio(gain, in, out); };
        inspector->editTransform = [this] {
            const auto* clip = selectedItem();
            if (clip && clip->isOverlay()) editImage();
            else if (clip && clip->hasVideo()) editVideo();
        };
        inspector->editText = [this] { if (selectedItem()) editTitle(); };
        inspector->applyTitlePreset = [this](int preset) { applyTitlePreset(preset); };

        if (!runtime.loaded) {
            page.setEnabled(false);
            status->setText(page.tr("The MLT runtime could not be loaded."));
        }
        updateButtons();

        autosaveTimer.setSingleShot(true);
        autosaveTimer.setInterval(3000);
        QObject::connect(&autosaveTimer, &QTimer::timeout, &page, [this] { writeAutosave(); });
        QObject::connect(&undo, &QUndoStack::cleanChanged, &page, [this] { projectChanged(); });
        QObject::connect(&undo, &QUndoStack::indexChanged, &page, [this] { projectChanged(); });
        initializeRecovery();
        if (qEnvironmentVariableIsEmpty("VIDEO_EDITOR_FFMPEG_DIR")) {
            const auto directory = localSettings().value(QStringLiteral("ffmpegDirectory")).toString();
            if (!directory.isEmpty())
                qputenv("VIDEO_EDITOR_FFMPEG_DIR", directory.toUtf8());
        }
        QTimer::singleShot(0, &page, [this, startupProject] {
            updateProjectTitle();
            if (!runtime.loaded)
                return;
            if (!startupProject.isEmpty()) {
                openProjectPath(startupProject);
                return;
            }
            if (undo.isClean() && !recoveryCandidates().isEmpty()
                && QMessageBox::question(&page, page.tr("Recover Project"), page.tr("Recover the latest autosaved project?"))
                    == QMessageBox::Yes) {
                recoverAutosave(false);
            }
        });
    }

    ~Session()
    {
        trackScroll->resized = {};
        autosaveTimer.stop();
        QObject::disconnect(&undo, nullptr, &page, nullptr);
        // Join both consumers before the factory and Qt widgets are destroyed.
        pause();
        if (waveThread) {
            waveThread->requestInterruption();
            waveThread->wait();
            delete waveThread;
        }
        if (exportThread) {
            exportThread->requestInterruption();
            exportThread->wait();
            delete exportThread;
        }
        for (auto* worker : {proxyThread, thumbnailThread}) {
            if (worker) {
                worker->requestInterruption();
                worker->wait();
                delete worker;
            }
        }
        playback.reset();
        sequence.reset();
    }

    void pause()
    {
        if (!playing)
            return;
        playback->stop();
        // Queued frames from the old playback session may still be waiting on the Qt event loop.
        ++generation;
        playing = false;
        for (auto* meter : meters)
            meter->setValue(0);
        updatePlayButton();
        updateImageControls();
        refreshInspector();
    }

    void importMedia() { importClips(); }

    void newProject()
    {
        pause();
        const auto format = chooseTimelineFormat(page);
        if (!format || !confirmProjectChange())
            return;
        TimelineProject created;
        created.setFormat(*format);
        replaceProject(std::move(created), {});
        // A custom format is worth saving even before media is added.
        if (!format->matchClip || format->scaling != TimelineProject::Scaling::Fit)
            undo.resetClean();
    }

    void openProject()
    {
        pause();
        const QString path = QFileDialog::getOpenFileName(&page, page.tr("Open Project"), projectPath, projectFilter());
        openProjectPath(path);
    }

    void openProjectPath(const QString& path)
    {
        pause();
        if (path.isEmpty() || !confirmProjectChange())
            return;
        TimelineProject loaded;
        QString error;
        if (!TimelineProject::loadFile(path, loaded, error)) {
            QMessageBox::warning(&page, page.tr("Could Not Open Project"), error);
            return;
        }
        replaceProject(std::move(loaded), path);
        rememberRecent(path);
    }

    QStringList recentProjects() const
    {
        auto paths = localSettings().value(QStringLiteral("recentProjects")).toStringList();
        paths.removeIf([](const QString& path) { return !QFileInfo(path).isFile(); });
        return paths;
    }

    void rememberRecent(const QString& path)
    {
        auto paths = recentProjects();
        paths.removeAll(path);
        paths.prepend(path);
        while (paths.size() > 10)
            paths.removeLast();
        localSettings().setValue(QStringLiteral("recentProjects"), paths);
    }

    bool saveProject(bool choosePath = false)
    {
        QString path = projectPath;
        if (choosePath || path.isEmpty()) {
            pause();
            QFileDialog dialog(&page, page.tr("Save Project"), path, projectFilter());
            dialog.setAcceptMode(QFileDialog::AcceptSave);
            dialog.setDefaultSuffix(QStringLiteral("veproj"));
            if (dialog.exec() != QDialog::Accepted)
                return false;
            path = dialog.selectedFiles().first();
            if (!path.endsWith(QStringLiteral(".veproj"), Qt::CaseInsensitive)) {
                QMessageBox::warning(&page, page.tr("Could Not Save Project"), page.tr("Project names must end in .veproj."));
                return false;
            }
        } else if (QFileInfo(path).lastModified() != projectModifiedAt && QFileInfo::exists(path)) {
            if (QMessageBox::question(&page, page.tr("Project Changed on Disk"),
                    page.tr("Another program changed this project file. Overwrite it?"),
                    QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes) {
                return false;
            }
        }
        QString error;
        if (!project.saveFile(path, error)) {
            QMessageBox::warning(&page, page.tr("Could Not Save Project"), error);
            return false;
        }
        projectPath = path;
        projectModifiedAt = QFileInfo(path).lastModified();
        recoveredProject = false;
        undo.setClean();
        clearAutosave();
        updateProjectTitle();
        status->setText(page.tr("Saved project %1.").arg(QFileInfo(path).fileName()));
        rememberRecent(path);
        return true;
    }

    bool canCloseProject()
    {
        if (!confirmProjectChange())
            return false;
        clearAutosave();
        return true;
    }

    void archiveProject()
    {
        pause();
        if (voice.recording())
            stopVoiceover();
        const auto parent = projectPath.isEmpty() ? QDir::homePath() : QFileInfo(projectPath).absolutePath();
        QFileDialog dialog(&page, page.tr("Choose a New Archive Folder"), parent);
        dialog.setAcceptMode(QFileDialog::AcceptSave);
        dialog.setOption(QFileDialog::DontConfirmOverwrite);
        dialog.setLabelText(QFileDialog::FileName, page.tr("New folder name"));
        dialog.setLabelText(QFileDialog::Accept, page.tr("Archive"));
        dialog.selectFile(projectName() + QStringLiteral("-archive"));
        if (dialog.exec() != QDialog::Accepted)
            return;
        const auto path = dialog.selectedFiles().first();
        QProgressDialog progress(page.tr("Copying project media…"), page.tr("Cancel"), 0, 100, &page);
        progress.setWindowModality(Qt::WindowModal);
        progress.setMinimumDuration(0);
        progress.setAutoClose(false);
        progress.setValue(0);
        const TimelineProject snapshot = project;
        QString error;
        const bool ok = snapshot.archiveTo(path, error, [&](int percent) {
            if (progress.value() == percent)
                QCoreApplication::processEvents();
            else
                progress.setValue(percent);
            return !progress.wasCanceled();
        });
        progress.close();
        if (ok)
            status->setText(page.tr("Archived project and media to %1.").arg(QDir::toNativeSeparators(path)));
        else if (!error.isEmpty())
            QMessageBox::warning(&page, page.tr("Could Not Archive Project"), error);
    }

    void recoverProject() { recoverAutosave(true); }

    void relinkFolder()
    {
        pause();
        const auto missing = missingMedia(project);
        if (missing.isEmpty()) {
            status->setText(page.tr("All source files are available."));
            return;
        }
        const auto folder = QFileDialog::getExistingDirectory(&page, page.tr("Find Missing Media in Folder"), QFileInfo(missing.first()).absolutePath());
        if (folder.isEmpty())
            return;
        QSet<QString> wanted;
        for (const auto& path : missing)
            wanted.insert(QFileInfo(path).fileName().toCaseFolded());
        QHash<QString, QStringList> candidates;
        QDirIterator entries(folder, QDir::Files | QDir::NoSymLinks, QDirIterator::Subdirectories);
        while (entries.hasNext()) {
            const auto path = entries.next();
            const auto name = QFileInfo(path).fileName().toCaseFolded();
            if (wanted.contains(name) && candidates.value(name).size() < 2)
                candidates[name].append(path);
        }
        int linked = 0;
        change(page.tr("Relink media from folder"), [&](TimelineState& edited) {
            for (const auto& path : missing) {
                const auto matches = candidates.value(QFileInfo(path).fileName().toCaseFolded());
                if (matches.size() == 1 && relink(edited.project, path, matches.first()))
                    ++linked;
            }
            return linked > 0;
        });
        status->setText(page.tr("Relinked %1 of %2 missing sources. Ambiguous names were skipped.").arg(linked).arg(missing.size()));
    }

    void relinkMissingMedia()
    {
        pause();
        const auto missing = missingMedia(project);
        if (missing.isEmpty()) {
            status->setText(page.tr("All media files are available."));
            return;
        }
        QString lastDirectory;
        change(page.tr("Relink media"), [&](TimelineState& edited) {
            bool relinked = false;
            for (const QString& previous : missing) {
                const QFileInfo original(previous);
                const QString replacement = QFileDialog::getOpenFileName(&page,
                    page.tr("Locate %1").arg(original.fileName()), lastDirectory.isEmpty() ? original.absolutePath() : lastDirectory);
                if (replacement.isEmpty())
                    break;
                if (relink(edited.project, previous, replacement)) {
                    lastDirectory = QFileInfo(replacement).absolutePath();
                    relinked = true;
                } else {
                    QMessageBox::warning(&page, page.tr("Could Not Relink Media"),
                        page.tr("%1 could not provide the streams or duration used by this project.")
                            .arg(QFileInfo(replacement).fileName()));
                }
            }
            return relinked;
        });
    }

private:
    const TimelineProject::Track& activeTrack() const { return project.tracks().at(track->activeTrack); }

    QString projectFilter() const { return page.tr("Video Editor projects (*.veproj)"); }

    QString projectName() const
    {
        if (!projectPath.isEmpty())
            return QFileInfo(projectPath).completeBaseName();
        return recoveredProject ? page.tr("Recovered Project") : page.tr("Untitled");
    }

    void updateProjectTitle()
    {
        page.window()->setWindowTitle(page.tr("%1[*] — Video Editor").arg(projectName()));
        page.window()->setWindowModified(!undo.isClean());
    }

    void projectChanged()
    {
        updateProjectTitle();
        if (undo.isClean())
            clearAutosave();
        else if (recoveryLock && !autosaveTimer.isActive())
            autosaveTimer.start();
    }

    bool confirmProjectChange()
    {
        if (voice.recording())
            stopVoiceover();
        if (undo.isClean())
            return true;
        pause();
        const auto choice = QMessageBox::warning(&page, page.tr("Unsaved Edits"),
            page.tr("Save changes to %1?").arg(projectName()),
            QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
        return choice == QMessageBox::Discard || (choice == QMessageBox::Save && saveProject());
    }

    void replaceProject(TimelineProject loaded, const QString& path, bool recovered = false)
    {
        clearAutosave();
        projectPath = path;
        projectModifiedAt = path.isEmpty() ? QDateTime{} : QFileInfo(path).lastModified();
        recoveredProject = recovered;
        undo.clear();
        track->playhead = 0;
        showProject(TimelineState{std::move(loaded), 0, -1});
        if (recovered)
            undo.resetClean();
        projectChanged();
    }

    void initializeRecovery()
    {
        const QString appData = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
        if (appData.isEmpty())
            return;
        recoveryDirectory = QDir(appData).filePath(QStringLiteral("Recovery"));
        if (!QDir().mkpath(recoveryDirectory))
            return;
        const QString filename = QUuid::createUuid().toString(QUuid::WithoutBraces) + QStringLiteral(".veproj");
        recoveryFile = QDir(recoveryDirectory).filePath(filename);
        recoveryLock = claimRecovery(recoveryFile);
    }

    static std::unique_ptr<QLockFile> claimRecovery(const QString& path)
    {
        // A live editor owns its snapshot. A dead editor's lock can be reclaimed even immediately after a crash.
        auto lock = std::make_unique<QLockFile>(path + QStringLiteral(".lock"));
        lock->setStaleLockTime(0);
        return lock->tryLock() ? std::move(lock) : nullptr;
    }

    QFileInfoList recoveryCandidates() const
    {
        QFileInfoList candidates;
        if (recoveryDirectory.isEmpty())
            return candidates;
        const auto snapshots = QDir(recoveryDirectory).entryInfoList({QStringLiteral("*.veproj")}, QDir::Files, QDir::Time);
        for (const auto& file : snapshots) {
            if (file.absoluteFilePath() != recoveryFile && claimRecovery(file.absoluteFilePath()))
                candidates.append(file);
        }
        return candidates;
    }

    void writeAutosave()
    {
        if (undo.isClean() || !recoveryLock)
            return;
        QString error;
        if (!project.saveFile(recoveryFile, error, projectName()))
            status->setText(page.tr("Autosave failed: %1").arg(error));
    }

    void clearAutosave()
    {
        autosaveTimer.stop();
        if (recoveryLock && QFileInfo::exists(recoveryFile))
            QFile::remove(recoveryFile);
    }

    void recoverAutosave(bool choose)
    {
        const auto files = recoveryCandidates();
        if (files.isEmpty()) {
            if (choose)
                status->setText(page.tr("No autosaved projects are available for recovery."));
            return;
        }
        int selected = 0;
        if (choose && files.size() > 1) {
            QStringList entries;
            for (int i = 0; i < files.size(); ++i) {
                entries.append(page.tr("%1. %2").arg(i + 1).arg(files.at(i).lastModified().toString(Qt::ISODate)));
            }
            bool accepted = false;
            const auto entry = QInputDialog::getItem(&page, page.tr("Recover Autosave"), page.tr("Saved at"),
                                                    entries, 0, false, &accepted);
            if (!accepted)
                return;
            selected = entries.indexOf(entry);
        }
        const QString path = files.at(selected).absoluteFilePath();
        auto claim = claimRecovery(path);
        if (!claim) {
            status->setText(page.tr("This autosave is already open in another editor."));
            return;
        }
        TimelineProject restored;
        QString error;
        QString label;
        if (!TimelineProject::loadFile(path, restored, error, &label)) {
            QMessageBox::warning(&page, page.tr("Could Not Recover Project"), error);
            return;
        }
        if (!confirmProjectChange())
            return;
        // Adopt the snapshot until Save or Discard. Saving a recovery always asks for a filename.
        replaceProject(std::move(restored), {}, true);
        recoveryFile = path;
        recoveryLock = std::move(claim);
        projectChanged();
        if (sequence)
            status->setText(page.tr("Recovered edits for %1. Use Save Project to keep them.")
                                .arg(label.isEmpty() ? page.tr("an untitled project") : label));
    }

    static QStringList missingMedia(const TimelineProject& timeline)
    {
        QSet<QString> missing;
        for (const auto& lane : timeline.tracks()) {
            for (const auto& clip : lane.clips) {
                if (clip.streams != TimelineProject::Streams::Title && !QFileInfo(clip.sourcePath).isFile())
                    missing.insert(clip.sourcePath);
            }
        }
        QStringList paths(missing.cbegin(), missing.cend());
        paths.sort();
        return paths;
    }

    bool relink(TimelineProject& timeline, const QString& previous, const QString& replacement)
    {
        bool image = false;
        bool video = false;
        bool audio = false;
        for (const auto& lane : timeline.tracks()) {
            for (const auto& clip : lane.clips) {
                if (clip.sourcePath != previous)
                    continue;
                image |= clip.streams == TimelineProject::Streams::StillImage;
                video |= clip.streams == TimelineProject::Streams::VideoOnly || clip.streams == TimelineProject::Streams::AudioVideo;
                audio |= clip.hasAudio();
            }
        }
        if (image)
            return !video && !audio && QImageReader(replacement).canRead() && timeline.relinkSource(previous, replacement, 0);

        Mlt::Profile mediaProfile;
        configureProfile(mediaProfile, timeline.format());
        auto source = openMedia(mediaProfile, replacement);
        if (!source.is_valid() || (video && (!source.property_exists("video_index") || source.get_int("video_index") < 0))
            || (audio && (!source.property_exists("audio_index") || source.get_int("audio_index") < 0))) {
            return false;
        }
        return timeline.relinkSource(previous, replacement, source.get_length());
    }

    void updatePlayButton()
    {
        setButtonIcon(play, playing ? page.tr("Pause") : page.tr("Play"),
                      playing ? QStringLiteral("pause") : QStringLiteral("play"), page.tr("Space"));
    }

    void updateButtons()
    {
        const bool hasSequence = sequence && project.frameCount() > 0;
        play->setEnabled(hasSequence);
        previewQuality->setEnabled(hasSequence);
        loopAction->setEnabled(hasSequence && project.range().complete());
        if (!loopAction->isEnabled())
            loopAction->setChecked(false);
        exportButton->setEnabled(hasSequence || exportThread);
        setButtonIcon(exportButton, exportThread ? page.tr("Cancel Export") : page.tr("Export"),
                      exportThread ? QStringLiteral("stop") : QStringLiteral("export"));
        updateDetachButton();
        updateImageControls();
        refreshInspector();
    }

    const TimelineProject::Clip* selectedItem() const
    {
        const auto& clips = activeTrack().clips;
        return track->selectedClip >= 0 && track->selectedClip < clips.size() ? &clips.at(track->selectedClip) : nullptr;
    }

    void refreshInspector()
    {
        if (!inspector->isVisible())
            return;
        inspector->showClip(selectedItem(), track->playhead, project.canEditTrack(track->activeTrack) && !playing,
                            project.format().rateNumerator / double(project.format().rateDenominator));
    }

    void showInspector(bool showing)
    {
        inspector->setVisible(showing);
        inspectorButton->setChecked(showing);
        if (showing) {
            monitorRow->setSizes({qMax(1, monitorRow->width() - 300), 300});
            refreshInspector();
        }
    }

    void updateDetachButton()
    {
        const int selected = track->selectedClip;
        const auto& clips = activeTrack().clips;
        detach->setEnabled(selected >= 0 && selected < clips.size()
                           && project.canEditTrack(track->activeTrack)
                           && clips.at(selected).streams == TimelineProject::Streams::AudioVideo);
    }

    void seek(int frame)
    {
        if (project.frameCount() == 0)
            return;

        track->playhead = qBound(0, frame, project.frameCount() - 1);
        track->update();
        presentFrame();
        updateImageControls();
        refreshInspector();
    }

    void updateImageControls()
    {
        const auto selected = track->selectedClip;
        const auto& clips = activeTrack().clips;
        if (playing || !sequence || selected < 0 || selected >= clips.size()
            || !project.canEditTrack(track->activeTrack) || activeTrack().pictureHidden) {
            monitor->showImageControls();
            return;
        }
        const auto& clip = clips.at(selected);
        const int frame = track->playhead;
        if (!clip.isOverlay() || frame < clip.startFrame || frame >= clip.endFrame()) {
            monitor->showImageControls();
            return;
        }
        // The same layering rule as the compositor keeps handles off an image covered by video.
        for (int lane = track->activeTrack + 1; lane < project.tracks().size(); ++lane) {
            const auto& upper = project.tracks().at(lane);
            if (upper.pictureHidden)
                continue;
            const int index = upper.clipAt(frame);
            if (index >= 0 && !upper.clips.at(index).isOverlay()
                && upper.clips.at(index).streams != TimelineProject::Streams::AudioOnly) {
                monitor->showImageControls();
                return;
            }
        }
        const QSize size = imageSizes.value(overlayKey(clip));
        monitor->showImageControls(size.isValid() ? std::optional<ImageTransform>(clip.image) : std::nullopt, size);
    }

    void selectImageAt(const QPointF& point, const QSizeF& canvas)
    {
        if (playing || !sequence)
            return;
        // Hit-test front to back and stop at the first video layer that covers the canvas.
        for (int lane = static_cast<int>(project.tracks().size()) - 1; lane >= 0; --lane) {
            const auto& candidate = project.tracks().at(lane);
            if (candidate.pictureHidden)
                continue;
            const int index = candidate.clipAt(track->playhead);
            if (index < 0 || candidate.clips.at(index).streams == TimelineProject::Streams::AudioOnly)
                continue;
            const auto& clip = candidate.clips.at(index);
            if (!clip.isOverlay())
                break;
            const auto box = fittedImageBox(clip.image, imageSizes.value(overlayKey(clip)), canvas);
            if (box.contains(aroundImageCenter(box, -clip.image.rotation).map(point))) {
                track->activeTrack = lane;
                track->selectedClip = index;
                track->update();
                updateDetachButton();
                updateImageControls();
                refreshInspector();
                return;
            }
        }
        const auto& clips = activeTrack().clips;
        if (track->selectedClip >= 0 && clips.at(track->selectedClip).isOverlay()) {
            track->selectedClip = -1;
            track->update();
            updateImageControls();
        }
    }

    void presentFrame(ImageDraft* draft = nullptr)
    {
        if (!sequence) {
            monitor->present({});
            return;
        }
        if (!draft) {
            if (const auto* cached = previewCache.object(track->playhead)) {
                monitor->present(*cached);
                return;
            }
        }
        const auto decoded = TimelineRender::renderFrame(*sequence, track->playhead, QSize(profile.width(), profile.height()), draft);
        monitor->present(decoded);
        if (!draft && !decoded.isNull() && decoded.sizeInBytes() <= previewCache.maxCost())
            previewCache.insert(track->playhead, new QImage(decoded), decoded.sizeInBytes());
    }

    void showProject(const TimelineState& edited)
    {
        // A committed edit changes the MLT graph. Stop the old consumer before replacing its source.
        pause();
        playback.reset();
        sequence.reset();
        imageSizes.clear();
        previewCache.clear();
        project = edited.project;
        track->selectedGroup = edited.group;
        track->activeTrack = edited.activeTrack;
        track->selectedClip = edited.selectedClip;
        track->syncProject();
        updateTimelineHeight();
        if (project.frameCount() > 0) {
            configureProfile(profile, project.format());
            monitor->setDisplayAspect(profile.dar());
            const auto missing = missingMedia(project);
            if (missing.isEmpty())
                sequence = makeSequence(profile, project, &imageSizes, previewOptions());
            seek(track->playhead);
            if (sequence)
                status->clear();
            else if (!missing.isEmpty())
                status->setText(page.tr("%n media file(s) missing. Use File → Relink Missing Media.", nullptr,
                                       static_cast<int>(missing.size())));
            else
                status->setText(page.tr("A clip is unavailable. Check that the source still exists."));
        } else {
            track->playhead = 0;
            monitor->present({});
            status->clear();
        }
        updateButtons();
        startWaveforms();
        queueThumbnail();
    }

    void startWaveforms()
    {
        if (waveThread || !runtime.loaded)
            return;
        QString path;
        for (const auto& lane : project.tracks()) {
            for (const auto& clip : lane.clips) {
                if (clip.hasAudio() && !track->waveforms.contains(clip.sourcePath) && QFileInfo(clip.sourcePath).isFile()) {
                    path = clip.sourcePath;
                    break;
                }
            }
            if (!path.isEmpty())
                break;
        }
        if (path.isEmpty())
            return;
        const auto format = project.format();
        auto result = std::make_shared<QList<float>>();
        waveThread = QThread::create([path, format, result] { *result = readWaveform(path, format); });
        QObject::connect(waveThread, &QThread::finished, &page, [this, path, result] {
            waveThread->deleteLater();
            waveThread = nullptr;
            track->waveforms.insert(path, std::move(*result));
            track->update();
            startWaveforms();
        });
        waveThread->start();
    }

    TimelineRender::RenderOptions previewOptions() const
    {
        TimelineRender::RenderOptions options;
        if (!proxyAction->isChecked())
            return options;
        for (const auto& lane : project.tracks()) {
            for (const auto& clip : lane.clips) {
                if (clip.hasVideo()) {
                    const auto path = TimelineMediaTools::proxyPath(clip.sourcePath);
                    if (QFileInfo(path).size() > 0)
                        options.media.insert(clip.sourcePath, path);
                }
            }
        }
        return options;
    }

    void reloadPreview()
    {
        showProject(TimelineState{project, track->activeTrack, track->selectedClip});
    }

    void locateFfmpeg()
    {
        auto settings = localSettings();
        const auto dir = QFileDialog::getExistingDirectory(&page, page.tr("Choose FFmpeg Bin Directory"),
            settings.value(QStringLiteral("ffmpegDirectory")).toString());
        if (dir.isEmpty())
            return;
        const auto old = qgetenv("VIDEO_EDITOR_FFMPEG_DIR");
        qputenv("VIDEO_EDITOR_FFMPEG_DIR", dir.toUtf8());
        if (!TimelineMediaTools::ffmpegAvailable()) {
            qputenv("VIDEO_EDITOR_FFMPEG_DIR", old);
            status->setText(page.tr("Select the directory containing both FFmpeg and FFprobe."));
            return;
        }
        settings.setValue(QStringLiteral("ffmpegDirectory"), dir);
        status->setText(page.tr("FFmpeg is ready for proxies and SDR tone mapping."));
    }

    void createProxy()
    {
        const auto* clip = selectedItem();
        if (proxyThread) {
            proxyThread->requestInterruption();
            return;
        }
        if (!clip || !clip->hasVideo()) {
            status->setText(page.tr("Select a video clip to generate its proxy."));
            return;
        }
        if (!TimelineMediaTools::ffmpegAvailable()) {
            status->setText(page.tr("Locate FFmpeg in Preview Performance to make proxies."));
            return;
        }
        const auto input = clip->sourcePath;
        const auto output = TimelineMediaTools::proxyPath(input);
        status->setText(page.tr("Generating proxy. Select Create Proxy again to cancel."));
        auto error = std::make_shared<QString>();
        proxyThread = QThread::create([input, output, error] { TimelineMediaTools::makeProxy(input, output, *error); });
        QObject::connect(proxyThread, &QThread::finished, &page, [this, error] {
            proxyThread->deleteLater();
            proxyThread = nullptr;
            if (error->isEmpty()) {
                if (proxyAction->isChecked()) reloadPreview();
                else proxyAction->setChecked(true);
                status->setText(page.tr("Proxy ready. Export uses the original media."));
            } else {
                status->setText(*error);
            }
        });
        proxyThread->start(QThread::LowPriority);
    }

    void queueThumbnail()
    {
        if (thumbnailThread || !track->showThumbnails || !runtime.loaded || track->thumbnails.size() >= 256)
            return;
        QString path;
        for (const auto& lane : project.tracks()) {
            for (const auto& clip : lane.clips) {
                if ((clip.hasVideo() || clip.streams == TimelineProject::Streams::StillImage)
                    && !track->thumbnails.contains(clip.sourcePath) && QFileInfo(clip.sourcePath).isFile()) {
                    path = clip.sourcePath;
                    break;
                }
            }
            if (!path.isEmpty())
                break;
        }
        if (path.isEmpty())
            return;
        const auto size = QSize(112, 64);
        const auto format = project.format();
        auto output = std::make_shared<QImage>();
        thumbnailThread = QThread::create([path, size, format, output] {
            if (isImageFile(path)) {
                QImageReader reader(path);
                if (reader.size().isValid())
                    reader.setScaledSize(reader.size().scaled(size, Qt::KeepAspectRatio));
                *output = reader.read();
                return;
            }
            Mlt::Profile thumbnailProfile;
            configureProfile(thumbnailProfile, format);
            auto source = openMedia(thumbnailProfile, path);
            if (!source.is_valid())
                return;
            source.seek(qMin(10, qMax(0, source.get_length() - 1)));
            mlt_frame frame = nullptr;
            if (mlt_service_get_frame(source.get_service(), &frame, 0) == 0 && frame)
                *output = previewImage(frame, size);
            if (frame)
                mlt_frame_close(frame);
        });
        QObject::connect(thumbnailThread, &QThread::finished, &page, [this, path, output] {
            thumbnailThread->deleteLater();
            thumbnailThread = nullptr;
            track->thumbnails.insert(path, std::move(*output));
            track->update();
            queueThumbnail();
        });
        thumbnailThread->start(QThread::LowestPriority);
    }

    void toggleVoiceover()
    {
        if (voice.recording()) {
            stopVoiceover();
            return;
        }
        pause();
        const auto folder = QDir(projectPath.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)
            : QFileInfo(projectPath).absolutePath()).filePath(QStringLiteral("Recordings"));
        if (!QDir().mkpath(folder)) {
            status->setText(page.tr("Could not create the recordings folder."));
            return;
        }
        const auto file = QDir(folder).filePath(QStringLiteral("Voiceover-%1.wav").arg(QUuid::createUuid().toString(QUuid::WithoutBraces).left(12)));
        QString error;
        if (!voice.start(file, error)) {
            status->setText(error);
            return;
        }
        recordingFrame = track->playhead;
        recordingAction->setText(page.tr("Stop Voiceover"));
        status->setText(page.tr("Recording microphone input. Choose Stop Voiceover when finished."));
        if (sequence)
            start();
    }

    void stopVoiceover()
    {
        pause();
        QString error;
        const auto path = voice.stop(error);
        recordingAction->setText(page.tr("Record Voiceover…"));
        if (path.isEmpty()) {
            status->setText(error);
            return;
        }
        Mlt::Profile audioProfile;
        configureProfile(audioProfile, project.format());
        auto source = openMedia(audioProfile, path);
        const int length = source.is_valid() ? source.get_length() : 0;
        if (length <= 0 || !change(page.tr("Add voiceover"), [&](TimelineState& edited) {
                const int lane = edited.project.tracks().size();
                edited.project.addTrack();
                edited.project.renameTrack(lane, page.tr("Voiceover"));
                edited.project.setTrackMix(lane, 100, 0, true, false);
                const int at = edited.project.insertCopy(lane, {path, length, 0, length, recordingFrame, TimelineProject::Streams::AudioOnly}, recordingFrame);
                if (at < 0)
                    return false;
                edited.activeTrack = lane;
                edited.selectedClip = at;
                return true;
            })) {
            status->setText(page.tr("Recording saved to %1. It could not be placed on the timeline.").arg(path));
        }
    }

    void updateZoom()
    {
        const int percent = zoomSlider->value();
        track->setZoom(percent, trackScroll->viewport()->width());
        zoomLabel->setText(page.tr("%1%").arg(percent));
    }

    void stepZoom(int steps, std::optional<int> cursorX = {})
    {
        auto* scrollbar = trackScroll->horizontalScrollBar();
        const int playheadX = track->xForZoom(track->playhead);
        const int left = scrollbar->value();
        const int visibleWidth = trackScroll->viewport()->width();
        const int anchor = cursorX.value_or(playheadX >= left && playheadX < left + visibleWidth
                                           ? playheadX : left + visibleWidth / 2);
        const int frame = track->frameForZoom(anchor);
        const int newZoom = qRound(qBound(25.0, zoomSlider->value() * std::pow(1.2, steps), 400.0));
        if (newZoom != zoomSlider->value()) {
            zoomSlider->setValue(newZoom);
            scrollbar->setValue(track->xForZoom(frame) - (anchor - left));
        }
    }

    void updateTimelineHeight()
    {
        const int scrollHeight = zoomSlider->value() > 100 ? trackScroll->horizontalScrollBar()->sizeHint().height() : 0;
        trackScroll->setFixedHeight(qMin(210, track->height() + 2 * trackScroll->frameWidth()) + scrollHeight);
    }

    bool change(const QString& label, const std::function<bool(TimelineState&)>& edit, bool restoreGroup = false)
    {
        // QUndoStack applies redo immediately on push. A failed edit leaves the live graph intact.
        TimelineState previous{project, track->activeTrack, track->selectedClip,
                               restoreGroup ? track->selectedGroup : QList<TimelineProject::ClipLocation>{}};
        TimelineState updated = previous;
        updated.group.clear();
        if (!edit(updated))
            return false;
        undo.push(new TimelineEdit(label, std::move(previous), std::move(updated),
                                   [this](const TimelineState& state) { showProject(state); }));
        return true;
    }

    void addTrack()
    {
        change(page.tr("Add track"), [](TimelineState& edited) {
            edited.activeTrack = static_cast<int>(edited.project.tracks().size());
            edited.selectedClip = -1;
            edited.project.addTrack();
            return true;
        });
        trackScroll->ensureVisible(0, track->activeRowCenter(), 0, 30);
        track->setFocus();
    }

    QList<TimelineProject::ClipLocation> selectedLocations() const
    {
        if (!track->selectedGroup.isEmpty())
            return track->selectedGroup;
        if (selectedItem())
            return {{track->activeTrack, track->selectedClip}};
        return {};
    }

    void copyClips()
    {
        const auto locations = selectedLocations();
        if (locations.isEmpty())
            return;
        clipClipboard.clear();
        clipboardStart = std::numeric_limits<int>::max();
        clipboardTrack = project.tracks().size();
        for (const auto& loc : locations) {
            const auto& clip = project.tracks().at(loc.track).clips.at(loc.clip);
            clipboardStart = qMin(clipboardStart, clip.startFrame);
            clipboardTrack = qMin(clipboardTrack, loc.track);
            clipClipboard.append({loc.track, clip});
        }
        status->setText(page.tr("Copied %n clip(s).", nullptr, clipClipboard.size()));
    }

    void pasteClips(int start = -1, int firstTrack = -1)
    {
        if (clipClipboard.isEmpty())
            return;
        const int base = firstTrack < 0 ? track->activeTrack : firstTrack;
        const int position = start < 0 ? track->playhead : start;
        if (!change(page.tr("Paste clips"), [&](TimelineState& edited) {
            for (const auto& entry : clipClipboard) {
                const int lane = base + entry.first - clipboardTrack;
                const qint64 at = static_cast<qint64>(position) + entry.second.startFrame - clipboardStart;
                if (at > std::numeric_limits<int>::max())
                    return false;
                while (lane >= edited.project.tracks().size())
                    edited.project.addTrack();
                const int index = edited.project.insertCopy(lane, entry.second, static_cast<int>(at));
                if (index < 0)
                    return false;
                edited.activeTrack = lane;
                edited.selectedClip = index;
            }
            return true;
        }))
            status->setText(page.tr("The copied clips do not fit at this position."));
    }

    void duplicateClips()
    {
        if (selectedLocations().isEmpty())
            return;
        copyClips();
        int at = 0;
        for (const auto& entry : clipClipboard)
            at = qMax(at, entry.second.endFrame());
        pasteClips(at, clipboardTrack);
    }

    void jumpCut(int direction)
    {
        int destination = direction < 0 ? 0 : qMax(0, project.frameCount() - 1);
        for (const auto& lane : project.tracks()) {
            for (const auto& clip : lane.clips) {
                for (const int at : {clip.startFrame, clip.endFrame()}) {
                    if ((direction < 0 && at < track->playhead && at > destination)
                        || (direction > 0 && at > track->playhead && at < destination))
                        destination = at;
                }
            }
        }
        pause();
        seek(destination);
    }

    void editMarker()
    {
        if (!sequence)
            return;
        pause();
        bool accepted = false;
        const int at = track->playhead;
        const auto label = QInputDialog::getText(&page, page.tr("Timeline Marker"), page.tr("Marker name"), QLineEdit::Normal,
             project.markers().value(at, page.tr("Marker %1").arg(project.markers().size() + 1)), &accepted);
        if (accepted)
            change(page.tr("Set marker"), [&](TimelineState& edited) { return edited.project.setMarker(at, label); });
    }

    void jumpMarker()
    {
        QStringList labels;
        QList<int> frames;
        for (auto it = project.markers().cbegin(); it != project.markers().cend(); ++it) {
            if (it.key() < project.frameCount()) {
                labels.append(page.tr("%1 s  %2").arg(project.format().secondsAtFrame(it.key()), 0, 'f', 2).arg(it.value()));
                frames.append(it.key());
            }
        }
        if (labels.isEmpty())
            return;
        bool accepted = false;
        const auto result = QInputDialog::getItem(&page, page.tr("Jump to Marker"), page.tr("Marker"), labels, 0, false, &accepted);
        if (accepted) {
            pause();
            seek(frames.at(labels.indexOf(result)));
        }
    }

    void trackMenu(int lane, const QPoint& point)
    {
        const auto& item = project.tracks().at(lane);
        QMenu menu(&page);
        auto* name = menu.addAction(item.name.isEmpty() ? page.tr("Track %1").arg(lane + 1) : item.name);
        name->setEnabled(false);
        menu.addSeparator();
        menu.addAction(page.tr("Rename Track…"), &page, [&, lane] {
            bool accepted = false;
            const auto title = QInputDialog::getText(&page, page.tr("Rename Track"), page.tr("Track name"),
                QLineEdit::Normal, project.tracks().at(lane).name, &accepted);
            if (accepted)
                change(page.tr("Rename track"), [&](TimelineState& edited) { return edited.project.renameTrack(lane, title); });
        });
        menu.addAction(item.locked ? page.tr("Unlock Track") : page.tr("Lock Track"), &page, [this, lane] {
            change(page.tr("Toggle track lock"), [lane](TimelineState& edited) { return edited.project.toggleTrackLock(lane); });
        });
        menu.addAction(item.pictureHidden ? page.tr("Show Picture") : page.tr("Hide Picture"), &page, [this, lane] {
            change(page.tr("Toggle track picture"), [lane](TimelineState& edited) { return edited.project.toggleTrackPicture(lane); });
        });
        menu.addAction(page.tr("Track Audio Settings…"), &page, [this, lane] { editTrackAudio(lane); });
        const auto move = [this, lane](int to) {
            change(page.tr("Reorder track"), [=](TimelineState& edited) {
                if (!edited.project.moveTrack(lane, to))
                    return false;
                if (edited.activeTrack == lane)
                    edited.activeTrack = to;
                else if (edited.activeTrack == to)
                    edited.activeTrack = lane;
                return true;
            });
        };
        menu.addAction(page.tr("Move Track Up"), &page, [=] { move(lane + 1); })
            ->setEnabled(!item.locked && lane + 1 < project.tracks().size());
        menu.addAction(page.tr("Move Track Down"), &page, [=] { move(lane - 1); })
            ->setEnabled(!item.locked && lane > 0);
        menu.addAction(page.tr("Remove Track"), &page, [this, lane] {
            const auto count = project.tracks().at(lane).clips.size();
            if (count > 0 && QMessageBox::question(&page, page.tr("Remove Track"),
                    page.tr("Remove this track and all %1 of its clips?").arg(count), QMessageBox::Yes | QMessageBox::Cancel,
                    QMessageBox::Cancel) != QMessageBox::Yes)
                return;
            change(page.tr("Remove track"), [lane](TimelineState& edited) {
                if (!edited.project.removeTrack(lane))
                    return false;
                if (edited.activeTrack == lane)
                    edited.selectedClip = -1;
                if (edited.activeTrack > lane)
                    --edited.activeTrack;
                return true;
            });
        })->setEnabled(!item.locked && project.tracks().size() > 1);
        menu.exec(point);
    }

    void editTrackAudio(int lane)
    {
        pause();
        const auto& item = project.tracks().at(lane);
        QDialog dialog(&page);
        dialog.setWindowTitle(page.tr("Track Audio Settings"));
        QFormLayout form(&dialog);
        QSpinBox gain(&dialog), pan(&dialog);
        gain.setRange(0, 200);
        gain.setSuffix(QStringLiteral(" %"));
        gain.setValue(item.gain);
        pan.setRange(-100, 100);
        pan.setValue(item.pan);
        pan.setSpecialValueText(page.tr("Left"));
        QCheckBox dialogue(page.tr("Dialogue or voiceover"), &dialog), duck(page.tr("Duck under dialogue"), &dialog);
        dialogue.setChecked(item.dialogue);
        duck.setChecked(item.duck);
        QObject::connect(&dialogue, &QCheckBox::toggled, &dialog, [&](bool on) { if (on) duck.setChecked(false); });
        QObject::connect(&duck, &QCheckBox::toggled, &dialog, [&](bool on) { if (on) dialogue.setChecked(false); });
        QDialogButtonBox buttons(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
        form.addRow(page.tr("Track gain"), &gain);
        form.addRow(page.tr("Pan (−100 left, 100 right)"), &pan);
        form.addRow(&dialogue);
        form.addRow(&duck);
        form.addRow(&buttons);
        QObject::connect(&buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        QObject::connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        if (dialog.exec() == QDialog::Accepted)
            change(page.tr("Adjust track audio"), [&](TimelineState& edited) {
                return edited.project.setTrackMix(lane, gain.value(), pan.value(), dialogue.isChecked(), duck.isChecked());
            });
    }

    void changeRange(TimelineProject::Range range)
    {
        change(page.tr("Set timeline range"), [range](TimelineState& edited) { return edited.project.setRange(range); });
    }

    void markRange(bool beginning)
    {
        if (!sequence)
            return;
        auto range = project.range();
        if (beginning) {
            range.in = track->playhead;
            if (range.out <= range.in)
                range.out = -1;
        } else {
            // The chosen frame belongs to the range. Store the boundary after it.
            range.out = track->playhead + 1;
            if (range.in >= range.out)
                range.in = -1;
        }
        changeRange(range);
    }

    void addTitle()
    {
        pause();
        const auto title = TimelineEffectDialogs::editTitle(page);
        if (!title)
            return;
        change(page.tr("Add title"), [&](TimelineState& edited) {
            const int duration = qMax(1, edited.project.format().frameAtSeconds(3, std::numeric_limits<int>::max()));
            int lane = static_cast<int>(edited.project.tracks().size()) - 1;
            if (!edited.project.addTitle(lane, track->playhead, duration, title->text)) {
                edited.project.addTrack();
                ++lane;
                if (!edited.project.addTitle(lane, track->playhead, duration, title->text))
                    return false;
            }
            edited.activeTrack = lane;
            edited.selectedClip = edited.project.tracks().at(lane).clipAt(track->playhead);
            edited.project.setTitle(lane, edited.selectedClip, title->text, title->style);
            return true;
        });
        trackScroll->ensureVisible(0, track->activeRowCenter(), 0, 30);
    }

    void editTitle()
    {
        pause();
        const auto& clip = activeTrack().clips.at(track->selectedClip);
        const auto title = TimelineEffectDialogs::editTitle(page, {clip.title, clip.titleStyle});
        if (title) {
            change(page.tr("Edit title"), [&](TimelineState& edited) {
                return edited.project.setTitle(edited.activeTrack, edited.selectedClip, title->text, title->style);
            });
        }
    }

    void applyTitlePreset(int preset)
    {
        const auto* clip = selectedItem();
        if (!clip || clip->streams != TimelineProject::Streams::Title || preset < 1 || preset > 3)
            return;
        auto style = clip->titleStyle;
        auto transform = clip->image;
        style.alignment = preset == 1 ? 0 : 1;
        style.backgroundColor = preset == 2 ? 0 : 0xb0232936;
        style.size = preset == 1 ? 72 : 94;
        transform.rect = preset == 1 ? QRectF(0.06, 0.72, 0.56, 0.18)
            : preset == 2 ? QRectF(0.1, 0.36, 0.8, 0.28) : QRectF(0.08, 0.27, 0.84, 0.46);
        change(page.tr("Apply title preset"), [&](TimelineState& edited) {
            const bool text = edited.project.setTitle(edited.activeTrack, edited.selectedClip, clip->title, style);
            const bool box = edited.project.setImageTransform(edited.activeTrack, edited.selectedClip, transform, clip->length());
            return text || box;
        });
    }

    bool placeCaptions(TimelineState& state, const QList<TimelineCaptions::Cue>& cues)
    {
        auto& timeline = state.project;
        // Overlapping SRT cues remain separate clips on independent tracks.
        QList<int> lanes;
        for (int i = 0; i < timeline.tracks().size(); ++i) {
            const auto& lane = timeline.tracks().at(i);
            if (!lane.clips.isEmpty() && timeline.canEditTrack(i)
                && std::all_of(lane.clips.cbegin(), lane.clips.cend(), [](const auto& clip) { return clip.caption; }))
                lanes.append(i);
        }
        for (const auto& cue : cues) {
            auto found = std::find_if(lanes.cbegin(), lanes.cend(), [&](int lane) {
                return timeline.addTitle(lane, cue.start, cue.end - cue.start, cue.text, true);
            });
            int lane;
            if (found == lanes.cend()) {
                lane = timeline.tracks().size();
                timeline.addTrack();
                timeline.renameTrack(lane, page.tr("Captions"));
                if (!timeline.addTitle(lane, cue.start, cue.end - cue.start, cue.text, true))
                    return false;
                lanes.append(lane);
            } else {
                lane = *found;
            }
            state.activeTrack = lane;
            state.selectedClip = timeline.tracks().at(lane).clipAt(cue.start);
        }
        return !cues.isEmpty();
    }

    void addCaption()
    {
        pause();
        bool accepted = false;
        const auto caption = QInputDialog::getMultiLineText(&page, page.tr("Add Caption"), page.tr("Caption text"), {}, &accepted);
        const int start = track->playhead;
        const int length = project.format().frameAtSeconds(2, std::numeric_limits<int>::max() - start);
        if (accepted && !caption.trimmed().isEmpty() && length > 0)
            change(page.tr("Add caption"), [&](TimelineState& edited) { return placeCaptions(edited, {{start, start + length, caption}}); });
    }

    void importCaptions()
    {
        pause();
        const auto path = QFileDialog::getOpenFileName(&page, page.tr("Import SRT"), {}, page.tr("SubRip captions (*.srt)"));
        if (path.isEmpty())
            return;
        QString error;
        const auto cues = TimelineCaptions::readSrt(path, project.format(), error);
        if (!cues || !change(page.tr("Import captions"), [&](TimelineState& edited) { return placeCaptions(edited, *cues); }))
            status->setText(error.isEmpty() ? page.tr("Could not place the captions on the timeline.") : error);
    }

    void saveCaptions()
    {
        auto path = QFileDialog::getSaveFileName(&page, page.tr("Save SRT"), {}, page.tr("SubRip captions (*.srt)"));
        if (path.isEmpty())
            return;
        if (!path.endsWith(QStringLiteral(".srt"), Qt::CaseInsensitive))
            path += QStringLiteral(".srt");
        QString error;
        status->setText(TimelineCaptions::writeSrt(path, project, error) ? page.tr("Saved %1.").arg(QFileInfo(path).fileName()) : error);
    }

    void applyClipAudio(int gain, int in, int out)
    {
        change(page.tr("Adjust clip audio"), [&](TimelineState& edited) {
            const bool level = edited.project.setVolume(edited.activeTrack, edited.selectedClip, gain);
            const bool fades = edited.project.setFades(edited.activeTrack, edited.selectedClip, in, out);
            return level || fades;
        });
    }

    void importClips()
    {
        const QStringList files = QFileDialog::getOpenFileNames(&page, page.tr("Import Media"));
        if (!files.isEmpty())
            importPaths(files);
    }

    void importPaths(const QStringList& files, int droppedAt = -1)
    {

        pause();
        QStringList rejected;
        const int target = track->activeTrack;
        change(page.tr("Import media"), [&](TimelineState& edited) {
            Mlt::Profile importProfile;
            configureProfile(importProfile, edited.project.format());
            if (edited.project.frameCount() == 0 && edited.project.format().matchClip) {
                // Set the project time base before measuring any of the newly imported clips.
                for (const QString& file : files) {
                    if (isImageFile(file))
                        continue;
                    if (auto format = videoFormat(importProfile, file)) {
                        format->scaling = edited.project.format().scaling;
                        format->matchClip = false;
                        edited.project.setFormat(*format);
                        configureProfile(importProfile, *format);
                        break;
                    }
                }
            }
            const int firstNewClip = static_cast<int>(edited.project.tracks().at(target).clips.size());
            int position = droppedAt;
            int inserted = -1;
            const auto add = [&](const QString& file, int frames, TimelineProject::Streams streams) {
                if (frames <= 0)
                    return false;
                if (position < 0)
                    return edited.project.append(target, file, frames, streams);
                const int index = edited.project.insertCopy(target, {file, frames, 0, frames, position, streams}, position);
                if (index < 0)
                    return false;
                if (inserted < 0)
                    inserted = index;
                position += frames;
                return true;
            };
            for (const QString& file : files) {
                if (isImageFile(file)) {
                    const int duration = edited.project.format().frameAtSeconds(5.0, std::numeric_limits<int>::max());
                    if (!QImageReader(file).canRead()
                        || !add(file, qMax(1, duration), TimelineProject::Streams::StillImage)) {
                        rejected.append(QFileInfo(file).fileName());
                    }
                    continue;
                }
                Mlt::Producer source = openMedia(importProfile, file);
                const bool hasAudio = source.is_valid() && source.property_exists("audio_index")
                    && source.get_int("audio_index") >= 0;
                const bool hasVideo = source.is_valid() && source.property_exists("video_index")
                    && source.get_int("video_index") >= 0;
                const auto streams = !hasVideo ? TimelineProject::Streams::AudioOnly
                    : hasAudio ? TimelineProject::Streams::AudioVideo : TimelineProject::Streams::VideoOnly;
                if (!(hasVideo || hasAudio)
                    || !add(file, source.get_length(), streams)) {
                    rejected.append(QFileInfo(file).fileName());
                }
            }
            if (edited.project.tracks().at(target).clips.size() == firstNewClip)
                return false;
            edited.selectedClip = inserted < 0 ? firstNewClip : inserted;
            return true;
        });
        if (!rejected.isEmpty())
            status->setText(page.tr("Could not import %1").arg(rejected.join(QStringLiteral(", "))));
        track->setFocus();
    }

    void trim()
    {
        const int target = track->activeTrack;
        const int selected = track->selectedClip;
        if (selected < 0)
            return;
        pause();
        const auto clip = activeTrack().clips.at(selected);
        const auto format = project.format();

        QDialog dialog(&page);
        dialog.setWindowTitle(page.tr("Trim Clip"));
        QFormLayout form(&dialog);
        QDoubleSpinBox in(&dialog);
        QDoubleSpinBox out(&dialog);
        for (auto* input : {&in, &out}) {
            input->setDecimals(3);
            input->setSuffix(page.tr(" s"));
            input->setSingleStep(format.secondsAtFrame(1));
            input->setKeyboardTracking(false);
        }
        in.setRange(0, format.secondsAtFrame(clip.outFrame - 1));
        out.setRange(format.secondsAtFrame(clip.inFrame + 1), format.secondsAtFrame(clip.sourceLength));
        in.setValue(format.secondsAtFrame(clip.inFrame));
        out.setValue(format.secondsAtFrame(clip.outFrame));
        // Display seconds while keeping the edit boundaries on whole timeline frames.
        QObject::connect(&in, &QDoubleSpinBox::valueChanged, &out, [&](double seconds) {
            out.setMinimum(format.secondsAtFrame(format.frameAtSeconds(seconds, clip.sourceLength - 1) + 1));
        });
        QObject::connect(&out, &QDoubleSpinBox::valueChanged, &in, [&](double seconds) {
            in.setMaximum(format.secondsAtFrame(format.frameAtSeconds(seconds, clip.sourceLength) - 1));
        });
        form.addRow(page.tr("Start time"), &in);
        form.addRow(page.tr("End time"), &out);
        QDialogButtonBox buttons(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
        form.addRow(&buttons);
        QObject::connect(&buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        QObject::connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        if (dialog.exec() == QDialog::Accepted) {
            const int inFrame = format.frameAtSeconds(in.value(), clip.sourceLength - 1);
            const int outFrame = format.frameAtSeconds(out.value(), clip.sourceLength);
            if (inFrame != clip.inFrame || outFrame != clip.outFrame) {
                const bool trimmed = change(page.tr("Trim clip"), [&](TimelineState& edited) {
                    return edited.project.trim(target, selected, inFrame, outFrame, track->ripple, track->linked, track->syncRipple);
                });
                if (!trimmed)
                    status->setText(page.tr("That trim does not fit on this track."));
            }
        }
        track->setFocus();
    }

    void cut()
    {
        // Cut follows the playhead on the active lane. Selecting the right half makes Delete useful immediately.
        const int frame = track->playhead;
        change(page.tr("Split clip"), [this, frame](TimelineState& edited) {
            if (!edited.project.split(edited.activeTrack, frame, track->linked))
                return false;
            edited.selectedClip = edited.project.tracks().at(edited.activeTrack).clipAt(frame);
            return true;
        });
    }

    void detachAudio()
    {
        change(page.tr("Detach audio"), [](TimelineState& edited) {
            return edited.project.detachAudio(edited.activeTrack, edited.selectedClip);
        });
    }

    void clipMenu(const QPoint& point)
    {
        const auto& clip = activeTrack().clips.at(track->selectedClip);
        QMenu menu(&page);
        if (!project.canEditTrack(track->activeTrack)) {
            menu.addAction(page.tr("Track is locked"))->setEnabled(false);
            menu.exec(point);
            return;
        }
        if (clip.streams == TimelineProject::Streams::AudioVideo)
            menu.addAction(page.tr("Detach Audio"), &page, [this] { detachAudio(); });
        if (clip.streams == TimelineProject::Streams::AudioOnly || clip.streams == TimelineProject::Streams::VideoOnly) {
            const bool paired = project.linkedClip(track->activeTrack, track->selectedClip).track >= 0;
            menu.addAction(paired ? page.tr("Unlink Audio and Video") : page.tr("Link Matching Audio or Video"), &page, [this, paired] {
                const bool changed = change(paired ? page.tr("Unlink clips") : page.tr("Link clips"), [&](TimelineState& edited) {
                    return paired ? edited.project.unlinkClip(edited.activeTrack, edited.selectedClip)
                                  : edited.project.linkMatchingClip(edited.activeTrack, edited.selectedClip);
                });
                if (!changed)
                    status->setText(page.tr("A unique audio or video clip with the same source and trim could not be found."));
            });
        }
        if (clip.hasAudio())
            menu.addAction(page.tr("Clip Volume…"), &page, [this] { editVolume(); });
        if (clip.streams == TimelineProject::Streams::Title)
            menu.addAction(page.tr("Edit Title…"), &page, [this] { editTitle(); });
        if (clip.isOverlay())
            menu.addAction(page.tr("Image Size & Position…"), &page, [this] { editImage(); });
        else {
            menu.addAction(page.tr("Trim…"), &page, [this] { trim(); });
            menu.addAction(page.tr("Speed…"), &page, [this] { editSpeed(); });
        }
        if (clip.hasVideo())
            menu.addAction(page.tr("Crop & Position…"), &page, [this] { editVideo(); });
        if (clip.hasVideo() || clip.streams == TimelineProject::Streams::AudioOnly) {
            const auto& clips = activeTrack().clips;
            const int next = track->selectedClip + 1;
            if (clip.crossfade > 0)
                menu.addAction(page.tr("Remove Crossfade"), &page, [this] { setCrossfade(false); });
            else if (next < clips.size() && clip.endFrame() == clips.at(next).startFrame
                && ((clip.hasVideo() && clips.at(next).hasVideo())
                    || (clip.streams == TimelineProject::Streams::AudioOnly && clips.at(next).streams == clip.streams)))
                menu.addAction(page.tr("Crossfade to Next Clip…"), &page, [this] { setCrossfade(true); });
        }
        if (clip.streams != TimelineProject::Streams::Title)
            menu.addAction(page.tr("Replace Media…"), &page, [this] { replaceClipMedia(); });
        menu.addAction(page.tr("Show Inspector"), &page, [this] {
            showInspector(true);
        });
        menu.addAction(page.tr("Delete Clip"), &page, [this] { removeClip(); });
        menu.exec(point);
    }

    void replaceClipMedia()
    {
        const auto* clip = selectedItem();
        if (!clip)
            return;
        pause();
        const auto file = QFileDialog::getOpenFileName(&page, page.tr("Replace Clip Media"), QFileInfo(clip->sourcePath).path());
        if (file.isEmpty())
            return;
        const auto peer = track->linked ? project.linkedClip(track->activeTrack, track->selectedClip)
            : TimelineProject::ClipLocation{-1, -1};
        int length = 0;
        bool compatible = false;
        if (clip->streams == TimelineProject::Streams::StillImage) {
            compatible = QImageReader(file).canRead();
        } else {
            auto source = openMedia(profile, file);
            const auto* partner = peer.track >= 0 ? &project.tracks().at(peer.track).clips.at(peer.clip) : nullptr;
            const bool needsVideo = clip->hasVideo() || (partner && partner->hasVideo());
            const bool needsAudio = clip->hasAudio() || (partner && partner->hasAudio());
            compatible = source.is_valid() && (!needsVideo || (source.property_exists("video_index") && source.get_int("video_index") >= 0))
                && (!needsAudio || (source.property_exists("audio_index") && source.get_int("audio_index") >= 0));
            if (compatible)
                length = source.get_length();
        }
        if (!compatible || !change(page.tr("Replace media"), [&](TimelineState& edited) {
                return edited.project.replaceSource(edited.activeTrack, edited.selectedClip, file, length, track->linked);
            }))
            status->setText(page.tr("The replacement needs the same streams and enough source footage for the existing edit."));
    }

    void editSpeed()
    {
        pause();
        const auto& clip = activeTrack().clips.at(track->selectedClip);
        bool accepted = false;
        const double value = QInputDialog::getDouble(&page, page.tr("Clip Speed"), page.tr("Speed multiplier (1.0 is normal)"),
            clip.speed, 0.25, 4.0, 2, &accepted, Qt::WindowFlags(), 0.05);
        if (accepted && value != clip.speed && !change(page.tr("Change clip speed"), [this, value](TimelineState& edited) {
                return edited.project.setSpeed(edited.activeTrack, edited.selectedClip, value, track->linked);
            }))
            status->setText(page.tr("The new clip duration does not fit, or a linked track is locked."));
    }

    void editVideo()
    {
        pause();
        const auto transform = TimelineEffectDialogs::editVideo(page, activeTrack().clips.at(track->selectedClip).video);
        if (transform)
            change(page.tr("Crop and position video"), [&](TimelineState& edited) {
                return edited.project.setVideoTransform(edited.activeTrack, edited.selectedClip, *transform);
            });
    }

    void setCrossfade(bool add)
    {
        pause();
        int frames = 0;
        if (add) {
            const auto& clips = activeTrack().clips;
            const int index = track->selectedClip;
            const int limit = qMin(clips.at(index).length(), clips.at(index + 1).length()) - 1;
            if (limit < 1)
                return;
            bool accepted = false;
            const auto& format = project.format();
            const double seconds = QInputDialog::getDouble(&page, page.tr("Crossfade to Next Clip"),
                page.tr("Overlap in seconds. Later clips on this track move earlier."),
                qMin(0.5, format.secondsAtFrame(limit)), format.secondsAtFrame(1), format.secondsAtFrame(limit),
                3, &accepted, Qt::WindowFlags(), 0.05);
            if (!accepted)
                return;
            frames = qMax(1, format.frameAtSeconds(seconds, limit));
        }
        if (!change(add ? page.tr("Add crossfade") : page.tr("Remove crossfade"), [frames](TimelineState& edited) {
                return edited.project.setCrossfade(edited.activeTrack, edited.selectedClip, frames);
            }))
            status->setText(page.tr("A crossfade needs two adjacent, unlinked video clips or two audio-only clips."));
    }

    void editVolume()
    {
        pause();
        const auto clip = activeTrack().clips.at(track->selectedClip);
        const auto format = project.format();
        QDialog dialog(&page);
        dialog.setWindowTitle(page.tr("Clip Volume"));
        QFormLayout form(&dialog);
        QSpinBox volume(&dialog);
        volume.setRange(0, 200);
        volume.setSuffix(QStringLiteral("%"));
        volume.setValue(clip.volume);
        QDoubleSpinBox fadeIn(&dialog), fadeOut(&dialog);
        for (auto* fade : {&fadeIn, &fadeOut}) {
            fade->setRange(0, format.secondsAtFrame(clip.length()));
            fade->setDecimals(3);
            fade->setSingleStep(0.1);
            fade->setSuffix(page.tr(" s"));
        }
        fadeIn.setValue(format.secondsAtFrame(qMin(clip.fadeIn, clip.length())));
        fadeOut.setValue(format.secondsAtFrame(qMin(clip.fadeOut, clip.length())));
        QDialogButtonBox buttons(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
        form.addRow(page.tr("Volume (0% mutes)"), &volume);
        form.addRow(page.tr("Fade in"), &fadeIn);
        form.addRow(page.tr("Fade out"), &fadeOut);
        form.addRow(&buttons);
        QObject::connect(&buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        QObject::connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        if (dialog.exec() == QDialog::Accepted) {
            change(page.tr("Adjust clip audio"), [&](TimelineState& edited) {
                const bool gain = edited.project.setVolume(edited.activeTrack, edited.selectedClip, volume.value());
                const bool fades = edited.project.setFades(edited.activeTrack, edited.selectedClip,
                    format.frameAtSeconds(fadeIn.value(), clip.length()), format.frameAtSeconds(fadeOut.value(), clip.length()));
                return gain || fades;
            });
        }
    }

    void editImage()
    {
        pause();
        const auto clip = activeTrack().clips.at(track->selectedClip);
        QDialog dialog(&page);
        dialog.setWindowTitle(page.tr("Image Size and Position"));
        QFormLayout form(&dialog);
        QDoubleSpinBox x(&dialog), y(&dialog), width(&dialog), height(&dialog), duration(&dialog), rotation(&dialog);
        for (auto* value : {&x, &y, &width, &height}) {
            value->setRange(-200, 400);
            value->setSuffix(QStringLiteral("%"));
        }
        width.setMinimum(0.1);
        height.setMinimum(0.1);
        x.setValue(clip.image.rect.x() * 100);
        y.setValue(clip.image.rect.y() * 100);
        width.setValue(clip.image.rect.width() * 100);
        height.setValue(clip.image.rect.height() * 100);
        duration.setDecimals(3);
        duration.setRange(0.001, project.format().secondsAtFrame(std::numeric_limits<int>::max()));
        duration.setValue(project.format().secondsAtFrame(clip.length()));
        duration.setSuffix(page.tr(" s"));
        rotation.setRange(-180, 180);
        rotation.setSuffix(page.tr("°"));
        rotation.setValue(clip.image.rotation);
        QCheckBox stretch(page.tr("Fill the box by stretching the image"), &dialog);
        stretch.setChecked(clip.image.stretch);
        QDialogButtonBox buttons(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
        form.addRow(page.tr("Left"), &x);
        form.addRow(page.tr("Top"), &y);
        form.addRow(page.tr("Width"), &width);
        form.addRow(page.tr("Height"), &height);
        form.addRow(page.tr("Duration"), &duration);
        form.addRow(page.tr("Rotation"), &rotation);
        form.addRow(&stretch);
        form.addRow(&buttons);
        QObject::connect(&buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        QObject::connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        if (dialog.exec() != QDialog::Accepted)
            return;

        const TimelineProject::ImageTransform transform{
            QRectF(x.value() / 100, y.value() / 100, width.value() / 100, height.value() / 100), stretch.isChecked(), rotation.value()};
        const int durationFrames = qMax(1, project.format().frameAtSeconds(duration.value(), std::numeric_limits<int>::max()));
        if (durationFrames == clip.length() && transform == clip.image)
            return;
        const bool changed = change(page.tr("Edit image"), [&](TimelineState& edited) {
            return edited.project.setImageTransform(edited.activeTrack, edited.selectedClip, transform, durationFrames);
        });
        if (!changed)
            status->setText(page.tr("That image duration does not fit on this track."));
    }

    void removeClip()
    {
        auto selection = track->selectedGroup;
        if (selection.size() > 1) {
            if (track->linked) {
                const auto chosen = selection;
                for (const auto& item : chosen) {
                    const auto peer = project.linkedClip(item.track, item.clip);
                    if (peer.track >= 0 && std::none_of(selection.cbegin(), selection.cend(), [&](const auto& at) {
                            return at.track == peer.track && at.clip == peer.clip;
                        }))
                        selection.append(peer);
                }
            }
            // Erase from the end of each lane so its earlier clip indexes stay valid.
            std::sort(selection.begin(), selection.end(), [](const auto& a, const auto& b) {
                return a.track == b.track ? a.clip > b.clip : a.track > b.track;
            });
            change(page.tr("Delete selected clips"), [&](TimelineState& edited) {
                for (const auto& item : selection) {
                    if (!edited.project.remove(item.track, item.clip))
                        return false;
                }
                edited.selectedClip = -1;
                return true;
            });
            return;
        }
        change(page.tr("Delete clip"), [this](TimelineState& edited) {
            if (!edited.project.remove(edited.activeTrack, edited.selectedClip, track->ripple, track->linked, track->syncRipple))
                return false;
            edited.selectedClip = -1;
            return true;
        });
    }

    void moveClip(int from, int clip, int target, int start)
    {
        // This is the only point where a drag changes the model, so one drop is one undo step.
        change(page.tr("Move clip"), [&](TimelineState& edited) {
            const int inserted = edited.project.move(from, clip, target, start, track->linked);
            if (inserted < 0)
                return false;
            edited.activeTrack = target;
            edited.selectedClip = inserted;
            return true;
        });
    }

    void moveClips(const QList<TimelineProject::ClipLocation>& members, int tracks, int frames)
    {
        change(page.tr("Move selected clips"), [&](TimelineState& edited) {
            edited.group = edited.project.moveGroup(members, tracks, frames);
            if (edited.group.isEmpty())
                return false;
            edited.activeTrack = edited.group.first().track;
            edited.selectedClip = edited.group.first().clip;
            return true;
        }, true);
    }

    static void frameShown(mlt_properties, void* self, mlt_event_data event)
    {
        // SDL calls this off the GUI thread. Only the queued lambda touches any Qt widgets.
        auto& session = *static_cast<Session*>(self);
        const auto frame = mlt_event_data_to_frame(event);
        if (!frame)
            return;
        const int position = mlt_frame_get_position(frame);
        const auto epoch = session.generation.load();
        QImage image = previewImage(frame, session.playbackSize);
        const auto props = MLT_FRAME_PROPERTIES(frame);
        // SDL has already consumed and cached the mixed audio for this frame.
        const auto peaks = stereoPeaks(mlt_properties_get_data(props, "audio", nullptr),
            static_cast<mlt_audio_format>(mlt_properties_get_int(props, "audio_format")),
            mlt_properties_get_int(props, "audio_samples"), mlt_properties_get_int(props, "audio_channels"));
        QMetaObject::invokeMethod(&session.page, [&session, epoch, position, peaks, image = std::move(image)] {
            if (!session.playing || epoch != session.generation.load())
                return;
            session.monitor->present(image);
            for (int channel = 0; channel < 2; ++channel) {
                const int level = qRound(qBound(0.0, 60.0 + 20 * std::log10(qMax(0.001f, peaks[channel])), 60.0));
                auto* meter = session.meters[channel];
                meter->setValue(qMax(level, meter->value() - 3));
                const bool clipped = peaks[channel] >= 0.999f || (meter->property("clipped").toBool() && meter->value() >= 53);
                if (meter->property("clipped").toBool() != clipped) {
                    meter->setProperty("clipped", clipped);
                    meter->setStyleSheet(clipped ? QStringLiteral("QProgressBar::chunk { background: #e56059; }") : QString{});
                }
            }
            session.track->playhead = position;
            session.track->update();
            const auto range = session.project.range();
            if (session.loopAction->isChecked() && range.complete() && position >= range.out - 1) {
                session.pause();
                session.seek(range.in);
                session.start();
            } else if (position >= session.project.frameCount() - 1) {
                session.pause();
            }
        }, Qt::QueuedConnection);
    }

    void start()
    {
        if (!sequence)
            return;
        if (!playback) {
            auto output = std::make_unique<Mlt::Consumer>(profile, "sdl2_audio");
            if (!output->is_valid() || output->connect(*sequence) != 0) {
                status->setText(page.tr("Could not open the timeline audio output."));
                return;
            }
            // Begin after one buffered frame. Render RGBA once for the Qt preview.
            output->set("real_time", 1);
            output->set("buffer", 4);
            output->set("prefill", 1);
            output->set("audio_buffer", 1024);
            output->set("mlt_image_format", "rgba");
            // The callback registration lives in the consumer's MLT-owned properties.
            if (!mlt_events_listen(output->get_properties(), this, "consumer-frame-show", frameShown)) {
                status->setText(page.tr("Could not attach timeline preview."));
                return;
            }
            playback = std::move(output);
        }
        const int divisor = previewQuality->currentData().toInt();
        playbackSize = QSize(qMax(2, profile.width() / divisor / 2 * 2),
                             qMax(2, profile.height() / divisor / 2 * 2));
        playback->set("width", playbackSize.width());
        playback->set("height", playbackSize.height());
        const int last = project.frameCount() - 1;
        const auto range = project.range();
        int from = track->playhead >= last ? 0 : track->playhead;
        if (loopAction->isChecked() && range.complete()
            && (track->playhead < range.in || track->playhead >= range.out - 1))
            from = range.in;
        sequence->seek(from);
        sequence->set_speed(1.0);
        if (playback->start() != 0) {
            status->setText(page.tr("Could not start timeline playback."));
            return;
        }
        playing = true;
        monitor->showImageControls();
        updatePlayButton();
        refreshInspector();
    }

    void exportFile()
    {
        if (exportThread || !sequence)
            return;
        pause();
        const bool captions = std::any_of(project.tracks().cbegin(), project.tracks().cend(), [](const auto& track) {
            return std::any_of(track.clips.cbegin(), track.clips.cend(), [](const auto& clip) { return clip.caption; });
        });
        const auto settings = exportSettings(page, project.format(), project.range().complete(), captions);
        if (!settings)
            return;
        const QString extension = QString::fromLatin1(settings->format.extension);
        const auto path = exportDestination(settings->format.audioOnly() ? page.tr("Export WAV Mix") : page.tr("Export Video"),
            extension, settings->format.audioOnly() ? page.tr("WAV audio (*.wav)")
                                                    : page.tr("%1 video (*.%2)").arg(extension.toUpper(), extension));
        if (path.isEmpty())
            return;
        startExport(path, [options = *settings](const TimelineProject& snapshot, const QString& file, const auto& progress) {
            return renderExport(snapshot, options, file, progress);
        });
    }

public:
    void exportFrame()
    {
        if (exportThread || !sequence)
            return;
        pause();
        const int frame = track->playhead;
        const auto path = exportDestination(page.tr("Export Current Frame as PNG"), QStringLiteral("png"), page.tr("PNG image (*.png)"));
        if (!path.isEmpty()) {
            startExport(path, [frame](const TimelineProject& snapshot, const QString& file, const auto&) {
                return TimelineExport::renderPng(snapshot, frame, file);
            });
        }
    }

private:
    QString exportDestination(const QString& title, const QString& extension, const QString& filter)
    {
        QString path = QFileDialog::getSaveFileName(&page, title, {}, filter, nullptr, QFileDialog::DontConfirmOverwrite);
        if (path.isEmpty())
            return {};
        if (!path.endsWith(QStringLiteral(".") + extension, Qt::CaseInsensitive))
            path += QStringLiteral(".") + extension;
        if (QFileInfo::exists(path)) {
            status->setText(page.tr("Choose a new filename for the export."));
            return {};
        }
        return path;
    }

    void startExport(const QString& path, auto render)
    {
        status->setText(page.tr("Exporting…"));
        // Editing can continue while the worker renders this independent project snapshot.
        const TimelineProject snapshot = project;
        exportThread = QThread::create([this, snapshot, render, path] {
            const QString error = render(snapshot, path, [this](int percent) {
                QMetaObject::invokeMethod(&page, [this, percent] {
                    status->setText(percent < 0 ? page.tr("Preparing HDR sources for SDR…") : page.tr("Exporting %1%…").arg(percent));
                }, Qt::QueuedConnection);
            });
            QMetaObject::invokeMethod(&page, [this, error, path] {
                status->setText(error.isEmpty() ? page.tr("Exported %1").arg(QFileInfo(path).fileName()) : error);
            }, Qt::QueuedConnection);
        });
        QObject::connect(exportThread, &QThread::finished, &page, [this] {
            exportThread->deleteLater();
            exportThread = nullptr;
            updateButtons();
        });
        updateButtons();
        exportThread->start();
    }

    TimelineWorkspace& page;
    // Members are destroyed in reverse order. Keep the plugin factory alive until both graphs are gone.
    MltRuntime runtime;
    Mlt::Profile profile;
    QHash<QString, QSize> imageSizes;
    QCache<int, QImage> previewCache{64 * 1024 * 1024};
    std::unique_ptr<Mlt::Producer> sequence;
    std::unique_ptr<Mlt::Consumer> playback;
    QSize playbackSize;
    std::atomic<unsigned> generation = 0;
    bool playing = false;
    TimelineProject project;
    QUndoStack undo;
    QString projectPath;
    QDateTime projectModifiedAt;
    QString recoveryDirectory;
    QString recoveryFile;
    bool recoveredProject = false;
    std::unique_ptr<QLockFile> recoveryLock;
    QTimer autosaveTimer;
    Preview* monitor = nullptr;
    QSplitter* monitorRow = nullptr;
    TimelineInspector* inspector = nullptr;
    QPushButton* inspectorButton = nullptr;
    QList<QPair<int, TimelineProject::Clip>> clipClipboard;
    int clipboardStart = 0;
    int clipboardTrack = 0;
    QLabel* status = nullptr;
    TimelineScrollArea* trackScroll = nullptr;
    TrackView* track = nullptr;
    QPushButton* play = nullptr;
    QPushButton* detach = nullptr;
    std::array<QProgressBar*, 2> meters{};
    QSlider* zoomSlider = nullptr;
    QLabel* zoomLabel = nullptr;
    QComboBox* previewQuality = nullptr;
    QAction* loopAction = nullptr;
    QAction* proxyAction = nullptr;
    QAction* recordingAction = nullptr;
    TimelineVoice voice;
    int recordingFrame = 0;
    QThread* proxyThread = nullptr;
    QThread* thumbnailThread = nullptr;
    QPushButton* exportButton = nullptr;
    QThread* exportThread = nullptr;
    QThread* waveThread = nullptr;
};

TimelineWorkspace::TimelineWorkspace(QWidget* parent, const QString& startupProject)
    : QWidget(parent), session(std::make_unique<Session>(*this, startupProject))
{}

TimelineWorkspace::~TimelineWorkspace() = default;

void TimelineWorkspace::pause()
{
    session->pause();
}

void TimelineWorkspace::importMedia()
{
    if (isEnabled())
        session->importMedia();
}

void TimelineWorkspace::newProject() { session->newProject(); }
void TimelineWorkspace::openProject() { session->openProject(); }
void TimelineWorkspace::openProjectPath(const QString& path) { session->openProjectPath(path); }
QStringList TimelineWorkspace::recentProjects() const { return session->recentProjects(); }
void TimelineWorkspace::saveProject() { session->saveProject(); }
void TimelineWorkspace::saveProjectAs() { session->saveProject(true); }
void TimelineWorkspace::archiveProject() { session->archiveProject(); }
void TimelineWorkspace::recoverProject() { session->recoverProject(); }
void TimelineWorkspace::relinkMissingMedia() { session->relinkMissingMedia(); }
void TimelineWorkspace::relinkFolder() { session->relinkFolder(); }
void TimelineWorkspace::exportFrame() { session->exportFrame(); }
bool TimelineWorkspace::canCloseProject() { return session->canCloseProject(); }

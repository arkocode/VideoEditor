#include "TimelineInspector.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFileInfo>
#include <QFormLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QTabWidget>
#include <QVBoxLayout>

#include <array>
#include <optional>

struct TimelineInspector::Controls
{
    explicit Controls(TimelineInspector& panel) : panel(panel) {}

    TimelineInspector& panel;
    std::optional<TimelineProject::Clip> clip;
    int playhead = 0;
    double fps = 25;
    bool filling = false;
    QLabel* name = nullptr;
    QTabWidget* tabs = nullptr;
    QWidget* transform = nullptr;
    QWidget* effects = nullptr;
    QWidget* audio = nullptr;
    QWidget* text = nullptr;
    QCheckBox *motionOn = nullptr, *colorOn = nullptr, *filtersOn = nullptr;
    QComboBox *easing = nullptr, *motionPreset = nullptr, *colorPreset = nullptr, *titlePreset = nullptr;
    QComboBox* keys = nullptr;
    QSpinBox* gain = nullptr;
    QSpinBox* presetStrength = nullptr;
    QDoubleSpinBox* presetLength = nullptr;
    QDoubleSpinBox *fadeIn = nullptr, *fadeOut = nullptr;
    QPushButton *saveKey = nullptr, *deleteKey = nullptr;
    std::array<QDoubleSpinBox*, 5> motion{};
    std::array<QSpinBox*, 8> values{};
    std::array<QCheckBox*, 3> filterOn{};

    QFormLayout* tab(QWidget*& content, const QString& title)
    {
        auto* scroll = new QScrollArea(tabs);
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setWidgetResizable(true);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        content = new QWidget(scroll);
        scroll->setWidget(content);
        tabs->addTab(scroll, title);
        auto* form = new QFormLayout(content);
        form->setRowWrapPolicy(QFormLayout::WrapLongRows);
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        form->setContentsMargins(10, 8, 10, 8);
        form->setHorizontalSpacing(8);
        return form;
    }

    int sourceFrame() const { return clip->inFrame + qBound(0, playhead - clip->startFrame, clip->length() - 1); }
    bool inClip() const { return clip && playhead >= clip->startFrame && playhead < clip->endFrame(); }

    void setKey(bool remove)
    {
        if (filling || !inClip() || !panel.applyEffects)
            return;
        auto options = clip->effects;
        auto& keys = options.keys;
        const int frame = sourceFrame();
        auto at = std::lower_bound(keys.begin(), keys.end(), frame, [](const auto& key, int time) { return key.frame < time; });
        if (remove) {
            if (at != keys.end() && at->frame == frame)
                keys.erase(at);
        } else {
            const TimelineLook::Key key{frame, {motion[0]->value() / 100, motion[1]->value() / 100,
                motion[2]->value() / 100, motion[3]->value(), motion[4]->value() / 100},
                static_cast<TimelineLook::Easing>(easing->currentIndex())};
            if (at == keys.end() || at->frame != frame)
                keys.insert(at, key);
            else
                *at = key;
        }
        panel.applyEffects(options);
    }

    void applyMotion(int preset)
    {
        if (!clip || !panel.applyEffects || preset == 0)
            return;
        using TimelineLook::Easing;
        using TimelineLook::Motion;
        const int first = clip->inFrame;
        const int last = clip->outFrame - 1;
        if (last == first)
            return;
        const int length = qBound(1, qRound(fps * presetLength->value()), last - first);
        const double strength = presetStrength->value() / 100.0;
        Motion from, to;
        int start = first, end = first + length;
        switch (preset) {
        case 1: from.opacity = 1 - strength; break;
        case 2: to.opacity = 1 - strength; start = last - length; end = last; break;
        case 3: from.x = -strength; break;
        case 4: from.x = strength; break;
        case 5: from.y = -strength; break;
        case 6: from.y = strength; break;
        case 7: from.scale = 1 - 0.65 * strength; from.opacity = 1 - strength; break;
        case 8: end = presetLength->value() == 0 ? last : end; to.scale = 1 + 0.18 * strength; break;
        case 9: end = presetLength->value() == 0 ? last : end;
            from.x = -0.07 * strength; from.scale = 1 + 0.1 * strength; to.x = 0.07 * strength; to.scale = 1 + 0.25 * strength; break;
        default: return;
        }
        auto options = clip->effects;
        options.motionEnabled = true;
        options.keys = {{start, from, preset <= 7 ? Easing::Out : Easing::InOut}, {end, to, Easing::Linear}};
        panel.applyEffects(options);
    }

    void applyColor(int preset)
    {
        if (!clip || !panel.applyEffects)
            return;
        auto e = clip->effects;
        e.colorEnabled = true;
        e.exposure = 0;
        e.contrast = preset == 3 ? 15 : 0;
        e.saturation = preset == 3 ? -100 : 0;
        e.temperature = preset == 1 ? 28 : preset == 2 ? -28 : 0;
        e.tint = 0;
        panel.applyEffects(e);
    }

    void applyLookControls()
    {
        if (!clip || filling || !panel.applyEffects)
            return;
        auto e = clip->effects;
        e.motionEnabled = motionOn->isChecked();
        e.colorEnabled = colorOn->isChecked();
        e.filtersEnabled = filtersOn->isChecked();
        e.exposure = values[0]->value();
        e.contrast = values[1]->value();
        e.saturation = values[2]->value();
        e.temperature = values[3]->value();
        e.tint = values[4]->value();
        e.blur = values[5]->value();
        e.sharpen = values[6]->value();
        e.vignette = values[7]->value();
        e.blurEnabled = filterOn[0]->isChecked();
        e.sharpenEnabled = filterOn[1]->isChecked();
        e.vignetteEnabled = filterOn[2]->isChecked();
        panel.applyEffects(e);
    }

    void changeKey(int direction)
    {
        if (!clip || !panel.seek)
            return;
        int destination = direction < 0 ? -1 : clip->length();
        const int here = playhead - clip->startFrame;
        for (const auto& key : clip->effects.keys) {
            const int at = key.frame - clip->inFrame;
            if (at >= 0 && at < clip->length() && ((direction < 0 && at < here && at > destination)
                || (direction > 0 && at > here && at < destination)))
                destination = at;
        }
        if (destination >= 0 && destination < clip->length())
            panel.seek(clip->startFrame + destination);
    }

    void moveKey()
    {
        if (!inClip() || !panel.applyEffects || keys->currentIndex() < 0)
            return;
        auto e = clip->effects;
        const int from = keys->currentData().toInt();
        const int to = sourceFrame();
        if (from == to || std::any_of(e.keys.cbegin(), e.keys.cend(), [to](const auto& k) { return k.frame == to; }))
            return;
        const auto key = std::find_if(e.keys.begin(), e.keys.end(), [from](const auto& k) { return k.frame == from; });
        if (key == e.keys.end())
            return;
        key->frame = to;
        std::sort(e.keys.begin(), e.keys.end(), [](const auto& a, const auto& b) { return a.frame < b.frame; });
        panel.applyEffects(e);
    }
};

TimelineInspector::TimelineInspector(QWidget* parent)
    : QWidget(parent), controls(std::make_unique<Controls>(*this))
{
    auto& c = *controls;
    setAccessibleName(tr("Clip inspector"));
    setObjectName(QStringLiteral("clipInspector"));
    setStyleSheet(QStringLiteral(
        "QWidget#clipInspector, QWidget#clipInspector QScrollArea > QWidget > QWidget { background: #17212d; }"
        "QWidget#clipInspector QTabWidget::pane { border: 1px solid #314156; }"
        "QWidget#clipInspector QTabBar::tab { background: #202d3d; color: #c9d8e9; padding: 5px 7px; }"
        "QWidget#clipInspector QTabBar::tab:selected { background: #284956; color: #e8faf6; }"
        "QWidget#clipInspector QPushButton { background: #263648; color: #e0ecf7; border: 1px solid #3a526a;"
        " border-radius: 4px; padding: 4px; }"
        "QWidget#clipInspector QPushButton:hover { background: #344c63; }"
        "QWidget#clipInspector QPushButton:disabled { color: #8695a7; }"
        "QWidget#clipInspector QScrollBar:vertical { width: 9px; background: #182332; border: 0; }"
        "QWidget#clipInspector QScrollBar::handle:vertical { background: #526882; min-height: 22px; border-radius: 3px; }"
        "QWidget#clipInspector QScrollBar::add-line:vertical, QWidget#clipInspector QScrollBar::sub-line:vertical { height: 0px; }"));
    setMinimumWidth(264);
    setMaximumWidth(322);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(2, 0, 0, 0);
    c.name = new QLabel(tr("Select a clip"), this);
    c.name->setWordWrap(true);
    layout->addWidget(c.name);
    c.tabs = new QTabWidget(this);
    layout->addWidget(c.tabs, 1);

    auto* transform = c.tab(c.transform, tr("Motion"));
    auto* crop = new QPushButton(tr("Crop, size and position…"), c.transform);
    QObject::connect(crop, &QPushButton::clicked, this, [this] { if (editTransform) editTransform(); });
    transform->addRow(crop);
    c.motionOn = new QCheckBox(tr("Enable animation"), c.transform);
    transform->addRow(c.motionOn);
    c.motionPreset = new QComboBox(c.transform);
    c.motionPreset->setPlaceholderText(tr("Choose a motion preset"));
    c.motionPreset->addItems({tr("Motion preset"), tr("Fade in"), tr("Fade out"), tr("Slide from left"), tr("Slide from right"),
                              tr("Slide from top"), tr("Slide from bottom"), tr("Pop in"), tr("Slow zoom"), tr("Pan and zoom")});
    c.motionPreset->setToolTip(tr("Replaces the clip’s motion keyframes. Edit the values and duration at each keyframe."));
    transform->addRow(c.motionPreset);
    c.presetLength = new QDoubleSpinBox(c.transform);
    c.presetLength->setRange(0, 60);
    c.presetLength->setValue(0.6);
    c.presetLength->setSuffix(QStringLiteral(" s"));
    c.presetLength->setSpecialValueText(tr("Whole clip for zoom"));
    transform->addRow(tr("Preset duration"), c.presetLength);
    c.presetStrength = new QSpinBox(c.transform);
    c.presetStrength->setRange(1, 100);
    c.presetStrength->setValue(100);
    c.presetStrength->setSuffix(QStringLiteral(" %"));
    transform->addRow(tr("Preset strength"), c.presetStrength);
    const QStringList motionLabels{tr("Horizontal offset (%)"), tr("Vertical offset (%)"), tr("Scale (%)"), tr("Rotation (°)"), tr("Opacity (%)")};
    const std::array<int, 5> minima{-200, -200, 5, -1440, 0};
    const std::array<int, 5> maxima{200, 200, 600, 1440, 100};
    for (qsizetype i = 0; i < static_cast<qsizetype>(c.motion.size()); ++i) {
        auto* field = new QDoubleSpinBox(c.transform);
        field->setRange(minima[i], maxima[i]);
        field->setDecimals(1);
        field->setKeyboardTracking(false);
        c.motion[i] = field;
        transform->addRow(motionLabels.at(i), field);
    }
    c.easing = new QComboBox(c.transform);
    c.easing->addItems({tr("Linear"), tr("Ease in"), tr("Ease out"), tr("Ease in and out")});
    transform->addRow(tr("Ease to next key"), c.easing);
    c.saveKey = new QPushButton(tr("Set keyframe"), c.transform);
    c.deleteKey = new QPushButton(tr("Remove key"), c.transform);
    transform->addRow(c.saveKey, c.deleteKey);
    auto* previous = new QPushButton(tr("Previous key"), c.transform);
    auto* next = new QPushButton(tr("Next key"), c.transform);
    transform->addRow(previous, next);
    c.keys = new QComboBox(c.transform);
    auto* move = new QPushButton(tr("Move to playhead"), c.transform);
    move->setToolTip(tr("Choose a keyframe to move. The playhead must be inside the clip at an unused frame."));
    transform->addRow(c.keys, move);
    auto* resetMotion = new QPushButton(tr("Clear all keys"), c.transform);
    transform->addRow(resetMotion);
    QObject::connect(c.saveKey, &QPushButton::clicked, this, [&c] { c.setKey(false); });
    QObject::connect(c.deleteKey, &QPushButton::clicked, this, [&c] { c.setKey(true); });
    QObject::connect(previous, &QPushButton::clicked, this, [&c] { c.changeKey(-1); });
    QObject::connect(next, &QPushButton::clicked, this, [&c] { c.changeKey(1); });
    QObject::connect(move, &QPushButton::clicked, this, [&c] { c.moveKey(); });
    QObject::connect(c.motionPreset, &QComboBox::activated, this, [&c](int index) { c.applyMotion(index); });
    QObject::connect(resetMotion, &QPushButton::clicked, this, [this, &c] {
        if (!c.clip || !applyEffects)
            return;
        auto e = c.clip->effects;
        e.keys.clear();
        applyEffects(e);
    });

    auto* effects = c.tab(c.effects, tr("Effects"));
    c.colorPreset = new QComboBox(c.effects);
    c.colorPreset->setObjectName(QStringLiteral("colorPreset"));
    c.colorPreset->setPlaceholderText(tr("Choose color preset"));
    c.colorPreset->addItems({tr("Reset color"), tr("Warm"), tr("Cool"), tr("Black & white")});
    effects->addRow(tr("Color preset"), c.colorPreset);
    c.colorOn = new QCheckBox(tr("Enable color correction"), c.effects);
    c.filtersOn = new QCheckBox(tr("Enable filters"), c.effects);
    effects->addRow(c.colorOn);
    const QStringList labels{tr("Exposure"), tr("Contrast"), tr("Saturation"), tr("Temperature"), tr("Tint"),
                             tr("Blur"), tr("Sharpen"), tr("Vignette")};
    for (qsizetype i = 0; i < static_cast<qsizetype>(c.values.size()); ++i) {
        if (i == 5)
            effects->addRow(c.filtersOn);
        auto* field = new QSpinBox(c.effects);
        field->setRange(i < 5 ? -100 : 0, 100);
        field->setKeyboardTracking(false);
        c.values[i] = field;
        if (i < 5) {
            effects->addRow(labels.at(i), field);
        } else {
            auto* enabled = new QCheckBox(labels.at(i), c.effects);
            enabled->setToolTip(tr("Enable %1").arg(labels.at(i).toLower()));
            enabled->setAccessibleName(enabled->toolTip());
            c.filterOn[i - 5] = enabled;
            effects->addRow(enabled, field);
            QObject::connect(enabled, &QCheckBox::toggled, this, [&c] { c.applyLookControls(); });
        }
        QObject::connect(field, &QSpinBox::valueChanged, this, [&c] { c.applyLookControls(); });
    }
    for (auto* check : {c.motionOn, c.colorOn, c.filtersOn})
        QObject::connect(check, &QCheckBox::toggled, this, [&c] { c.applyLookControls(); });
    QObject::connect(c.colorPreset, &QComboBox::activated, this, [&c](int index) { c.applyColor(index); });
    auto* clear = new QPushButton(tr("Reset filters"), c.effects);
    effects->addRow(clear);
    QObject::connect(clear, &QPushButton::clicked, this, [this, &c] {
        if (c.clip && applyEffects) {
            auto e = c.clip->effects;
            e.blur = e.sharpen = e.vignette = 0;
            applyEffects(e);
        }
    });

    auto* audio = c.tab(c.audio, tr("Audio"));
    c.gain = new QSpinBox(c.audio);
    c.gain->setRange(0, 200);
    c.gain->setSuffix(QStringLiteral(" %"));
    c.gain->setKeyboardTracking(false);
    c.fadeIn = new QDoubleSpinBox(c.audio);
    c.fadeOut = new QDoubleSpinBox(c.audio);
    audio->addRow(tr("Clip gain"), c.gain);
    audio->addRow(tr("Fade in"), c.fadeIn);
    audio->addRow(tr("Fade out"), c.fadeOut);
    const auto commitAudio = [this, &c] {
        if (!c.filling && c.clip && applyAudio)
            applyAudio(c.gain->value(), qRound(c.fadeIn->value() * c.fps), qRound(c.fadeOut->value() * c.fps));
    };
    QObject::connect(c.gain, &QSpinBox::valueChanged, this, commitAudio);
    for (auto* field : {c.fadeIn, c.fadeOut}) {
        field->setDecimals(3);
        field->setSuffix(QStringLiteral(" s"));
        field->setKeyboardTracking(false);
        QObject::connect(field, &QDoubleSpinBox::valueChanged, this, commitAudio);
    }

    auto* text = c.tab(c.text, tr("Text"));
    auto* style = new QPushButton(tr("Edit text and style…"), c.text);
    QObject::connect(style, &QPushButton::clicked, this, [this] { if (editText) editText(); });
    text->addRow(style);
    c.titlePreset = new QComboBox(c.text);
    c.titlePreset->setPlaceholderText(tr("Choose a title preset"));
    c.titlePreset->addItems({tr("Choose a title preset"), tr("Lower third"), tr("Centered title"), tr("End card")});
    text->addRow(c.titlePreset);
    QObject::connect(c.titlePreset, &QComboBox::activated, this, [this](int preset) {
        if (preset > 0 && applyTitlePreset)
            applyTitlePreset(preset);
    });
    showClip(nullptr, 0, false, 25);
}

TimelineInspector::~TimelineInspector() = default;

void TimelineInspector::showClip(const TimelineProject::Clip* clip, int playhead, bool editable, double fps)
{
    auto& c = *controls;
    c.filling = true;
    c.clip = clip ? std::optional<TimelineProject::Clip>(*clip) : std::nullopt;
    c.playhead = playhead;
    c.fps = fps;
    c.tabs->setEnabled(clip && editable);
    c.name->setText(clip ? (clip->title.isEmpty() ? QFileInfo(clip->sourcePath).fileName() : clip->title) : tr("Select a clip"));
    if (clip) {
        const bool picture = clip->hasVideo() || clip->isOverlay();
        c.tabs->setTabVisible(0, picture);
        c.tabs->setTabVisible(1, picture);
        c.tabs->setTabVisible(2, clip->hasAudio());
        c.tabs->setTabVisible(3, clip->streams == TimelineProject::Streams::Title);
        const auto& e = clip->effects;
        c.motionOn->setChecked(e.motionEnabled);
        c.colorOn->setChecked(e.colorEnabled);
        c.filtersOn->setChecked(e.filtersEnabled);
        c.filterOn[0]->setChecked(e.blurEnabled);
        c.filterOn[1]->setChecked(e.sharpenEnabled);
        c.filterOn[2]->setChecked(e.vignetteEnabled);
        const std::array<int, 8> values{e.exposure, e.contrast, e.saturation, e.temperature, e.tint, e.blur, e.sharpen, e.vignette};
        for (size_t i = 0; i < values.size(); ++i)
            c.values[i]->setValue(values[i]);
        for (auto* presets : {c.motionPreset, c.colorPreset, c.titlePreset})
            presets->setCurrentIndex(-1);
        const auto frame = qBound(clip->inFrame, c.sourceFrame(), clip->outFrame - 1);
        auto applied = e;
        applied.motionEnabled = true;
        const auto m = TimelineLook::motionAt(applied, frame);
        const std::array<double, 5> motion{m.x * 100, m.y * 100, m.scale * 100, m.rotation, m.opacity * 100};
        for (size_t i = 0; i < motion.size(); ++i)
            c.motion[i]->setValue(motion[i]);
        const auto key = std::find_if(e.keys.cbegin(), e.keys.cend(), [frame](const auto& item) { return item.frame == frame; });
        c.easing->setCurrentIndex(key == e.keys.cend() ? 0 : static_cast<int>(key->easing));
        const int activeKey = c.keys->currentIndex() >= 0 ? c.keys->currentData().toInt() : -1;
        c.keys->clear();
        for (const auto& entry : e.keys) {
            if (entry.frame >= clip->inFrame && entry.frame < clip->outFrame)
                c.keys->addItem(tr("Key %1 s").arg((entry.frame - clip->inFrame) / fps, 0, 'f', 2), entry.frame);
        }
        if (const int chosen = c.keys->findData(activeKey); chosen >= 0)
            c.keys->setCurrentIndex(chosen);
        c.saveKey->setEnabled(c.inClip());
        c.deleteKey->setEnabled(c.inClip() && key != e.keys.cend());
        c.gain->setValue(clip->volume);
        c.fadeIn->setMaximum(clip->length() / fps);
        c.fadeOut->setMaximum(clip->length() / fps);
        c.fadeIn->setValue(clip->fadeIn / fps);
        c.fadeOut->setValue(clip->fadeOut / fps);
    }
    c.filling = false;
}

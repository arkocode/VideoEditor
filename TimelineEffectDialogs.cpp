#include "TimelineEffectDialogs.h"

#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFontComboBox>
#include <QFormLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSpinBox>

namespace TimelineEffectDialogs {
namespace {

void connectButtons(QDialog& dialog, QFormLayout& form, QDialogButtonBox& buttons)
{
    form.addRow(&buttons);
    QObject::connect(&buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
}

void connectColor(QDialog& dialog, QPushButton& button, quint32& color)
{
    const auto refresh = [&button, &color] { button.setText(QColor::fromRgba(color).name(QColor::HexArgb)); };
    refresh();
    QObject::connect(&button, &QPushButton::clicked, &dialog, [&dialog, &button, &color, refresh] {
        const auto picked = QColorDialog::getColor(QColor::fromRgba(color), &dialog, button.accessibleName(),
                                                  QColorDialog::ShowAlphaChannel);
        if (picked.isValid()) {
            color = picked.rgba();
            refresh();
        }
    });
}

} // namespace

std::optional<Title> editTitle(QWidget& parent, const Title& current)
{
    QDialog dialog(&parent);
    dialog.setObjectName(QStringLiteral("titleStyle"));
    dialog.setWindowTitle(current.text.isEmpty() ? QObject::tr("Add Title") : QObject::tr("Edit Title"));
    QFormLayout form(&dialog);
    QPlainTextEdit text(current.text, &dialog);
    text.setAccessibleName(QObject::tr("Title text"));
    text.setTabChangesFocus(true);
    QFontComboBox font(&dialog);
    font.setCurrentFont(current.style.family.isEmpty() ? parent.font() : QFont(current.style.family));
    QSpinBox size(&dialog);
    size.setRange(12, 200);
    size.setValue(current.style.size);
    size.setSuffix(QObject::tr(" px"));
    QCheckBox bold(QObject::tr("Bold"), &dialog);
    bold.setChecked(current.style.bold);
    QCheckBox italic(QObject::tr("Italic"), &dialog);
    italic.setChecked(current.style.italic);
    QComboBox alignment(&dialog);
    alignment.addItems({QObject::tr("Left"), QObject::tr("Center"), QObject::tr("Right")});
    alignment.setCurrentIndex(current.style.alignment);

    quint32 foreground = current.style.textColor;
    quint32 background = current.style.backgroundColor;
    QPushButton textColor(&dialog), backgroundColor(&dialog);
    textColor.setAccessibleName(QObject::tr("Text color"));
    backgroundColor.setAccessibleName(QObject::tr("Background color"));
    connectColor(dialog, textColor, foreground);
    connectColor(dialog, backgroundColor, background);
    form.addRow(QObject::tr("Text"), &text);
    form.addRow(QObject::tr("Font"), &font);
    form.addRow(QObject::tr("Size"), &size);
    form.addRow(&bold, &italic);
    form.addRow(QObject::tr("Alignment"), &alignment);
    form.addRow(QObject::tr("Text color"), &textColor);
    form.addRow(QObject::tr("Background color"), &backgroundColor);

    QDialogButtonBox buttons(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    connectButtons(dialog, form, buttons);
    const auto update = [&] { buttons.button(QDialogButtonBox::Ok)->setEnabled(!text.toPlainText().trimmed().isEmpty()); };
    QObject::connect(&text, &QPlainTextEdit::textChanged, &dialog, update);
    update();
    text.setFocus();
    if (dialog.exec() != QDialog::Accepted || text.toPlainText().trimmed().isEmpty())
        return std::nullopt;
    return Title{text.toPlainText(), {font.currentFont().family(), size.value(), foreground, background,
                                    bold.isChecked(), italic.isChecked(), alignment.currentIndex()}};
}

std::optional<TimelineProject::VideoTransform> editVideo(QWidget& parent, const TimelineProject::VideoTransform& current)
{
    QDialog dialog(&parent);
    dialog.setObjectName(QStringLiteral("videoTransform"));
    dialog.setWindowTitle(QObject::tr("Video Crop and Position"));
    QFormLayout form(&dialog);
    QDoubleSpinBox left(&dialog), top(&dialog), right(&dialog), bottom(&dialog), x(&dialog), y(&dialog), scale(&dialog);
    const auto field = [&](const QString& name, QDoubleSpinBox& input, double value, int minimum, int maximum) {
        input.setRange(minimum, maximum);
        input.setSuffix(QStringLiteral(" %"));
        input.setValue(value * 100);
        form.addRow(name, &input);
    };
    field(QObject::tr("Crop left"), left, current.cropLeft, 0, 95);
    field(QObject::tr("Crop top"), top, current.cropTop, 0, 95);
    field(QObject::tr("Crop right"), right, current.cropRight, 0, 95);
    field(QObject::tr("Crop bottom"), bottom, current.cropBottom, 0, 95);
    field(QObject::tr("Horizontal position"), x, current.x, -100, 100);
    field(QObject::tr("Vertical position"), y, current.y, -100, 100);
    field(QObject::tr("Scale"), scale, current.scale, 10, 400);
    QLabel warning(QObject::tr("Leave at least 5% of the image along each axis."), &dialog);
    form.addRow(&warning);
    QDialogButtonBox buttons(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    connectButtons(dialog, form, buttons);
    auto* reset = buttons.addButton(QObject::tr("Reset"), QDialogButtonBox::ResetRole);
    QObject::connect(reset, &QPushButton::clicked, &dialog, [&] {
        for (auto* input : {&left, &right, &top, &bottom, &x, &y})
            input->setValue(0);
        scale.setValue(100);
    });
    const auto validate = [&] {
        const bool valid = left.value() + right.value() <= 95 && top.value() + bottom.value() <= 95;
        warning.setVisible(!valid);
        buttons.button(QDialogButtonBox::Ok)->setEnabled(valid);
    };
    for (auto* input : {&left, &right, &top, &bottom})
        QObject::connect(input, &QDoubleSpinBox::valueChanged, &dialog, validate);
    validate();
    if (dialog.exec() != QDialog::Accepted)
        return std::nullopt;
    return TimelineProject::VideoTransform{left.value() / 100, top.value() / 100, right.value() / 100, bottom.value() / 100,
                                           x.value() / 100, y.value() / 100, scale.value() / 100};
}

} // namespace TimelineEffectDialogs

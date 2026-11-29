/*
    SPDX-FileCopyrightText: 2026 Kdenlive AquesTalk fork contributors

    SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL
*/

#include "aquestalkwidget.hpp"

#include "bin/abstractprojectitem.h"
#include "bin/bin.h"
#include "bin/model/subtitlemodel.hpp"
#include "bin/projectitemmodel.h"
#include "core.h"
#include "doc/kdenlivedoc.h"
#include "kdenlivesettings.h"
#include "mainwindow.h"
#include "timeline2/model/timelineitemmodel.hpp"
#include "timeline2/view/timelinecontroller.h"
#include "timeline2/view/timelinewidget.h"

#include <KLocalizedString>

#include <functional>

#include <QAudioOutput>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMediaPlayer>
#include <QSpinBox>
#include <QTextBlock>
#include <QTimer>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTextCursor>
#include <QUrl>
#include <QVBoxLayout>

namespace {
const QStringList &voiceIds()
{
    static const QStringList voices = {QStringLiteral("f1"), QStringLiteral("f2"), QStringLiteral("m1"), QStringLiteral("m2"),
                                       QStringLiteral("dvd"), QStringLiteral("imd1"), QStringLiteral("jgr"), QStringLiteral("r1")};
    return voices;
}
} // namespace

AquesTalkWidget::AquesTalkWidget(QWidget *parent)
    : QWidget(parent)
    , m_network(new QNetworkAccessManager(this))
    , m_player(new QMediaPlayer(this))
    , m_audioOutput(new QAudioOutput(this))
{
    m_player->setAudioOutput(m_audioOutput);
    auto *mainLayout = new QVBoxLayout(this);

    auto *form = new QFormLayout;
    m_serverEdit = new QLineEdit(KdenliveSettings::aquestalk_server(), this);
    form->addRow(i18n("Server:"), m_serverEdit);

    m_voiceCombo = new QComboBox(this);
    m_voiceCombo->addItems(voiceIds());
    m_voiceCombo->setCurrentText(KdenliveSettings::aquestalk_voice());
    form->addRow(i18n("Voice:"), m_voiceCombo);

    m_speedSpin = new QDoubleSpinBox(this);
    m_speedSpin->setRange(0.5, 3.0);
    m_speedSpin->setSingleStep(0.05);
    m_speedSpin->setValue(KdenliveSettings::aquestalk_speed());
    form->addRow(i18n("Speed:"), m_speedSpin);
    mainLayout->addLayout(form);

    m_placeCheck = new QCheckBox(i18n("Place on timeline"), this);
    m_placeCheck->setChecked(true);
    mainLayout->addWidget(m_placeCheck);
    m_subtitleCheck = new QCheckBox(i18n("Add subtitles"), this);
    m_subtitleCheck->setChecked(true);
    mainLayout->addWidget(m_subtitleCheck);

    m_textEdit = new QPlainTextEdit(this);
    m_textEdit->setPlaceholderText(i18n("One line = one utterance"));
    mainLayout->addWidget(m_textEdit, 1);

    m_presetsButton = new QPushButton(i18n("Characters / Dictionary…"), this);
    mainLayout->addWidget(m_presetsButton);

    auto *buttonRow = new QHBoxLayout;
    m_generateButton = new QPushButton(i18n("Generate All"), this);
    buttonRow->addWidget(m_generateButton, 1);
    m_lineButton = new QPushButton(i18n("Generate Line"), this);
    buttonRow->addWidget(m_lineButton);
    m_previewButton = new QPushButton(i18n("Preview Line"), this);
    buttonRow->addWidget(m_previewButton);
    m_cancelButton = new QPushButton(i18n("Cancel"), this);
    m_cancelButton->setVisible(false);
    buttonRow->addWidget(m_cancelButton);
    mainLayout->addLayout(buttonRow);

    m_progress = new QProgressBar(this);
    m_progress->setVisible(false);
    mainLayout->addWidget(m_progress);

    m_status = new QLabel(this);
    m_status->setWordWrap(true);
    mainLayout->addWidget(m_status);

    connect(m_generateButton, &QPushButton::clicked, this, &AquesTalkWidget::slotGenerate);
    connect(m_lineButton, &QPushButton::clicked, this, &AquesTalkWidget::slotGenerateLine);
    connect(m_previewButton, &QPushButton::clicked, this, &AquesTalkWidget::slotPreviewLine);
    connect(m_presetsButton, &QPushButton::clicked, this, &AquesTalkWidget::slotEditPresets);
    connect(m_cancelButton, &QPushButton::clicked, this, &AquesTalkWidget::slotCancel);
    connect(m_network, &QNetworkAccessManager::finished, this, &AquesTalkWidget::slotReplyFinished);
}

AquesTalkWidget::~AquesTalkWidget() = default;

QMap<QString, AquesTalkWidget::Preset> AquesTalkWidget::presets() const
{
    QMap<QString, Preset> result;
    const QString raw = KdenliveSettings::aquestalk_presets().trimmed();
    if (raw.startsWith(QLatin1Char('['))) {
        // Current format: JSON array written by the character editor GUI
        const QJsonArray array = QJsonDocument::fromJson(raw.toUtf8()).array();
        for (const QJsonValue &value : array) {
            const QJsonObject obj = value.toObject();
            Preset preset;
            preset.name = obj.value(QStringLiteral("name")).toString().trimmed();
            preset.voice = obj.value(QStringLiteral("voice")).toString(QStringLiteral("f1"));
            preset.speed = obj.value(QStringLiteral("speed")).toDouble(1.0);
            preset.image = obj.value(QStringLiteral("image")).toString();
            preset.imageOpen = obj.value(QStringLiteral("imageOpen")).toString();
            preset.subtitleColor = obj.value(QStringLiteral("subColor")).toString();
            preset.outlineColor = obj.value(QStringLiteral("outlineColor")).toString();
            preset.subtitleSize = obj.value(QStringLiteral("subSize")).toInt(0);
            preset.subtitleBold = obj.value(QStringLiteral("subBold")).toBool(false);
            if (preset.name.isEmpty() || !voiceIds().contains(preset.voice)) {
                continue;
            }
            preset.speed = qBound(0.5, preset.speed, 3.0);
            result.insert(preset.name, preset);
        }
        return result;
    }
    // Legacy format (pre-GUI): one preset per line, name:voice:speed:image
    // — speed and image optional; the image path may itself contain ':'.
    const QStringList lines = raw.split(QLatin1Char('\n'));
    for (const QString &line : lines) {
        const QStringList parts = line.split(QLatin1Char(':'));
        if (parts.size() < 2) {
            continue;
        }
        const QString name = parts.at(0).trimmed();
        const QString voice = parts.at(1).trimmed();
        if (name.isEmpty() || !voiceIds().contains(voice)) {
            continue;
        }
        Preset preset;
        preset.name = name;
        preset.voice = voice;
        preset.speed = m_speedSpin ? m_speedSpin->value() : 1.0;
        if (parts.size() >= 3 && !parts.at(2).trimmed().isEmpty()) {
            bool ok = false;
            const double parsed = parts.at(2).trimmed().toDouble(&ok);
            if (ok && parsed >= 0.5 && parsed <= 3.0) {
                preset.speed = parsed;
            }
        }
        if (parts.size() >= 4) {
            preset.image = parts.mid(3).join(QLatin1Char(':')).trimmed();
        }
        result.insert(name, preset);
    }
    return result;
}

QList<QPair<QString, QString>> AquesTalkWidget::dictionary() const
{
    QList<QPair<QString, QString>> result;
    const QStringList lines = KdenliveSettings::aquestalk_dictionary().split(QLatin1Char('\n'));
    for (const QString &line : lines) {
        const int sep = line.indexOf(QLatin1Char('='));
        if (sep <= 0) {
            continue;
        }
        const QString before = line.left(sep).trimmed();
        const QString after = line.mid(sep + 1).trimmed();
        if (!before.isEmpty()) {
            result.append({before, after});
        }
    }
    return result;
}

AquesTalkWidget::Line AquesTalkWidget::parseLine(const QString &raw) const
{
    Line line;
    line.voice = m_voiceCombo->currentText();
    line.speed = m_speedSpin->value();
    QString text = raw.trimmed();

    // Character preset: "name> text"
    static const QRegularExpression presetRe(QStringLiteral("^(.{1,24}?)\\s*>\\s*(.+)$"));
    const QRegularExpressionMatch presetMatch = presetRe.match(text);
    if (presetMatch.hasMatch()) {
        const auto allPresets = presets();
        const QString name = presetMatch.captured(1).trimmed();
        if (allPresets.contains(name)) {
            const Preset preset = allPresets.value(name);
            line.voice = preset.voice;
            line.speed = preset.speed;
            line.character = name;
            line.imagePath = preset.image;
            line.imageOpenPath = preset.imageOpen;
            text = presetMatch.captured(2).trimmed();
        }
    }
    // Inline override: "[f2] text" or "[f2@1.2] text"
    static const QRegularExpression inlineRe(QStringLiteral("^\\[(f1|f2|m1|m2|dvd|imd1|jgr|r1)(?:@([0-9]*\\.?[0-9]+))?\\]\\s*(.+)$"));
    const QRegularExpressionMatch inlineMatch = inlineRe.match(text);
    if (inlineMatch.hasMatch()) {
        line.voice = inlineMatch.captured(1);
        if (!inlineMatch.captured(2).isEmpty()) {
            const double speed = inlineMatch.captured(2).toDouble();
            if (speed >= 0.5 && speed <= 3.0) {
                line.speed = speed;
            }
        }
        text = inlineMatch.captured(3).trimmed();
    }

    // The spoken text keeps the full AquesTalk phonetic notation;
    // the subtitle/display text is derived from it (see buildDisplayText).
    line.displayText = buildDisplayText(text);
    if (line.displayText.endsWith(QStringLiteral("。"))) {
        line.gapAfter = 0.6;
    } else if (line.displayText.endsWith(QStringLiteral("、"))) {
        line.gapAfter = 0.3;
    }
    // Reading-correction dictionary applies to the spoken text only
    QString spoken = text;
    const auto dict = dictionary();
    for (const auto &entry : dict) {
        spoken.replace(entry.first, entry.second);
    }
    line.spokenText = spoken;
    return line;
}

QList<AquesTalkWidget::Line> AquesTalkWidget::parseLines(const QStringList &rawLines) const
{
    QList<Line> result;
    for (const QString &raw : rawLines) {
        if (!raw.trimmed().isEmpty()) {
            result.append(parseLine(raw));
        }
    }
    return result;
}

QString AquesTalkWidget::currentLineText() const
{
    return m_textEdit->textCursor().block().text();
}

void AquesTalkWidget::slotEditPresets()
{
    // Character editor: list on the left, per-character form on the right.
    // Characters are stored as JSON in the aquestalk_presets setting.
    QList<Preset> chars = presets().values();

    QDialog dialog(this);
    dialog.setWindowTitle(i18n("Characters / Dictionary"));
    dialog.resize(640, 520);
    auto *layout = new QVBoxLayout(&dialog);

    auto *splitLayout = new QHBoxLayout();
    layout->addLayout(splitLayout);
    auto *listBox = new QVBoxLayout();
    auto *charList = new QListWidget(&dialog);
    listBox->addWidget(charList);
    auto *listButtons = new QHBoxLayout();
    auto *addButton = new QPushButton(i18n("Add"), &dialog);
    auto *deleteButton = new QPushButton(i18n("Delete"), &dialog);
    listButtons->addWidget(addButton);
    listButtons->addWidget(deleteButton);
    listBox->addLayout(listButtons);
    splitLayout->addLayout(listBox, 1);

    auto *form = new QFormLayout();
    auto *nameEdit = new QLineEdit(&dialog);
    auto *voiceCombo = new QComboBox(&dialog);
    voiceCombo->addItems(voiceIds());
    auto *speedSpin = new QDoubleSpinBox(&dialog);
    speedSpin->setRange(0.5, 3.0);
    speedSpin->setSingleStep(0.05);
    speedSpin->setDecimals(2);
    auto *imageEdit = new QLineEdit(&dialog);
    auto *imageBrowse = new QPushButton(i18n("Browse..."), &dialog);
    auto *imageRow = new QHBoxLayout();
    imageRow->addWidget(imageEdit);
    imageRow->addWidget(imageBrowse);
    auto *imageOpenEdit = new QLineEdit(&dialog);
    auto *imageOpenBrowse = new QPushButton(i18n("Browse..."), &dialog);
    auto *imageOpenRow = new QHBoxLayout();
    imageOpenRow->addWidget(imageOpenEdit);
    imageOpenRow->addWidget(imageOpenBrowse);
    auto *subColorButton = new QPushButton(&dialog);
    auto *subColorClear = new QPushButton(i18n("Default"), &dialog);
    auto *subColorRow = new QHBoxLayout();
    subColorRow->addWidget(subColorButton);
    subColorRow->addWidget(subColorClear);
    auto *outlineColorButton = new QPushButton(&dialog);
    auto *outlineColorClear = new QPushButton(i18n("Default"), &dialog);
    auto *outlineColorRow = new QHBoxLayout();
    outlineColorRow->addWidget(outlineColorButton);
    outlineColorRow->addWidget(outlineColorClear);
    auto *subSizeSpin = new QSpinBox(&dialog);
    subSizeSpin->setRange(0, 120);
    subSizeSpin->setSpecialValueText(i18n("Default"));
    auto *subBoldCheck = new QCheckBox(i18n("Bold subtitles"), &dialog);
    form->addRow(i18n("Name"), nameEdit);
    form->addRow(i18n("Voice"), voiceCombo);
    form->addRow(i18n("Speed"), speedSpin);
    form->addRow(i18n("Image (mouth closed)"), imageRow);
    form->addRow(i18n("Image (mouth open)"), imageOpenRow);
    form->addRow(i18n("Subtitle color"), subColorRow);
    form->addRow(i18n("Outline color"), outlineColorRow);
    form->addRow(i18n("Subtitle size"), subSizeSpin);
    form->addRow(QString(), subBoldCheck);
    splitLayout->addLayout(form, 2);

    layout->addWidget(new QLabel(i18n("Dictionary (before=after)"), &dialog));
    auto *dictEdit = new QPlainTextEdit(KdenliveSettings::aquestalk_dictionary(), &dialog);
    dictEdit->setMaximumHeight(90);
    layout->addWidget(dictEdit);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    int current = -1;
    QString formSubColor;
    QString formOutlineColor;
    auto paintColorButton = [](QPushButton *button, const QString &color) {
        button->setText(color.isEmpty() ? i18n("Default") : color);
        button->setStyleSheet(color.isEmpty() ? QString() : QStringLiteral("background-color: %1;").arg(color));
    };
    std::function<void()> saveForm = [&]() {
        if (current < 0 || current >= chars.size()) {
            return;
        }
        Preset &p = chars[current];
        p.name = nameEdit->text().trimmed();
        p.voice = voiceCombo->currentText();
        p.speed = speedSpin->value();
        p.image = imageEdit->text().trimmed();
        p.imageOpen = imageOpenEdit->text().trimmed();
        p.subtitleColor = formSubColor;
        p.outlineColor = formOutlineColor;
        p.subtitleSize = subSizeSpin->value();
        p.subtitleBold = subBoldCheck->isChecked();
        if (charList->item(current)) {
            charList->item(current)->setText(p.name.isEmpty() ? i18n("(no name)") : p.name);
        }
    };
    std::function<void(int)> loadForm = [&](int index) {
        current = index;
        const bool has = index >= 0 && index < chars.size();
        nameEdit->setEnabled(has);
        voiceCombo->setEnabled(has);
        speedSpin->setEnabled(has);
        imageEdit->setEnabled(has);
        imageOpenEdit->setEnabled(has);
        subSizeSpin->setEnabled(has);
        subBoldCheck->setEnabled(has);
        deleteButton->setEnabled(has);
        if (!has) {
            return;
        }
        const Preset &p = chars.at(index);
        nameEdit->setText(p.name);
        voiceCombo->setCurrentText(p.voice);
        speedSpin->setValue(p.speed);
        imageEdit->setText(p.image);
        imageOpenEdit->setText(p.imageOpen);
        formSubColor = p.subtitleColor;
        formOutlineColor = p.outlineColor;
        paintColorButton(subColorButton, formSubColor);
        paintColorButton(outlineColorButton, formOutlineColor);
        subSizeSpin->setValue(p.subtitleSize);
        subBoldCheck->setChecked(p.subtitleBold);
    };
    for (const Preset &p : chars) {
        charList->addItem(p.name.isEmpty() ? i18n("(no name)") : p.name);
    }
    connect(charList, &QListWidget::currentRowChanged, &dialog, [&](int row) {
        saveForm();
        loadForm(row);
    });
    connect(addButton, &QPushButton::clicked, &dialog, [&]() {
        saveForm();
        Preset p;
        p.voice = m_voiceCombo->currentText();
        p.speed = m_speedSpin->value();
        chars.append(p);
        charList->addItem(i18n("(no name)"));
        charList->setCurrentRow(chars.size() - 1);
    });
    connect(deleteButton, &QPushButton::clicked, &dialog, [&]() {
        const int row = charList->currentRow();
        if (row < 0 || row >= chars.size()) {
            return;
        }
        current = -1; // prevent saveForm from writing into the removed slot
        chars.removeAt(row);
        delete charList->takeItem(row);
        loadForm(charList->currentRow());
    });
    connect(imageBrowse, &QPushButton::clicked, &dialog, [&]() {
        const QString file = QFileDialog::getOpenFileName(&dialog, i18n("Standing image (mouth closed)"), imageEdit->text(), i18n("Images (*.png *.jpg *.jpeg *.webp *.bmp)"));
        if (!file.isEmpty()) {
            imageEdit->setText(file);
        }
    });
    connect(imageOpenBrowse, &QPushButton::clicked, &dialog, [&]() {
        const QString file = QFileDialog::getOpenFileName(&dialog, i18n("Standing image (mouth open)"), imageOpenEdit->text(), i18n("Images (*.png *.jpg *.jpeg *.webp *.bmp)"));
        if (!file.isEmpty()) {
            imageOpenEdit->setText(file);
        }
    });
    connect(subColorButton, &QPushButton::clicked, &dialog, [&]() {
        const QColor color = QColorDialog::getColor(formSubColor.isEmpty() ? QColor(Qt::white) : QColor(formSubColor), &dialog, i18n("Subtitle color"));
        if (color.isValid()) {
            formSubColor = color.name();
            paintColorButton(subColorButton, formSubColor);
        }
    });
    connect(outlineColorButton, &QPushButton::clicked, &dialog, [&]() {
        const QColor color = QColorDialog::getColor(formOutlineColor.isEmpty() ? QColor(Qt::black) : QColor(formOutlineColor), &dialog, i18n("Outline color"));
        if (color.isValid()) {
            formOutlineColor = color.name();
            paintColorButton(outlineColorButton, formOutlineColor);
        }
    });
    connect(subColorClear, &QPushButton::clicked, &dialog, [&]() {
        formSubColor.clear();
        paintColorButton(subColorButton, formSubColor);
    });
    connect(outlineColorClear, &QPushButton::clicked, &dialog, [&]() {
        formOutlineColor.clear();
        paintColorButton(outlineColorButton, formOutlineColor);
    });
    if (!chars.isEmpty()) {
        charList->setCurrentRow(0);
    } else {
        loadForm(-1);
    }

    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    saveForm();
    QJsonArray array;
    for (const Preset &p : chars) {
        if (p.name.isEmpty()) {
            continue;
        }
        QJsonObject obj;
        obj.insert(QStringLiteral("name"), p.name);
        obj.insert(QStringLiteral("voice"), p.voice);
        obj.insert(QStringLiteral("speed"), p.speed);
        obj.insert(QStringLiteral("image"), p.image);
        obj.insert(QStringLiteral("imageOpen"), p.imageOpen);
        obj.insert(QStringLiteral("subColor"), p.subtitleColor);
        obj.insert(QStringLiteral("outlineColor"), p.outlineColor);
        obj.insert(QStringLiteral("subSize"), p.subtitleSize);
        obj.insert(QStringLiteral("subBold"), p.subtitleBold);
        array.append(obj);
    }
    KdenliveSettings::setAquestalk_presets(QString::fromUtf8(QJsonDocument(array).toJson(QJsonDocument::Compact)));
    KdenliveSettings::setAquestalk_dictionary(dictEdit->toPlainText());
}

QString AquesTalkWidget::outputDirectory() const
{
    // projectDataFolder() is the public API upstream itself uses for
    // per-project asset subfolders (e.g. titles); folderForProjectFiles()
    // is protected. It never returns empty: unsaved projects fall back to
    // the standard movies location inside it.
    QString base;
    if (KdenliveDoc *doc = pCore->currentDoc()) {
        base = doc->projectDataFolder();
    }
    if (base.isEmpty()) {
        base = QStandardPaths::writableLocation(QStandardPaths::TempLocation) + QStringLiteral("/kdenlive-aquestalk");
    }
    const QString dir = base + QStringLiteral("/aquestalk");
    QDir().mkpath(dir);
    return dir;
}

QString AquesTalkWidget::uniqueFilePath(const QString &baseName, const QString &extension) const
{
    // Never overwrite an existing file: clips already in the bin/timeline
    // reference WAVs by path, so overwriting would silently change their audio.
    const QString dir = outputDirectory();
    QString path = QStringLiteral("%1/%2.%3").arg(dir, baseName, extension);
    int suffix = 2;
    while (QFile::exists(path)) {
        path = QStringLiteral("%1/%2_%3.%4").arg(dir, baseName).arg(suffix++).arg(extension);
    }
    return path;
}

QString AquesTalkWidget::buildDisplayText(const QString &text)
{
    // Derive the subtitle/display text from a line that may contain
    // AquesTalk phonetic notation (see the AquesTalk phonetic-string spec).
    // Rules:
    //  - Lines without any phonetic notation are returned untouched, so a
    //    literal "+", "/" or "," in normal prose is never eaten.
    //  - <NUM>/<NUMK>/<ALPHA> tags are replaced by their VAL contents:
    //    the numbers/letters must stay visible in subtitles.
    //  - Accent marks (') are pure control symbols: removed.
    //  - Phrase separators / ; + between kana are phrase boundaries with
    //    no display meaning: removed (only between kana, so "1+1" or
    //    "C++" in prose-like content is not affected).
    //  - Halfwidth comma is a short pause: shown as 、.
    //  - Devoicing marker _ (prefix of a katakana syllable): removed,
    //    the kana itself is kept.
    //  - Nasal marker ゜ is part of the reading symbol: kept as written.
    QString display = text;
    static const QRegularExpression quotedTagRe(QStringLiteral("<(NUMK?|ALPHA)\\s+VAL=\"([^\"]+)\"(?:\\s+COUNTER=[^>]*)?>"));
    static const QRegularExpression plainTagRe(QStringLiteral("<(NUMK?|ALPHA)\\s+VAL=([^\\s>]+)(?:\\s+COUNTER=[^>]*)?>"));
    static const QRegularExpression separatorRe(QStringLiteral("(?<=[\\x{3040}-\\x{30FF}])[/;+](?=[\\x{3040}-\\x{30FF}])"));
    // Separator right after a number/tag value, e.g. "<NUMK VAL=...>+でした"
    static const QRegularExpression separatorAfterDigitRe(QStringLiteral("(?<=[0-9])[/;+](?=[\\x{3040}-\\x{30FF}])"));
    // Separator right before a number/tag value, e.g. "あと/<NUMK VAL=...>"
    static const QRegularExpression separatorBeforeDigitRe(QStringLiteral("(?<=[\\x{3040}-\\x{30FF}])[/;+](?=[0-9])"));

    bool phonetic = display.contains(QLatin1Char('\'')) || display.contains(quotedTagRe) || display.contains(plainTagRe) || display.contains(separatorRe);
    display.replace(quotedTagRe, QStringLiteral("\\2"));
    display.replace(plainTagRe, QStringLiteral("\\2"));
    if (!phonetic) {
        return display;
    }
    display.remove(QLatin1Char('\''));
    display.replace(QLatin1Char(','), QStringLiteral("、"));
    display.replace(separatorRe, QString());
    display.replace(separatorAfterDigitRe, QString());
    display.replace(separatorBeforeDigitRe, QString());
    // Devoicing marker is a prefix of the devoiced katakana syllable
    static const QRegularExpression devoicingRe(QStringLiteral("_(?=[\\x{30A0}-\\x{30FF}])"));
    display.replace(devoicingRe, QString());
    return display;
}

bool AquesTalkWidget::containsNotation(const QString &text)
{
    // Strong notation markers only, and the line must contain kana —
    // an apostrophe in plain English prose must not trigger raw mode.
    bool hasKana = false;
    for (const QChar &ch : text) {
        const ushort u = ch.unicode();
        if ((u >= 0x3040 && u <= 0x30FF)) {
            hasKana = true;
            break;
        }
    }
    if (!hasKana) {
        return false;
    }
    return text.contains(QLatin1Char('\'')) || text.contains(QStringLiteral("゜")) || text.contains(QLatin1Char('_')) ||
           text.contains(QStringLiteral("<NUM"), Qt::CaseInsensitive) || text.contains(QStringLiteral("<ALPHA"), Qt::CaseInsensitive);
}

QString AquesTalkWidget::toKatakana(const QString &text)
{
    QString result = text;
    for (QChar &ch : result) {
        const ushort u = ch.unicode();
        // Hiragana block U+3041..U+309E maps onto katakana at +0x60
        if (u >= 0x3041 && u <= 0x309E) {
            ch = QChar(u + 0x60);
        }
    }
    return result;
}

QList<bool> AquesTalkWidget::wavMouthEnvelope(const QByteArray &wav, double windowSeconds)
{
    // Parse fmt/data chunks; peak amplitude per window; open when the peak
    // exceeds 25% of the loudest window. Isolated single-window flips are
    // smoothed out so the mouth does not flicker.
    QList<bool> result;
    if (wav.size() < 44 || !wav.startsWith("RIFF")) {
        return result;
    }
    auto u16le = [&wav](int offset) -> quint16 { return quint16(quint8(wav[offset])) | (quint16(quint8(wav[offset + 1])) << 8); };
    auto u32le = [&wav](int offset) -> quint32 {
        return quint32(quint8(wav[offset])) | (quint32(quint8(wav[offset + 1])) << 8) | (quint32(quint8(wav[offset + 2])) << 16) |
               (quint32(quint8(wav[offset + 3])) << 24);
    };
    int channels = 1;
    int sampleRate = 0;
    int bitsPerSample = 0;
    int dataOffset = -1;
    quint32 dataSize = 0;
    int offset = 12;
    while (offset + 8 <= wav.size()) {
        const quint32 chunkSize = u32le(offset + 4);
        const QByteArray chunkId = wav.mid(offset, 4);
        if (chunkId == "fmt " && chunkSize >= 16) {
            channels = qMax(1, int(u16le(offset + 10)));
            sampleRate = int(u32le(offset + 12));
            bitsPerSample = int(u16le(offset + 22));
        } else if (chunkId == "data") {
            dataOffset = offset + 8;
            dataSize = chunkSize;
            break;
        }
        offset += 8 + int(chunkSize) + (chunkSize % 2);
    }
    if (dataOffset < 0 || sampleRate <= 0 || bitsPerSample != 16) {
        return result;
    }
    const int bytesPerFrame = 2 * channels;
    const int totalFrames = int(dataSize) / bytesPerFrame;
    const int windowFrames = qMax(1, int(windowSeconds * sampleRate + 0.5));
    QList<double> peaks;
    for (int start = 0; start < totalFrames; start += windowFrames) {
        const int end = qMin(totalFrames, start + windowFrames);
        int peak = 0;
        for (int f = start; f < end; ++f) {
            for (int c = 0; c < channels; ++c) {
                const int pos = dataOffset + (f * channels + c) * 2;
                if (pos + 1 >= wav.size()) {
                    break;
                }
                const int sample = qAbs(int(qint16(u16le(pos))));
                peak = qMax(peak, sample);
            }
        }
        peaks.append(double(peak) / 32768.0);
    }
    double maxPeak = 0.0;
    for (double p : peaks) {
        maxPeak = qMax(maxPeak, p);
    }
    if (maxPeak < 0.02) {
        return QList<bool>(peaks.size(), false);
    }
    const double threshold = maxPeak * 0.25;
    for (double p : peaks) {
        result.append(p > threshold);
    }
    // Smooth: a lone window that differs from both neighbours joins them
    for (int i = 1; i + 1 < result.size(); ++i) {
        if (result.at(i) != result.at(i - 1) && result.at(i) != result.at(i + 1)) {
            result[i] = result.at(i - 1);
        }
    }
    return result;
}

double AquesTalkWidget::wavDurationSeconds(const QByteArray &wav)
{
    // Minimal RIFF parse: byte rate at offset 28, "data" chunk size after it.
    if (wav.size() < 44 || !wav.startsWith("RIFF")) {
        return 0.0;
    }
    auto u32le = [&wav](int offset) -> quint32 {
        return quint32(quint8(wav[offset])) | (quint32(quint8(wav[offset + 1])) << 8) | (quint32(quint8(wav[offset + 2])) << 16) |
               (quint32(quint8(wav[offset + 3])) << 24);
    };
    const quint32 byteRate = u32le(28);
    if (byteRate == 0) {
        return 0.0;
    }
    int offset = 12;
    while (offset + 8 <= wav.size()) {
        const quint32 chunkSize = u32le(offset + 4);
        if (wav.mid(offset, 4) == "data") {
            return double(chunkSize) / double(byteRate);
        }
        offset += 8 + int(chunkSize) + (chunkSize % 2);
    }
    return 0.0;
}

void AquesTalkWidget::slotGenerate()
{
    startQueue(parseLines(m_textEdit->toPlainText().split(QLatin1Char('\n'))), false);
}

void AquesTalkWidget::slotGenerateLine()
{
    const QString raw = currentLineText();
    if (raw.trimmed().isEmpty()) {
        m_status->setText(i18n("No text"));
        return;
    }
    startQueue({parseLine(raw)}, false);
}

void AquesTalkWidget::slotPreviewLine()
{
    const QString raw = currentLineText();
    if (raw.trimmed().isEmpty()) {
        m_status->setText(i18n("No text"));
        return;
    }
    startQueue({parseLine(raw)}, true);
}

void AquesTalkWidget::startQueue(const QList<Line> &lines, bool previewOnly)
{
    if (m_running) {
        return;
    }
    if (lines.isEmpty()) {
        m_status->setText(i18n("No text"));
        return;
    }
    // Persist settings for next time
    KdenliveSettings::setAquestalk_server(m_serverEdit->text().trimmed());
    KdenliveSettings::setAquestalk_voice(m_voiceCombo->currentText());
    KdenliveSettings::setAquestalk_speed(m_speedSpin->value());

    m_queue = lines;
    m_previewOnly = previewOnly;
    m_total = m_queue.size();
    m_done = 0;
    m_failed = 0;
    m_cancelled = false;
    if (!previewOnly) {
        // Auto-delete the previous batch (bin clips + files) so repeated
        // generations don't pile up in the project
        cleanupPreviousBatch();
    }
    m_generatedBinIds.clear();
    m_generatedTexts.clear();
    m_generatedImages.clear();
    m_generatedImagesOpen.clear();
    m_generatedCharacters.clear();
    m_generatedMouths.clear();
    m_generatedGaps.clear();
    m_generatedFiles.clear();
    m_generatedDurations.clear();
    // Batch stamp makes file names unique across runs (no overwriting)
    m_batchStamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss"));
    m_running = true;
    m_generateButton->setEnabled(false);
    m_lineButton->setEnabled(false);
    m_previewButton->setEnabled(false);
    m_cancelButton->setVisible(true);
    m_progress->setRange(0, m_total);
    m_progress->setValue(0);
    m_progress->setVisible(true);
    sendNext();
}

void AquesTalkWidget::slotCancel()
{
    if (!m_running) {
        return;
    }
    m_cancelled = true;
    if (m_currentReply) {
        m_currentReply->abort();
    }
}

void AquesTalkWidget::sendNext()
{
    if (m_cancelled) {
        finishQueue(i18n("Cancelled: %1 clip(s) generated", m_done));
        return;
    }
    if (m_queue.isEmpty()) {
        if (m_previewOnly) {
            finishQueue(i18n("Preview done"));
            return;
        }
        if (!m_placeCheck->isChecked() && !m_subtitleCheck->isChecked()) {
            QString message = i18n("Done: %1 clip(s) added to the bin", m_done);
            if (m_failed > 0) {
                message += i18n(" (%1 failed)", m_failed);
            }
            finishQueue(message);
            return;
        }
        // Placing clips (or importing subtitles against placed clips) must
        // wait until the bin analysis jobs finish — see beginDeferredPlacement.
        beginDeferredPlacement();
        return;
    }
    const Line &line = m_queue.first();
    m_status->setText(i18n("Generating %1/%2: %3", m_done + m_failed + 1, m_total, line.displayText.left(30)));

    QString server = m_serverEdit->text().trimmed();
    if (server.endsWith(QLatin1Char('/'))) {
        server.chop(1);
    }
    QNetworkRequest request{QUrl(server + QStringLiteral("/v1/audio/speech"))};
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));

    QJsonObject body;
    body.insert(QStringLiteral("model"), QStringLiteral("tts-1"));
    if (containsNotation(line.spokenText)) {
        // Phonetic notation must reach the synthesis engine untouched:
        // ask the (patched) server to skip its text conversion. Older
        // servers ignore the unknown "raw" field and convert as before.
        body.insert(QStringLiteral("input"), toKatakana(line.spokenText));
        body.insert(QStringLiteral("raw"), true);
    } else {
        body.insert(QStringLiteral("input"), line.spokenText);
    }
    body.insert(QStringLiteral("voice"), line.voice);
    body.insert(QStringLiteral("response_format"), QStringLiteral("wav"));
    body.insert(QStringLiteral("speed"), line.speed);
    m_currentReply = m_network->post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
}

void AquesTalkWidget::slotReplyFinished(QNetworkReply *reply)
{
    reply->deleteLater();
    if (reply == m_currentReply) {
        m_currentReply = nullptr;
    }
    if (!m_running) {
        return;
    }
    if (m_cancelled) {
        finishQueue(i18n("Cancelled: %1 clip(s) generated", m_done));
        return;
    }
    const Line line = m_queue.takeFirst();
    if (reply->error() != QNetworkReply::NoError) {
        // Network-level failure: the server is most likely down, abort the queue
        finishQueue(i18n("Failed: %1 (is aquestalk-server running at %2?)", reply->errorString(), m_serverEdit->text().trimmed()));
        return;
    }
    const QByteArray wav = reply->readAll();
    if (wav.size() < 44 || !wav.startsWith("RIFF")) {
        // Bad payload for this line only: skip it and continue with the rest
        m_failed++;
        m_progress->setValue(m_done + m_failed);
        sendNext();
        return;
    }
    if (m_previewOnly) {
        const QString fileName = uniqueFilePath(QStringLiteral("preview"));
        QFile file(fileName);
        if (file.open(QIODevice::WriteOnly) && file.write(wav) == wav.size()) {
            file.close();
            m_done++;
            m_player->setSource(QUrl::fromLocalFile(fileName));
            m_player->play();
        } else {
            m_failed++;
        }
        m_progress->setValue(m_done + m_failed);
        sendNext();
        return;
    }
    const QString baseName = QStringLiteral("%1_%2_%3").arg(m_batchStamp).arg(m_done + m_failed + 1, 3, 10, QLatin1Char('0')).arg(line.voice);
    const QString fileName = uniqueFilePath(baseName);
    QFile file(fileName);
    if (!file.open(QIODevice::WriteOnly) || file.write(wav) != wav.size()) {
        m_failed++;
        m_progress->setValue(m_done + m_failed);
        sendNext();
        return;
    }
    file.close();
    // Import into the project bin; keep the bin id for timeline placement
    const QString binId = pCore->activeBin()->slotAddClipToProject(QUrl::fromLocalFile(fileName));
    if (binId.isEmpty()) {
        m_failed++;
    } else {
        m_done++;
        m_generatedBinIds.append(binId);
        m_generatedTexts.append(line.displayText);
        m_generatedImages.append(line.imagePath);
        m_generatedImagesOpen.append(line.imageOpenPath);
        m_generatedCharacters.append(line.character);
        m_generatedMouths.append(wavMouthEnvelope(wav, kMouthWindowSeconds));
        m_generatedGaps.append(line.gapAfter);
        m_generatedFiles.append(fileName);
        m_generatedDurations.append(wavDurationSeconds(wav));
    }
    m_progress->setValue(m_done + m_failed);
    sendNext();
}

bool AquesTalkWidget::clipsReady(const QList<QString> &binIds) const
{
    auto model = pCore->projectItemModel();
    if (!model) {
        return false;
    }
    for (const QString &id : binIds) {
        auto item = model->getItemByBinId(id);
        if (!item || !item->statusReady()) {
            return false;
        }
    }
    return true;
}

void AquesTalkWidget::beginDeferredPlacement()
{
    // The bin import returns before the clip analysis jobs (audio levels,
    // producer probing) have run. Those jobs hold the ClipController
    // QReadWriteLock, and TimelineModel::requestClipInsertion blocks on
    // that same lock (ClipController::getFramePlaytime) — calling it
    // synchronously from the network reply handler deadlocks the whole
    // application, because the blocked GUI thread also starves the jobs.
    // Poll readiness with the event loop running instead.
    m_placePhase = 0;
    m_placeAttempts = 0;
    m_imageBinIds.clear();
    m_status->setText(i18n("Waiting for clips to be ready..."));
    if (!m_placeTimer) {
        m_placeTimer = new QTimer(this);
        connect(m_placeTimer, &QTimer::timeout, this, &AquesTalkWidget::tryPlaceStep);
    }
    m_placeTimer->start(250);
    tryPlaceStep();
}

void AquesTalkWidget::tryPlaceStep()
{
    if (m_cancelled) {
        m_placeTimer->stop();
        finishQueue(i18n("Cancelled: %1 clip(s) generated", m_done));
        return;
    }
    m_placeAttempts++;
    if (m_placePhase == 0) {
        if (!clipsReady(m_generatedBinIds)) {
            if (m_placeAttempts > 120) { // ~30 s
                m_placeTimer->stop();
                finishWithPlacement(-1, i18n("Timeline placement skipped: clips were not ready in time"));
            }
            return;
        }
        // Import standing images now (they need the same readiness wait)
        const QStringList allImages = m_generatedImages + m_generatedImagesOpen;
        for (const QString &image : allImages) {
            if (!image.isEmpty() && QFile::exists(image) && !m_imageBinIds.contains(image)) {
                const QString id = pCore->activeBin()->slotAddClipToProject(QUrl::fromLocalFile(image));
                if (!id.isEmpty()) {
                    m_imageBinIds.insert(image, id);
                }
            }
        }
        m_placePhase = 1;
        return;
    }
    // Phase 1: wait for the images, then place everything
    if (!clipsReady(m_imageBinIds.values())) {
        if (m_placeAttempts > 120) {
            m_placeTimer->stop();
            finishWithPlacement(-1, i18n("Timeline placement skipped: clips were not ready in time"));
        }
        return;
    }
    m_placeTimer->stop();
    int placedPosition = -1;
    QString note;
    if (m_placeCheck->isChecked() && !m_generatedBinIds.isEmpty()) {
        placedPosition = placeOnTimeline();
        if (placedPosition < 0) {
            note = i18n("Timeline placement failed (no timeline, no audio track, or track busy at playhead)");
        }
    }
    finishWithPlacement(placedPosition, note);
}

void AquesTalkWidget::finishWithPlacement(int placedPosition, const QString &placementNote)
{
    QString message = i18n("Done: %1 clip(s) added to the bin", m_done);
    if (!placementNote.isEmpty()) {
        message += QStringLiteral(" / ") + placementNote;
    }
    if (m_subtitleCheck->isChecked() && !m_generatedTexts.isEmpty()) {
        const QString srtPath = writeSubtitles();
        if (!srtPath.isEmpty() && placedPosition >= 0) {
            if (!addSubtitlesToTrack(srtPath, placedPosition)) {
                message += QStringLiteral(" / ") + i18n("Subtitles saved as .srt file");
            }
        }
    }
    if (m_failed > 0) {
        message += i18n(" (%1 failed)", m_failed);
    }
    finishQueue(message);
}

int AquesTalkWidget::placeOnTimeline()
{
    TimelineWidget *timeline = pCore->window() ? pCore->window()->getCurrentTimeline() : nullptr;
    if (!timeline || !timeline->controller() || !timeline->model()) {
        return -1;
    }
    const QList<int> audioTracks = timeline->model()->getTracksIds(true);
    if (audioTracks.isEmpty()) {
        return -1;
    }
    const int position = pCore->getMonitorPosition();
    // Insert one clip at a time so trailing-punctuation gaps can be
    // left between the lines.
    const double fps = pCore->getCurrentFps();
    int cursor = position;
    bool any = false;
    for (int i = 0; i < m_generatedBinIds.size(); ++i) {
        const QList<int> inserted = timeline->controller()->insertClips(audioTracks.first(), cursor, {m_generatedBinIds.at(i)}, true, true);
        if (!inserted.isEmpty()) {
            any = true;
        }
        const double seconds = (i < m_generatedDurations.size() && m_generatedDurations.at(i) > 0.0) ? m_generatedDurations.at(i) : 1.0;
        const double gap = (i < m_generatedGaps.size()) ? m_generatedGaps.at(i) : 0.0;
        cursor += qMax(1, int(seconds * fps + 0.5)) + int(gap * fps + 0.5);
    }
    if (!any) {
        return -1;
    }
    placeCharacterImages(timeline, position);
    return position;
}

void AquesTalkWidget::placeCharacterImages(TimelineWidget *timeline, int startPosition)
{
    // Standing images (tachie): for each line whose character preset has an
    // image, put the image on the first video track for exactly the span of
    // that line's audio. If the character also has a mouth-open image, the
    // span is split into lip-sync segments driven by the WAV envelope.
    // No blink animation.
    bool anyImage = false;
    for (const QString &image : m_generatedImages) {
        if (!image.isEmpty()) {
            anyImage = true;
            break;
        }
    }
    if (!anyImage) {
        return;
    }
    const QList<int> videoTracks = timeline->model()->getTracksIds(false);
    if (videoTracks.isEmpty()) {
        return;
    }
    const int videoTrack = videoTracks.first();
    const double fps = pCore->getCurrentFps();
    auto placeSegment = [&](int at, int length, const QString &binId) {
        if (length <= 0 || binId.isEmpty()) {
            return;
        }
        const QList<int> placed = timeline->controller()->insertClips(videoTrack, at, {binId}, true, true);
        if (!placed.isEmpty()) {
            // Stretch/shrink the image clip to the segment length
            timeline->model()->requestItemResize(placed.first(), length, true, true);
        }
    };
    int cursor = startPosition;
    for (int i = 0; i < m_generatedBinIds.size(); ++i) {
        const double seconds = (i < m_generatedDurations.size() && m_generatedDurations.at(i) > 0.0) ? m_generatedDurations.at(i) : 1.0;
        const int frames = qMax(1, int(seconds * fps + 0.5));
        // The standing image stays up during the inter-line gap
        const double gap = (i < m_generatedGaps.size()) ? m_generatedGaps.at(i) : 0.0;
        const int span = frames + int(gap * fps + 0.5);
        const QString image = (i < m_generatedImages.size()) ? m_generatedImages.at(i) : QString();
        const QString imageOpen = (i < m_generatedImagesOpen.size()) ? m_generatedImagesOpen.at(i) : QString();
        // Images were imported and waited on in tryPlaceStep()
        const QString closedId = m_imageBinIds.value(image);
        const QString openId = m_imageBinIds.value(imageOpen);
        const QList<bool> mouth = (i < m_generatedMouths.size()) ? m_generatedMouths.at(i) : QList<bool>();
        if (!closedId.isEmpty() && !openId.isEmpty() && !mouth.isEmpty()) {
            // Lip-sync: alternate closed/open images following the WAV
            // amplitude envelope, grouped into runs of equal state
            const double windowFrames = kMouthWindowSeconds * fps;
            int segmentStart = cursor;
            int runStart = 0;
            for (int w = 1; w <= mouth.size(); ++w) {
                if (w == mouth.size() || mouth.at(w) != mouth.at(runStart)) {
                    const int segmentEnd = (w == mouth.size()) ? (cursor + span) : (cursor + int((w * windowFrames) + 0.5));
                    placeSegment(segmentStart, segmentEnd - segmentStart, mouth.at(runStart) ? openId : closedId);
                    segmentStart = segmentEnd;
                    runStart = w;
                }
            }
        } else if (!closedId.isEmpty()) {
            placeSegment(cursor, span, closedId);
        } else if (!openId.isEmpty()) {
            placeSegment(cursor, span, openId);
        }
        cursor += span;
    }
}

QString AquesTalkWidget::writeAssSubtitles(const QMap<QString, Preset> &presetsByName)
{
    // ASS with one style per styled character, in the exact field layout
    // Kdenlive's own subtitle export writes (and its importer reads).
    auto assColor = [](const QString &hex, const QString &fallback) {
        const QColor color(hex.isEmpty() ? fallback : hex);
        auto byte = [](int v) { return QStringLiteral("%1").arg(v, 2, 16, QLatin1Char('0')).toUpper(); };
        return QStringLiteral("&H00") + byte(color.blue()) + byte(color.green()) + byte(color.red());
    };
    auto assTime = [](double seconds) {
        const int totalCs = int(seconds * 100.0);
        const int cs = totalCs % 100;
        const int s = (totalCs / 100) % 60;
        const int m = (totalCs / 6000) % 60;
        const int h = totalCs / 360000;
        return QStringLiteral("%1:%2:%3.%4").arg(h).arg(m, 2, 10, QLatin1Char('0')).arg(s, 2, 10, QLatin1Char('0')).arg(cs, 2, 10, QLatin1Char('0'));
    };
    auto styleLine = [&](const QString &name, const Preset *preset) {
        const int size = (preset && preset->subtitleSize > 0) ? preset->subtitleSize : 48;
        const QString primary = assColor(preset ? preset->subtitleColor : QString(), QStringLiteral("#FFFFFF"));
        const QString outline = assColor(preset ? preset->outlineColor : QString(), QStringLiteral("#000000"));
        const int bold = (preset && preset->subtitleBold) ? -1 : 0;
        return QStringLiteral("Style: %1,Sans Serif,%2,%3,&H000000FF,%4,&H00000000,%5,0,0,0,100,100,0,0,1,2,0,2,10,10,10,1")
            .arg(name)
            .arg(size)
            .arg(primary, outline)
            .arg(bold);
    };

    QMap<QString, QString> styleByCharacter;
    QStringList styleLines;
    styleLines.append(styleLine(QStringLiteral("Default"), nullptr));
    int styleIndex = 0;
    for (const QString &character : m_generatedCharacters) {
        if (character.isEmpty() || styleByCharacter.contains(character) || !presetsByName.contains(character)) {
            continue;
        }
        const Preset &preset = presetsByName[character];
        if (preset.subtitleColor.isEmpty() && preset.outlineColor.isEmpty() && preset.subtitleSize <= 0 && !preset.subtitleBold) {
            continue;
        }
        const QString styleName = QStringLiteral("ch%1").arg(styleIndex++);
        styleByCharacter.insert(character, styleName);
        styleLines.append(styleLine(styleName, &preset));
    }

    QString ass;
    ass += QStringLiteral("[Script Info]\nTitle: AquesTalk subtitles\nScriptType: v4.00+\nPlayResX: 1920\nPlayResY: 1080\n\n");
    ass += QStringLiteral("[V4+ Styles]\nFormat: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, BackColour, Bold, Italic, "
                          "Underline, StrikeOut, ScaleX, ScaleY, Spacing, Angle, BorderStyle, Outline, Shadow, Alignment, MarginL, MarginR, MarginV, "
                          "Encoding\n");
    for (const QString &line : styleLines) {
        ass += line + QLatin1Char('\n');
    }
    ass += QStringLiteral("\n[Events]\nFormat: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n");
    double cursor = 0.0;
    for (int i = 0; i < m_generatedTexts.size(); ++i) {
        const double duration = (i < m_generatedDurations.size() && m_generatedDurations.at(i) > 0.0) ? m_generatedDurations.at(i) : 1.0;
        const QString character = (i < m_generatedCharacters.size()) ? m_generatedCharacters.at(i) : QString();
        const QString style = styleByCharacter.value(character, QStringLiteral("Default"));
        QString text = m_generatedTexts.at(i);
        text.replace(QLatin1Char('\n'), QStringLiteral("\\N"));
        ass += QStringLiteral("Dialogue: 0,%1,%2,%3,,0,0,0,,%4\n").arg(assTime(cursor), assTime(cursor + duration), style, text);
        cursor += duration + ((i < m_generatedGaps.size()) ? m_generatedGaps.at(i) : 0.0);
    }
    const QString path = uniqueFilePath(m_batchStamp + QStringLiteral("_subtitles"), QStringLiteral("ass"));
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        return QString();
    }
    file.write(ass.toUtf8());
    file.close();
    m_lastSrtPath = path;
    return path;
}

QString AquesTalkWidget::writeSubtitles()
{
    // If any generated line's character has subtitle styling, write ASS
    // (per-character styles); otherwise keep the plain SRT path.
    const QMap<QString, Preset> allPresets = presets();
    for (const QString &character : m_generatedCharacters) {
        if (!allPresets.contains(character)) {
            continue;
        }
        const Preset &preset = allPresets[character];
        if (!preset.subtitleColor.isEmpty() || !preset.outlineColor.isEmpty() || preset.subtitleSize > 0 || preset.subtitleBold) {
            return writeAssSubtitles(allPresets);
        }
    }
    auto formatTime = [](double seconds) {
        const int totalMs = int(seconds * 1000.0);
        const int ms = totalMs % 1000;
        const int s = (totalMs / 1000) % 60;
        const int m = (totalMs / 60000) % 60;
        const int h = totalMs / 3600000;
        return QStringLiteral("%1:%2:%3,%4")
            .arg(h, 2, 10, QLatin1Char('0'))
            .arg(m, 2, 10, QLatin1Char('0'))
            .arg(s, 2, 10, QLatin1Char('0'))
            .arg(ms, 3, 10, QLatin1Char('0'));
    };
    QString srt;
    double cursor = 0.0;
    for (int i = 0; i < m_generatedTexts.size(); ++i) {
        const double duration = (i < m_generatedDurations.size() && m_generatedDurations.at(i) > 0.0) ? m_generatedDurations.at(i) : 1.0;
        srt += QStringLiteral("%1\n%2 --> %3\n%4\n\n").arg(i + 1).arg(formatTime(cursor), formatTime(cursor + duration), m_generatedTexts.at(i));
        cursor += duration + ((i < m_generatedGaps.size()) ? m_generatedGaps.at(i) : 0.0);
    }
    const QString path = uniqueFilePath(m_batchStamp + QStringLiteral("_subtitles"), QStringLiteral("srt"));
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        return QString();
    }
    file.write(srt.toUtf8());
    file.close();
    m_lastSrtPath = path;
    return path;
}

bool AquesTalkWidget::addSubtitlesToTrack(const QString &srtPath, int offsetFrames)
{
    TimelineWidget *timeline = pCore->window() ? pCore->window()->getCurrentTimeline() : nullptr;
    if (!timeline || !timeline->model()) {
        return false;
    }
    auto subtitleModel = timeline->model()->getSubtitleModel();
    if (!subtitleModel) {
        return false;
    }
    // Same pattern as the speech-to-text dialog: import the SRT at the
    // placement position (offset in frames) as an external import.
    subtitleModel->importSubtitle(srtPath, offsetFrames, true);
    // Remember the imported subtitle ids so the next generation's
    // auto-cleanup can remove them again (imported subtitles are not
    // bin clips, so the bin deletion does not cover them).
    m_generatedSubtitleIds.clear();
    const double fps = pCore->getCurrentFps();
    int totalFrames = 0;
    for (int i = 0; i < m_generatedDurations.size(); ++i) {
        const double duration = m_generatedDurations.at(i);
        const double gap = (i < m_generatedGaps.size()) ? m_generatedGaps.at(i) : 0.0;
        totalFrames += qMax(1, int((duration > 0.0 ? duration : 1.0) * fps + 0.5)) + int(gap * fps + 0.5);
    }
    const auto all = subtitleModel->getAllSubtitles();
    for (const auto &entry : all) {
        const int startFrame = entry.first.second.frames(fps);
        if (startFrame >= offsetFrames && startFrame < offsetFrames + totalFrames && m_generatedTexts.contains(entry.second.text())) {
            m_generatedSubtitleIds.append(entry.first.first);
        }
    }
    return true;
}

void AquesTalkWidget::cleanupPreviousBatch()
{
    if (m_lastBatchBinIds.isEmpty() && m_lastBatchImageBinIds.isEmpty() && m_lastBatchFiles.isEmpty() && m_lastBatchSubtitleIds.isEmpty()) {
        return;
    }
    // Remove the previous batch's imported subtitles (they live on the
    // subtitle track, not in the bin). Verify id + text before deleting
    // so a reused id in another project is never hit by mistake.
    if (!m_lastBatchSubtitleIds.isEmpty()) {
        TimelineWidget *timeline = pCore->window() ? pCore->window()->getCurrentTimeline() : nullptr;
        auto subtitleModel = (timeline && timeline->model()) ? timeline->model()->getSubtitleModel() : nullptr;
        if (subtitleModel) {
            QMap<int, QString> currentById;
            const auto all = subtitleModel->getAllSubtitles();
            for (const auto &entry : all) {
                currentById.insert(entry.first.first, entry.second.text());
            }
            for (int id : m_lastBatchSubtitleIds) {
                if (currentById.contains(id) && m_lastBatchTexts.contains(currentById.value(id))) {
                    subtitleModel->deleteSubtitle(id);
                }
            }
        }
        m_lastBatchSubtitleIds.clear();
        m_lastBatchTexts.clear();
    }
    // Remove the clips from the bin (this also removes their timeline
    // instances, like a manual bin deletion). No confirmation: the user
    // opted into automatic cleanup at generation start.
    if (auto model = pCore->projectItemModel()) {
        Fun undo = []() { return true; };
        Fun redo = []() { return true; };
        bool any = false;
        const QStringList ids = m_lastBatchBinIds + m_lastBatchImageBinIds;
        for (const QString &id : ids) {
            auto item = model->getItemByBinId(id);
            if (item && model->requestBinClipDeletion(item, undo, redo)) {
                any = true;
            }
        }
        if (any) {
            pCore->pushUndo(undo, redo, i18n("Delete AquesTalk clips"));
        }
    }
    // Delete the generated files themselves (WAVs and the batch .srt).
    // Standing-image files are the user's own assets: bin clips only.
    for (const QString &file : m_lastBatchFiles) {
        QFile::remove(file);
    }
    if (!m_lastSrtPath.isEmpty()) {
        QFile::remove(m_lastSrtPath);
        m_lastSrtPath.clear();
    }
    m_lastBatchBinIds.clear();
    m_lastBatchFiles.clear();
    m_lastBatchImageBinIds.clear();
}

void AquesTalkWidget::finishQueue(const QString &message)
{
    if (m_placeTimer) {
        m_placeTimer->stop();
    }
    // Remember this batch so the next generation can clean it up
    if (!m_previewOnly && !m_generatedBinIds.isEmpty()) {
        m_lastBatchBinIds = m_generatedBinIds;
        m_lastBatchFiles = m_generatedFiles;
        m_lastBatchImageBinIds = m_imageBinIds.values();
        m_lastBatchSubtitleIds = m_generatedSubtitleIds;
        m_lastBatchTexts = m_generatedTexts;
    }
    m_running = false;
    m_queue.clear();
    m_currentReply = nullptr;
    m_generateButton->setEnabled(true);
    m_lineButton->setEnabled(true);
    m_previewButton->setEnabled(true);
    m_cancelButton->setVisible(false);
    m_progress->setVisible(false);
    m_status->setText(message);
    pCore->displayMessage(message, m_failed == 0 && !m_cancelled ? MessageType::InformationMessage : MessageType::ErrorMessage, 500);
}

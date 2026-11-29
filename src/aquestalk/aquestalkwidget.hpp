/*
    SPDX-FileCopyrightText: 2026 Kdenlive AquesTalk fork contributors

    SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL
*/

#pragma once

#include <QList>
#include <QMap>
#include <QStringList>
#include <QWidget>

class QAudioOutput;
class TimelineWidget;

class QTimer;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QMediaPlayer;
class QNetworkAccessManager;
class QNetworkReply;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;

/** @class AquesTalkWidget
    @brief Dock widget that generates speech with an aquestalk-server
           (https://github.com/Lqm1/aquestalk-server, OpenAI compatible API)
           and adds the resulting WAV files to the project bin.

    One line of text = one utterance, generated sequentially.
    Per-line overrides:
      - Character preset:  "name> text"   (presets: name:voice:speed)
      - Inline override:   "[f2@1.2] text" or "[f2] text"
    A reading-correction dictionary (before=after lines) is applied to the
    spoken text only; subtitles keep the original text.
    Optionally places the generated clips on the timeline (first audio
    track, at the playhead) and adds subtitles to the timeline's subtitle
    track (falling back to an .srt file next to the WAVs).
    The server itself is external: this widget only speaks HTTP to it.
*/
class AquesTalkWidget : public QWidget
{
    Q_OBJECT
public:
    explicit AquesTalkWidget(QWidget *parent = nullptr);
    ~AquesTalkWidget() override;

private Q_SLOTS:
    void slotGenerate();
    void slotGenerateLine();
    void slotPreviewLine();
    void slotCancel();
    void slotEditPresets();
    void slotReplyFinished(QNetworkReply *reply);

private:
    struct Line {
        QString spokenText;
        QString displayText;
        QString voice;
        double speed{1.0};
        QString character;
        QString imagePath;
        QString imageOpenPath;
        // Silence inserted after this line on the timeline, derived from
        // trailing punctuation (、 = 0.3s, 。 = 0.6s): a pause at the very
        // end of an utterance is inaudible in the WAV itself, so it is
        // realised as a gap between the placed clips instead.
        double gapAfter{0.0};
    };
    struct Preset {
        QString name;
        QString voice{QStringLiteral("f1")};
        double speed{1.0};
        QString image;     // standing image, mouth closed / normal
        QString imageOpen; // standing image, mouth open (lip-sync)
        QString subtitleColor;  // "#RRGGBB", empty = default
        QString outlineColor;   // "#RRGGBB", empty = default
        int subtitleSize{0};    // 0 = default
        bool subtitleBold{false};
    };

    void startQueue(const QList<Line> &lines, bool previewOnly);
    QList<Line> parseLines(const QStringList &rawLines) const;
    Line parseLine(const QString &raw) const;
    QMap<QString, Preset> presets() const;
    QList<QPair<QString, QString>> dictionary() const;
    QString currentLineText() const;
    void sendNext();
    void finishQueue(const QString &message);
    int placeOnTimeline();
    void placeCharacterImages(TimelineWidget *timeline, int startPosition);
    // Timeline insertion must wait until the bin clips' analysis jobs have
    // finished: inserting synchronously right after bin import deadlocks
    // against the ClipController lock held by the analysis thread.
    void beginDeferredPlacement();
    void tryPlaceStep();
    bool clipsReady(const QList<QString> &binIds) const;
    void finishWithPlacement(int placedPosition, const QString &placementNote);
    QString writeSubtitles();
    QString writeAssSubtitles(const QMap<QString, Preset> &presetsByName);
    bool addSubtitlesToTrack(const QString &srtPath, int offsetFrames);
    QString outputDirectory() const;
    QString uniqueFilePath(const QString &baseName, const QString &extension = QStringLiteral("wav")) const;
    static double wavDurationSeconds(const QByteArray &wav);
    static QString buildDisplayText(const QString &text);
    // Lip-sync: per-window mouth-open flags from the WAV amplitude envelope
    static QList<bool> wavMouthEnvelope(const QByteArray &wav, double windowSeconds);
    static constexpr double kMouthWindowSeconds = 0.09;
    // Phonetic notation: lines containing notation markers are sent to the
    // server with "raw": true (needs the patched aquestalk-server, which
    // then skips its text conversion). Hiragana is normalised to katakana
    // for raw lines, as the notation is katakana-based.
    static bool containsNotation(const QString &text);
    static QString toKatakana(const QString &text);

    QLineEdit *m_serverEdit{nullptr};
    QComboBox *m_voiceCombo{nullptr};
    QDoubleSpinBox *m_speedSpin{nullptr};
    QCheckBox *m_placeCheck{nullptr};
    QCheckBox *m_subtitleCheck{nullptr};
    QPlainTextEdit *m_textEdit{nullptr};
    QPushButton *m_generateButton{nullptr};
    QPushButton *m_lineButton{nullptr};
    QPushButton *m_previewButton{nullptr};
    QPushButton *m_presetsButton{nullptr};
    QPushButton *m_cancelButton{nullptr};
    QProgressBar *m_progress{nullptr};
    QLabel *m_status{nullptr};

    QNetworkAccessManager *m_network{nullptr};
    QNetworkReply *m_currentReply{nullptr};
    QMediaPlayer *m_player{nullptr};
    QAudioOutput *m_audioOutput{nullptr};
    QTimer *m_placeTimer{nullptr};
    int m_placeAttempts{0};
    int m_placePhase{0};
    QMap<QString, QString> m_imageBinIds;

    // Previous generation batch, auto-deleted (bin clips + WAV files)
    // when the next generation starts
    QStringList m_lastBatchBinIds;
    QStringList m_lastBatchFiles;
    QStringList m_lastBatchImageBinIds;
    QString m_lastSrtPath;
    QList<int> m_lastBatchSubtitleIds;
    QStringList m_lastBatchTexts;
    QList<int> m_generatedSubtitleIds;
    void cleanupPreviousBatch();

    QList<Line> m_queue;
    QStringList m_generatedBinIds;
    QStringList m_generatedTexts;
    QStringList m_generatedImages;
    QStringList m_generatedImagesOpen;
    QStringList m_generatedCharacters;
    QList<QList<bool>> m_generatedMouths;
    QList<double> m_generatedGaps;
    QStringList m_generatedFiles;
    QList<double> m_generatedDurations;
    QString m_batchStamp;
    int m_total{0};
    int m_done{0};
    int m_failed{0};
    bool m_running{false};
    bool m_cancelled{false};
    bool m_previewOnly{false};
};

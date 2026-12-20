#pragma once

#include <QPlainTextEdit>
#include <QString>
#include <QStringList>
#include <QWidget>

struct DiffLine {
    enum Kind { Context, Added, Removed, HunkHeader, SectionHeader };
    Kind kind = Context;
    QString text;
};

// Visualizzatore di differenze riga per riga con supporto Chiaro / Scuro
// e distinzione chiara tra modifiche preparate nell'indice e non preparate.
class DiffView : public QPlainTextEdit {
    Q_OBJECT
public:
    explicit DiffView(QWidget *parent = nullptr);

    void setUnifiedDiff(const QString &title, const QString &stagedDiff, const QString &unstagedDiff);
    void setTextComparison(const QString &oldLabel, const QString &oldText,
                           const QString &newLabel, const QString &newText);
    void clearDiff();
    void applyTheme();

    // Calcola un diff riga per riga semplice tra due testi (per confronto modifiche su disco).
    static QVector<DiffLine> computeLineDiff(const QString &oldText, const QString &newText);
    static QVector<DiffLine> parseUnifiedDiff(const QString &unified);

private:
    void renderLines();

    QVector<DiffLine> m_lines;
};

class QLabel;

// Pannello laterale per la visualizzazione delle differenze Git con intestazione e pulsante di chiusura.
class GitDiffPane : public QWidget {
    Q_OBJECT
public:
    explicit GitDiffPane(QWidget *parent = nullptr);

    DiffView *diffView() const { return m_view; }
    void showGitDiff(const QString &relPath, const QString &stagedDiff, const QString &unstagedDiff);
    void applyTheme();

private:
    QWidget *m_header = nullptr;
    QLabel *m_title = nullptr;
    DiffView *m_view = nullptr;
};

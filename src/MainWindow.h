#pragma once

#include "PreviewController.h"

#include <QMainWindow>

class LatexEditor;
class PdfView;
class QLabel;
class QPlainTextEdit;
class QSplitter;
class QToolButton;
class QWidget;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget *parent = nullptr);

    // Apre un file .tex (lettura asincrona). trusted = abilita subito la compilazione.
    void openFile(const QString &path, bool trusted = false);

    LatexEditor *editor() const { return m_editor; }
    PdfView *pdfView() const { return m_pdf; }
    PreviewController *preview() const { return m_preview; }
    QString statusText() const;
    QString errorText() const;
    bool fileLoaded() const { return m_loaded; }
    const CompileResult &lastResult() const { return m_lastResult; }
    void setSimulatedDelay(int ms);
    void setExportPathForTest(const QString &path) { m_exportPathOverride = path; }
    double lastPreviewMs() const { return m_lastVisibleMs; }
    quint64 lastShownRevision() const { return m_lastShownRev; } // revisione disegnata sullo schermo
    void exportPdf(); // Ctrl+E: compilazione completa, poi scelta del file

    // Vista singola o doppia (F6 / Ctrl+\).
    enum class ViewMode { Split, SourceOnly, PdfOnly };
    ViewMode viewMode() const { return m_viewMode; }
    void setViewMode(ViewMode mode);

signals:
    void fileOpened();

protected:
    void closeEvent(QCloseEvent *e) override;

private:
    void buildUi();
    void onResult(const CompileResult &r);
    void refreshStatus();
    void showDetails();
    void save();
    void finishExport(const CompileResult &r);
    void loadBibKeys();
    void setTrusted(bool trusted);
    void toggleSingleView();

    LatexEditor *m_editor = nullptr;
    PdfView *m_pdf = nullptr;
    PreviewController *m_preview = nullptr;
    QSplitter *m_split = nullptr;
    QWidget *m_pdfPane = nullptr;
    QToolButton *m_statusChip = nullptr;
    QLabel *m_pdfInfo = nullptr;
    QLabel *m_projectLabel = nullptr;
    QLabel *m_errorLabel = nullptr;
    QLabel *m_hintLabel = nullptr;
    QToolButton *m_onSaveButton = nullptr;
    QToolButton *m_logButton = nullptr;
    QWidget *m_trustBar = nullptr;
    QPlainTextEdit *m_logView = nullptr;
    QAction *m_slowAction = nullptr;

    QString m_path;
    bool m_loaded = false;
    bool m_lastFailed = false;
    int m_errorLine = 0;
    CompileResult m_lastResult;
    double m_lastVisibleMs = -1;
    quint64 m_lastShownRev = 0;
    bool m_exportRequested = false;
    QString m_exportPathOverride;
    ViewMode m_viewMode = ViewMode::Split;
    QList<int> m_splitSizes;
};

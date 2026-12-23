#pragma once

#include "SyncTex.h"

#include "DocumentController.h"
#include "PreviewController.h"

#include <QColor>
#include <QObject>
#include <QString>

#include <functional>
#include <optional>

class PdfView;
class ProjectContext;
class SyncTexRunner;
class QWidget;

struct LatexStatusView {
    QString chipText;
    QColor chipColor;
    QString pdfInfoText;
    bool syncTexStale = false;
};

// Coordinatore dedicato a LaTeX (anteprima, esportazione PDF, SyncTeX bidirezionale,
// indicizzazione .bib/\label, risoluzione documento principale e documento di prova).
class LatexCoordinator : public QObject {
    Q_OBJECT
public:
    LatexCoordinator(DocumentController *docs,
                     ProjectContext *project,
                     PdfView *pdf,
                     QWidget *hostWindow,
                     std::function<DocumentRecord *()> activeDocProvider,
                     QObject *parent = nullptr);

    PreviewController *preview() const { return m_preview; }
    SyncTexRunner *syncTex() const { return m_syncTex; }
    const CompileResult &lastResult() const { return m_lastResult; }
    double lastVisibleMs() const { return m_lastVisibleMs; }
    quint64 lastShownRevision() const { return m_lastShownRev; }
    QString currentMainRelPath() const { return m_preview ? m_preview->mainRelPath() : QString(); }

    // Quando ricompilare (Manual predefinito: solo con Ricompila / F5), ricordato tra le sessioni.
    static PreviewController::Mode savedPreviewMode();
    void setPreviewMode(PreviewController::Mode mode);

    void setInstanceId(const QString &instanceId);
    void setSimulatedDelay(int ms);
    void setExportPathForTest(const QString &path) { m_exportPathOverride = path; }

    void configureProjectForDoc(DocumentRecord *doc, bool interactiveAmbiguity = true);
    bool isDocTrustedForCompile(const DocumentRecord *doc) const;
    void chooseMainDocumentInteractive(DocumentRecord *doc);
    void notifyActiveSourceEdited(DocumentRecord *doc);
    void setRememberedMain(const QString &chapterRelPath, const QString &mainRelPath);
    void loadBibKeysForDoc(DocumentRecord *doc);
    QHash<QString, QByteArray> openLatexOverlays() const;
    // Cartella da cui LaTeX risolve i percorsi relativi: quella del documento principale (vuota se senza nome).
    QString baseDirFor(const DocumentRecord *doc) const;
    // Per un capitolo: aggiunge il pacchetto al documento principale (nella sua scheda se è aperto, altrimenti
    // nel file) e lo dice nella barra di stato. Senza, la compilazione si fermerebbe.
    void ensureMainPackage(const DocumentRecord *chapter, const QString &package);
    quint64 currentTargetRev() const { return m_targetSourceRev; }
    bool hasPendingExport() const { return m_pendingExport.has_value(); }
    void cancelPendingExport() { m_pendingExport.reset(); }

    bool isSyncTexMapStale() const;
    void syncTexForwardAt(int line1Based, int col0Based, bool isAutomatic = false);
    void syncTexInverseAt(int page1Based, double xPt, double yPt, const PdfWordContext &word = {});

    void exportPdf();
    // Compila e salva <nome>.pdf accanto al sorgente. Chiede prima di sostituire un PDF non salvato da Lesto.
    void savePdfBesideSource();
    void setReplaceQuestion(std::function<bool(const QString &)> ask) { m_askReplace = std::move(ask); }
    void handleErrorLinkClicked();
    LatexStatusView statusSummary() const;
    QString detailsTooltip() const;
    QColor currentErrorColor() const;

    // Prepara i file dell'esempio incorporato in AppData e restituisce il percorso di dimostrazione.tex.
    static QString ensureSampleFilesPrepared();

signals:
    void statusChanged();
    void errorBannerChanged(const QString &htmlText, const QColor &color);
    void logUpdated(const QString &logText);
    void slowCompilesDetected(bool slow, int debounceMs);
    void statusMessage(const QString &msg, int timeoutMs);
    void openLocationRequested(const QString &absPath, int line1Based, int col0Based);

private:
    bool shouldCompileOnActivate(bool targetChanged) const;
    void onCompileResult(const CompileResult &r);
    void finishExport(const CompileResult &r);

    DocumentController *m_docs = nullptr;
    ProjectContext *m_project = nullptr;
    PdfView *m_pdf = nullptr;
    QWidget *m_host = nullptr;
    QString sourceText(const QString &path) const;
    PdfWordContext m_clickedWord; // ultima parola cliccata nel PDF, in attesa della riga da SyncTeX
    std::function<DocumentRecord *()> m_activeDocProvider;

    PreviewController *m_preview = nullptr;
    SyncTexRunner *m_syncTex = nullptr;

    CompileResult m_lastResult;
    QString m_displayedPdfPath;
    QString m_errorFile;
    int m_errorLine = 0;
    bool m_lastFailed = false;
    bool m_errorIsWarning = false;
    double m_lastVisibleMs = -1;
    quint64 m_lastShownRev = 0;
    quint64 m_targetSourceRev = 0; // #19: revisione monotona dell'insieme sorgenti del target corrente

    // N5: ogni esportazione è legata a (requestId, targetGen, projectDir, mainRelPath)
    struct PendingExport {
        quint64 requestId = 0;
        quint64 targetGen = 0;
        QString projectDir;
        QString mainRelPath;
        quint64 requestedRev = 0;
        QString directTargetPath;
    };
    std::optional<PendingExport> m_pendingExport;
    quint64 m_nextExportId = 1;
    QString m_exportPathOverride;
    std::function<bool(const QString &)> m_askReplace;
};

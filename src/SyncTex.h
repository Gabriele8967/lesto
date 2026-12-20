#pragma once

#include <QObject>
#include <QRectF>
#include <QString>

struct SyncTexForwardResult {
    bool ok = false;
    int page1Based = 1;
    QRectF pdfPointRect; // coordinate pagina PDF in punti tipografici (origine in alto a sinistra)
    QString error;
};

struct SyncTexInverseResult {
    bool ok = false;
    QString absSourcePath; // mappato alla cartella reale del progetto (non alla cache!)
    int line1Based = 1;
    int col0Based = 0;
    QString error;
};

// Wrapper asincrono per SyncTeX bidirezionale (spec §6.6):
// - forwardSearch: sorgente (file, riga, colonna) → pagina e rettangolo nel PDF;
// - inverseSearch: PDF (pagina, xPt, yPt) → file reale del progetto e riga.
class SyncTexRunner : public QObject {
    Q_OBJECT
public:
    explicit SyncTexRunner(QObject *parent = nullptr);

    static bool isAvailable();

    // Parser testabili dell'output del comando `synctex`.
    static SyncTexForwardResult parseViewOutput(const QString &stdoutText);
    static SyncTexInverseResult parseEditOutput(const QString &stdoutText,
                                                const QString &mirrorSrcDir,
                                                const QString &projectDir);

    void forwardSearch(const QString &projectDir,
                       const QString &mirrorSrcDir,
                       const QString &pdfPath,
                       const QString &sourceAbsPath,
                       int line1Based,
                       int col0Based);

    void inverseSearch(const QString &projectDir,
                       const QString &mirrorSrcDir,
                       const QString &pdfPath,
                       int page1Based,
                       double xPt,
                       double yPt);

signals:
    void forwardReady(const SyncTexForwardResult &result);
    void inverseReady(const SyncTexInverseResult &result);
};

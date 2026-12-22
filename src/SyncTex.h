#pragma once

#include <QObject>
#include <QRectF>
#include <QString>
#include <QStringList>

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

// Parola cliccata nel PDF con le vicine: SyncTeX indica solo la riga, le parole dicono il punto esatto.
struct PdfWordContext {
    QString word;       // già normalizzata con SyncTexRunner::plainWord
    QStringList before; // dalla più vicina alla più lontana
    QStringList after;
};
Q_DECLARE_METATYPE(PdfWordContext)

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

    // Minuscole, senza accenti né legature: «ﬁnitezza», «perch´e» e «perch\\'e» diventano confrontabili.
    static QString plainWord(const QString &raw);
    // Le parole di un testo estratto dal PDF, come (posizione, lunghezza).
    static QVector<QPair<int, int>> pdfWords(const QString &pageText);
    // Posizione in `source` della parola cliccata, cercata attorno a line1Based (che può essere vecchia di
    // qualche modifica). -1 se la parola non viene dal sorgente, per esempio un numero di pagina.
    static int locateWord(const QString &source, int line1Based, const PdfWordContext &context);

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

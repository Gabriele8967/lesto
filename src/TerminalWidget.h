#pragma once

#include "PtyProcess.h"

#include <QColor>
#include <QPlainTextEdit>
#include <QTimer>
#include <QWidget>

class QLabel;

// Widget terminale / output esecuzione collegato a un PtyProcess reale:
// - gestisce input interattivo (shell, scanf, input()), Ctrl+C/D/Z, frecce, copia/incolla;
// - interpreta sequenze ANSI/VT100 (colori SGR Chiaro/Scuro, \r, \b, CSI K/J);
// - aggiorna l'output a gruppi (batch 20 ms) con storico limitato a 10.000 righe
//   e barra di avviso sulle eventuali righe scartate (spec §4);
// - clic su un errore con file:riga apre il punto corrispondente.
class TerminalWidget : public QWidget {
    Q_OBJECT
public:
    explicit TerminalWidget(QWidget *parent = nullptr);
    ~TerminalWidget() override;

    bool startProcess(const QString &program, const QStringList &args, const QString &workingDir,
                      const QStringList &extraEnv = {});
    bool isRunning() const { return m_pty.isRunning(); }
    void stopProcess();
    void sendText(const QString &text);
    void sendRaw(const QByteArray &data);
    void appendSystemMessage(const QString &text, bool isError = false);
    void clearOutput();
    void setBaseWorkingDir(const QString &dir) { m_baseDir = dir; }
    void focusTerminal();
    void applyTheme();

    QString plainText() const;
    qint64 droppedLines() const { return m_droppedLines; }
    int visibleLineCount() const;

    // Estrae (file, riga, colonna) da una riga di errore GCC/Clang/Rust/Go/Python.
    static bool parseErrorLocation(const QString &line, const QString &baseDir,
                                   QString &outFile, int &outLine, int &outCol);

    static constexpr int kMaxScrollbackLines = 10000;

signals:
    void processFinished(int exitCode, bool crashed);
    void errorLocationClicked(const QString &filePath, int line1Based, int col0Based);

protected:
    bool eventFilter(QObject *obj, QEvent *e) override;
    void resizeEvent(QResizeEvent *e) override;

private:
    void onPtyOutput(const QByteArray &data);
    void flushPendingOutput();
    void processAnsiChunk(const QByteArray &bytes);
    void applySgr(const QString &params);
    void updateDroppedBanner();
    void syncPtySize();

    PtyProcess m_pty;
    QPlainTextEdit *m_view = nullptr;
    QLabel *m_droppedBanner = nullptr;
    QString m_baseDir;

    // Buffer di accumulo per aggiornamenti a gruppi (non blocca mai la UI su flood)
    QByteArray m_pendingRaw;
    QTimer m_flushTimer;
    qint64 m_droppedLines = 0;
    qint64 m_droppedBytesFromFlood = 0;

    // Stato parser ANSI
    enum class ParseState { Normal, Esc, Csi, Osc };
    ParseState m_parseState = ParseState::Normal;
    QByteArray m_escBuf;
    QColor m_curFg;
    QColor m_curBg;
    bool m_curBold = false;
    bool m_curUnderline = false;
};

#pragma once

#include "PtyProcess.h"

#include <QAbstractScrollArea>
#include <QColor>
#include <QFont>
#include <QTimer>
#include <QVector>
#include <QWidget>

#include <deque>
#include <vterm.h>

class QLabel;

// Emulatore terminale reale basato su libvterm + griglia celle QPainter:
// - supporto completo ANSI/VT100/VT220/xterm (CSI A/B/C/D/G/H/J/K/L/M/P/@/X/r,
//   colori 16/256/24-bit, OSC BEL e ESC \, schermo alternativo ?1049h/l,
//   modalità tasti applicazione DECCKM, bracketed paste ?2004h/l, UTF-8 incrementale,
//   ridimensionamento e reflow);
// - scrollback limitato a 10.000 righe con barra di avviso sulle righe scartate;
// - aggiornamenti raggruppati per restare fluido anche sotto flood continuo;
// - selezione testo + copia/incolla asincrono (nessuna perdita su EAGAIN);
// - clic su errori con file:riga apre il punto corrispondente;
// - piena copertura temi Chiaro / Scuro.
class TerminalWidget : public QWidget {
    Q_OBJECT
public:
    explicit TerminalWidget(QWidget *parent = nullptr);
    ~TerminalWidget() override;

    bool startProcess(const QString &program, const QStringList &args, const QString &workingDir,
                      const QStringList &extraEnv = {});
    bool isRunning() const { return m_pty.isRunning() || m_pendingFinish; }
    void stopProcess();
    void sendText(const QString &text);
    void sendRaw(const QByteArray &data);
    void appendSystemMessage(const QString &text, bool isError = false);
    void clearOutput();
    void setBaseWorkingDir(const QString &dir) { m_baseDir = dir; }
    void focusTerminal();
    void applyTheme();

    QString plainText() const;
    QString activeScreenText() const;
    bool isAltScreen() const;
    qint64 droppedLines() const;
    int visibleLineCount() const;
    int terminalRows() const;
    int terminalCols() const;
    QColor cellForegroundColor(int screenRow, int screenCol) const;

    // Estrae (file, riga, colonna) da una riga di errore GCC/Clang/Rust/Go/Python.
    static bool parseErrorLocation(const QString &line, const QString &baseDir,
                                   QString &outFile, int &outLine, int &outCol);

    static constexpr int kMaxScrollbackLines = 10000;

signals:
    void processFinished(int exitCode, bool crashed);
    void errorLocationClicked(const QString &filePath, int line1Based, int col0Based);

private:
    class GridView;
    void onPtyOutput(const QByteArray &data);
    void flushPendingOutput();
    void compactPendingIfNeeded();
    int pendingByteCount() const { return m_pendingRaw.size() - m_pendingOffset; }
    void updateDroppedBanner();

    PtyProcess m_pty;
    GridView *m_grid = nullptr;
    QLabel *m_droppedBanner = nullptr;
    QString m_baseDir;

    QByteArray m_pendingRaw;
    int m_pendingOffset = 0;
    QByteArray m_utf8Tail;
    QTimer m_flushTimer;
    qint64 m_floodDroppedLines = 0;
    bool m_pendingFinish = false;
    int m_pendingExitCode = 0;
    bool m_pendingCrashed = false;
};

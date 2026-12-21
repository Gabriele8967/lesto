#pragma once

#include <QDialog>
#include <QPointer>
#include <QProcess>
#include <QStringList>
#include <QTimer>
#include <QVector>

#include <atomic>
#include <memory>

class QLabel;
class QLineEdit;
class QListWidget;

// Ricerca rapida file (Ctrl+P): cerca per nome o frammenti di percorso,
// popolando i primi risultati in streaming mentre l'indicizzazione prosegue.
class QuickOpenDialog : public QDialog {
    Q_OBJECT
public:
    explicit QuickOpenDialog(QWidget *parent = nullptr);
    ~QuickOpenDialog() override;

    void openForProject(const QString &rootDir);
    QString selectedFilePath() const { return m_selectedPath; }

    // Funzione di punteggio testabile (restituisce >= 0 se matcha, -1 altrimenti).
    static int matchScore(const QString &relPath, const QString &query);

signals:
    void fileChosen(const QString &absPath);

protected:
    bool eventFilter(QObject *obj, QEvent *e) override;
    void hideEvent(QHideEvent *e) override;

private:
    struct FileEntry {
        QString relPath;
        QString lowerPath;
        int fileNamePos = 0; // indice subito dopo l'ultimo '/' (0 se nella radice)
    };

    static int matchEntryScore(const FileEntry &entry, const QString &lowQuery, const QStringList &tokens);
    void startIndexing();
    void stopIndexing();
    void releaseIndexMemory();
    void appendFilesBatch(const QStringList &relPaths);
    void updateResults();
    void acceptCurrent();

    QString m_rootDir;
    QVector<FileEntry> m_allFiles;
    QString m_selectedPath;
    bool m_indexing = false;
    bool m_capped = false;
    QByteArray m_rgBuffer;

    QLineEdit *m_input = nullptr;
    QListWidget *m_list = nullptr;
    QLabel *m_status = nullptr;
    QTimer m_updateTimer;
    QPointer<QProcess> m_rgProc;
    std::shared_ptr<std::atomic<bool>> m_cancelFlag;
};

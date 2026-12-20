#pragma once

#include <QDialog>
#include <QPointer>
#include <QProcess>
#include <QStringList>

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

private:
    void startIndexing();
    void stopIndexing();
    void appendFilesBatch(const QStringList &relPaths);
    void updateResults();
    void acceptCurrent();

    QString m_rootDir;
    QStringList m_allFiles;
    QString m_selectedPath;
    bool m_indexing = false;
    QByteArray m_rgBuffer;

    QLineEdit *m_input = nullptr;
    QListWidget *m_list = nullptr;
    QLabel *m_status = nullptr;
    QPointer<QProcess> m_rgProc;
    std::shared_ptr<std::atomic<bool>> m_cancelFlag;
};

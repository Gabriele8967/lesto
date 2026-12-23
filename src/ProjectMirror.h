#pragma once

#include <QDateTime>
#include <QHash>
#include <QString>
#include <QStringList>

// Copia privata del progetto in una cache esterna al repository.
// Riproduce la struttura relativa di sorgenti, immagini e bibliografia,
// aggiorna solo i file cambiati e sovrascrive i file aperti con il testo
// non ancora salvato. Non è thread-safe: va usata da un solo lavoratore alla volta.
class ProjectMirror {
public:
    struct Stats {
        int scanned = 0;
        int copied = 0;
        int removed = 0;
        qint64 bytesCopied = 0;
        bool truncated = false; // cartella troppo grande: copiati solo i file vicini al documento
        QString error;
    };

    ProjectMirror(QString projectDir, QString workDir);

    // overlays: percorso relativo → contenuto della bozza aperta (UTF-8).
    // focusRelDir: sottocartella del documento principale su cui ripiegare se la radice supera i limiti.
    Stats sync(const QHash<QString, QByteArray> &overlays, const QString &focusRelDir = {});

    // Elenco delle sottocartelle (relative) presenti nella copia, per ricrearle
    // nella cartella degli output (\include di file in sottocartelle).
    QStringList directories() const { return m_dirs; }

    static bool isExcludedName(const QString &name, bool isDir);

    static constexpr int kMaxFiles = 5000;
    static constexpr qint64 kMaxBytes = 512ll * 1024 * 1024;

private:
    struct Entry {
        qint64 size = -1;
        QDateTime mtime;
    };
    QString m_projectDir;
    QString m_workDir;
    QHash<QString, Entry> m_known;        // file del progetto già copiati
    QHash<QString, QByteArray> m_overlayHash; // ultima bozza scritta per percorso
    bool m_projectTooBig = false;
    QStringList m_dirs;
};

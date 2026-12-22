#pragma once

#include <QHash>
#include <QObject>
#include <QSet>
#include <QStringList>
#include <QThread>
#include <QTimer>

#include <functional>

class LatexEditor;

// Dizionari hunspell di sistema, caricati a richiesta in un thread a parte. La libreria si apre solo se c'è:
// senza, il controllo ortografico semplicemente non compare.
class SpellService : public QObject {
    Q_OBJECT
public:
    static SpellService &instance();
    ~SpellService() override;

    bool available(const QString &language) const; // "it", "en"…
    // Ortografia già nota (true/false), altrimenti la chiede e risponde con checked().
    enum class Verdict { Unknown, Good, Bad };
    Verdict verdict(const QString &language, const QString &word) const;
    void request(const QString &language, const QStringList &words);
    void suggest(const QString &language, const QString &word, std::function<void(const QStringList &)> done);
    void addToUserDictionary(const QString &word);
    static QString dictionaryFor(const QString &language); // percorso senza estensione, vuoto se manca

signals:
    void checked(const QString &language);

private:
    SpellService();
    struct Engine;
    Engine *m_engine; // vive nel thread
    QThread m_thread;
    QHash<QString, bool> m_known; // "it:parola"
    QSet<QString> m_pending;
    QSet<QString> m_user;
    bool m_library = false;
};

// Sottolinea gli errori nella parte visibile di un documento LaTeX, quando ci si ferma.
class SpellMarker : public QObject {
    Q_OBJECT
public:
    static constexpr int kIndicator = 13;
    explicit SpellMarker(LatexEditor *editor);

    void setEnabled(bool on);
    bool isEnabled() const { return m_enabled; }
    void schedule();
    // Parola segnata sotto quella posizione (byte), se c'è.
    QString misspelledAt(int pos, int *start = nullptr) const;
    QString language() const { return m_language; }
    int markedForTest() const { return m_marked; }

    static QString languageOf(const QString &source); // da babel/polyglossia, altrimenti quella di sistema

private:
    void check();
    LatexEditor *m_editor;
    QTimer m_timer;
    QString m_language;
    quint64 m_languageRev = ~quint64(0);
    bool m_enabled = false;
    int m_marked = 0;
};

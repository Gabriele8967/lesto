#pragma once

#include <QHash>
#include <QJsonObject>
#include <QMutex>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <memory>

struct RunStepSpec {
    QString program;
    QStringList args;
    QString cwd;
};

struct LanguageServerSpec {
    QString program;
    QStringList args;
    QString languageId; // id LSP (se vuoto usa profile.id)
};

struct IndentRules {
    bool useTabs = false;
    int tabWidth = 4;
    QStringList increaseAfterChars;     // es. "{", "(", "[", ":"
    QStringList increaseAfterPatterns;  // regex su riga ripulita da stringhe e commenti
    QStringList decreaseOnChars;        // es. "}", ")", "]"
    QStringList decreaseOnKeywords;     // es. "else", "elif", "except", "fi", "done", "end"
    QStringList dedentAfterKeywords;    // es. "return", "break", "continue", "pass", "raise"
    bool htmlXmlTags = false;           // tag HTML/XML (<tag>...</tag>)
    bool latexEnvs = false;             // ambienti LaTeX (\begin{...} / \end{...})
    bool autoClose = true;
};

struct LanguageProfile {
    QString id;              // es. "c", "cpp", "rust", "go", "python", "java", "latex", "text"
    QString label;           // es. "C", "Rust", "Python", "Java", "LaTeX"
    QStringList extensions;  // es. {".c", ".h"}
    QStringList filenamePatterns; // es. {"Makefile", "GNUmakefile", "*.mk"}
    QStringList shebangNames;     // es. {"python", "python3"}
    QStringList aliases;          // alias per modeline (vim/emacs)
    QString defaultExtension;// es. ".c"
    QString highlight;       // es. "c", "cpp", "rust", "go", "python", "java", "latex", "text"
    QStringList keywords;    // parole chiave (per completamento locale + evidenziazione)
    QStringList types;       // tipi / parole chiave secondarie
    QString lineComment;     // es. "//", "#", "%", "--", ";"
    QString blockCommentStart;
    QString blockCommentEnd;
    bool caseInsensitiveKeywords = false;
    bool nestedBlockComments = false;
    bool supportsRawStrings = false;
    bool supportsBacktickStrings = false;
    bool supportsTripleQuotes = false;
    IndentRules indent;
    QString templateCode;    // modello minimo disponibile su richiesta
    QVector<RunStepSpec> runSteps;       // passi per prova singola / generico
    LanguageServerSpec languageServer;   // eventuale server LSP
    bool isLatex = false;
    bool isUserDefined = false;
    QString sourceJsonPath;
};

struct ToolStatus {
    bool buildAvailable = true;
    bool lspAvailable = true;
    QString buildExecutable;
    QString lspExecutable;
    QString summaryMessage; // es. "Manca clangd. Puoi comunque compilare con GCC."
};

// Registro dei profili di linguaggio (integrati + JSON utente), ultimi 4 usati e
// percorsi personalizzati degli strumenti configurati dall'utente.
class LanguageRegistry : public QObject {
    Q_OBJECT
public:
    static LanguageRegistry &instance();

    const QVector<LanguageProfile> &profiles() const { return m_profiles; }
    // Istantanea immutabile O(1) thread-safe per i worker di lettura/rilevamento asincrono (N6).
    std::shared_ptr<const QVector<LanguageProfile>> snapshotProfiles() const;
    static const LanguageProfile *findInSnapshot(const QVector<LanguageProfile> &profiles, const QString &id);
    const LanguageProfile *findById(const QString &id) const;
    const LanguageProfile *detectForFile(const QString &filePath) const;

    // Ultimi 4 linguaggi usati (in cima al selettore).
    QStringList recentLanguageIds() const;
    void recordUsed(const QString &id);

    // Percorsi personalizzati degli strumenti ("Configura").
    QString configuredTool(const QString &langId, const QString &role) const; // role: "compiler" o "lsp"
    void setConfiguredTool(const QString &langId, const QString &role, const QString &exePath);

    // Risolve l'eseguibile reale (override utente → PATH).
    QString resolveExecutable(const QString &langId, const QString &role, const QString &defaultProgram) const;
    ToolStatus checkToolStatus(const QString &langId) const;

    // Caricamento profili JSON utente (~/.config/Lesto/languages/*.json + opzionali).
    QString userProfilesDir() const;
    void reloadUserProfiles(const QString &extraDir = {});
    static bool parseProfileJson(const QJsonObject &obj, LanguageProfile &out, QString *error = nullptr);

    // Sostituzione variabili in singoli argomenti: {file}, {fileDir}, {fileBase}, {projectDir}, {outBinary}, {outDir}.
    static QString substituteVar(const QString &tpl, const QHash<QString, QString> &vars);
    static QStringList substituteArgs(const QStringList &args, const QHash<QString, QString> &vars);

signals:
    void profilesChanged();
    void toolsChanged();

private:
    LanguageRegistry();
    void initBuiltins();
    void loadJsonDir(const QString &dirPath);

    mutable QMutex m_profilesMutex;
    QVector<LanguageProfile> m_builtins;
    QVector<LanguageProfile> m_profiles;
    std::shared_ptr<const QVector<LanguageProfile>> m_profilesSnapshot;
    QStringList m_recent;
    mutable QHash<QString, QString> m_exeCache;
};

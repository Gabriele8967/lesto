#pragma once

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>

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

struct LanguageProfile {
    QString id;              // es. "c", "cpp", "rust", "go", "python", "latex", "ruby", "text"
    QString label;           // es. "C", "Rust", "Python", "LaTeX"
    QStringList extensions;  // es. {".c", ".h"}
    QString defaultExtension;// es. ".c"
    QString highlight;       // es. "c", "cpp", "rust", "go", "python", "latex", "ruby", "text"
    QStringList keywords;    // parole chiave (per completamento locale + evidenziazione custom)
    QStringList types;       // tipi / parole chiave secondarie
    QString lineComment;     // es. "//", "#", "%"
    QString blockCommentStart;
    QString blockCommentEnd;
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

    QVector<LanguageProfile> m_builtins;
    QVector<LanguageProfile> m_profiles;
    QStringList m_recent;
    mutable QHash<QString, QString> m_exeCache;
};

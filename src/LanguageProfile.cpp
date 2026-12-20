#include "LanguageProfile.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSettings>
#include <QStandardPaths>

LanguageRegistry &LanguageRegistry::instance()
{
    static LanguageRegistry reg;
    return reg;
}

LanguageRegistry::LanguageRegistry()
{
    initBuiltins();
    QSettings s;
    m_recent = s.value(QStringLiteral("languages/recent")).toStringList();
    if (m_recent.isEmpty())
        m_recent = {QStringLiteral("c"), QStringLiteral("python"), QStringLiteral("rust"), QStringLiteral("latex")};
    reloadUserProfiles();
}

void LanguageRegistry::initBuiltins()
{
    m_builtins.clear();

    // 1. C
    {
        LanguageProfile p;
        p.id = "c";
        p.label = "C";
        p.extensions = {".c", ".h"};
        p.defaultExtension = ".c";
        p.highlight = "c";
        p.lineComment = "//";
        p.blockCommentStart = "/*";
        p.blockCommentEnd = "*/";
        p.keywords = {"auto", "break", "case", "const", "continue", "default", "do", "else", "enum", "extern",
                      "for", "goto", "if", "inline", "register", "restrict", "return", "sizeof", "static", "struct",
                      "switch", "typedef", "union", "volatile", "while", "_Bool", "_Static_assert"};
        p.types = {"void", "char", "short", "int", "long", "float", "double", "signed", "unsigned",
                   "size_t", "ssize_t", "int32_t", "int64_t", "uint32_t", "uint64_t", "bool", "FILE"};
        p.templateCode =
            "#include <stdio.h>\n\n"
            "int main(void) {\n"
            "    printf(\"Ciao da C!\\n\");\n"
            "    return 0;\n"
            "}\n";
        p.runSteps = {
            {"cc", {"-std=c17", "-Wall", "-Wextra", "{file}", "-o", "{outBinary}"}, "{fileDir}"},
            {"{outBinary}", {}, "{fileDir}"}
        };
        p.languageServer = {"clangd", {"--background-index=false"}, "c"};
        m_builtins.push_back(p);
    }

    // 2. C++
    {
        LanguageProfile p;
        p.id = "cpp";
        p.label = "C++";
        p.extensions = {".cpp", ".cc", ".cxx", ".hpp", ".hh", ".hxx"};
        p.defaultExtension = ".cpp";
        p.highlight = "cpp";
        p.lineComment = "//";
        p.blockCommentStart = "/*";
        p.blockCommentEnd = "*/";
        p.keywords = {"alignas", "alignof", "auto", "break", "case", "catch", "class", "concept", "const",
                      "constexpr", "consteval", "continue", "co_await", "co_return", "co_yield", "decltype",
                      "default", "delete", "do", "else", "enum", "explicit", "export", "extern", "false", "for",
                      "friend", "goto", "if", "inline", "mutable", "namespace", "new", "noexcept", "nullptr",
                      "operator", "private", "protected", "public", "requires", "return", "sizeof", "static",
                      "static_assert", "struct", "switch", "template", "this", "throw", "true", "try", "typedef",
                      "typename", "union", "using", "virtual", "volatile", "while"};
        p.types = {"void", "bool", "char", "int", "long", "short", "float", "double", "size_t",
                   "std", "string", "vector", "map", "unordered_map", "unique_ptr", "shared_ptr", "optional"};
        p.templateCode =
            "#include <iostream>\n\n"
            "int main() {\n"
            "    std::cout << \"Ciao da C++!\\n\";\n"
            "    return 0;\n"
            "}\n";
        p.runSteps = {
            {"c++", {"-std=c++20", "-Wall", "-Wextra", "{file}", "-o", "{outBinary}"}, "{fileDir}"},
            {"{outBinary}", {}, "{fileDir}"}
        };
        p.languageServer = {"clangd", {"--background-index=false"}, "cpp"};
        m_builtins.push_back(p);
    }

    // 3. Rust
    {
        LanguageProfile p;
        p.id = "rust";
        p.label = "Rust";
        p.extensions = {".rs"};
        p.defaultExtension = ".rs";
        p.highlight = "rust";
        p.lineComment = "//";
        p.blockCommentStart = "/*";
        p.blockCommentEnd = "*/";
        p.keywords = {"as", "async", "await", "break", "const", "continue", "crate", "dyn", "else", "enum",
                      "extern", "false", "fn", "for", "if", "impl", "in", "let", "loop", "match", "mod", "move",
                      "mut", "pub", "ref", "return", "self", "Self", "static", "struct", "super", "trait",
                      "true", "type", "unsafe", "use", "where", "while"};
        p.types = {"bool", "char", "str", "i8", "i16", "i32", "i64", "i128", "isize", "u8", "u16", "u32", "u64",
                   "u128", "usize", "f32", "f64", "String", "Vec", "Option", "Result", "Box", "Rc", "Arc"};
        p.templateCode =
            "fn main() {\n"
            "    println!(\"Ciao da Rust!\");\n"
            "}\n";
        p.runSteps = {
            {"rustc", {"--edition=2021", "{file}", "-o", "{outBinary}"}, "{fileDir}"},
            {"{outBinary}", {}, "{fileDir}"}
        };
        p.languageServer = {"rust-analyzer", {}, "rust"};
        m_builtins.push_back(p);
    }

    // 4. Go
    {
        LanguageProfile p;
        p.id = "go";
        p.label = "Go";
        p.extensions = {".go"};
        p.defaultExtension = ".go";
        p.highlight = "go";
        p.lineComment = "//";
        p.blockCommentStart = "/*";
        p.blockCommentEnd = "*/";
        p.keywords = {"break", "case", "chan", "const", "continue", "default", "defer", "else", "fallthrough",
                      "for", "func", "go", "goto", "if", "import", "interface", "map", "package", "range",
                      "return", "select", "struct", "switch", "type", "var", "true", "false", "nil", "iota"};
        p.types = {"bool", "byte", "complex64", "complex128", "error", "float32", "float64", "int", "int8",
                   "int16", "int32", "int64", "rune", "string", "uint", "uint8", "uint16", "uint32", "uint64",
                   "uintptr", "any"};
        p.templateCode =
            "package main\n\n"
            "import \"fmt\"\n\n"
            "func main() {\n"
            "    fmt.Println(\"Ciao da Go!\")\n"
            "}\n";
        p.runSteps = {
            {"go", {"run", "{file}"}, "{fileDir}"}
        };
        p.languageServer = {"gopls", {}, "go"};
        m_builtins.push_back(p);
    }

    // 5. Python
    {
        LanguageProfile p;
        p.id = "python";
        p.label = "Python";
        p.extensions = {".py", ".pyw"};
        p.defaultExtension = ".py";
        p.highlight = "python";
        p.lineComment = "#";
        p.keywords = {"False", "None", "True", "and", "as", "assert", "async", "await", "break", "class",
                      "continue", "def", "del", "elif", "else", "except", "finally", "for", "from", "global",
                      "if", "import", "in", "is", "lambda", "nonlocal", "not", "or", "pass", "raise", "return",
                      "try", "while", "with", "yield", "match", "case"};
        p.types = {"int", "float", "str", "bool", "list", "dict", "set", "tuple", "bytes", "object", "range", "len", "print", "input"};
        p.templateCode =
            "def main() -> None:\n"
            "    print(\"Ciao da Python!\")\n\n\n"
            "if __name__ == \"__main__\":\n"
            "    main()\n";
        p.runSteps = {
            {"python3", {"{file}"}, "{fileDir}"}
        };
        p.languageServer = {"pyright-langserver", {"--stdio"}, "python"};
        m_builtins.push_back(p);
    }

    // 6. LaTeX
    {
        LanguageProfile p;
        p.id = "latex";
        p.label = "LaTeX";
        p.extensions = {".tex", ".ltx", ".sty", ".cls", ".bib"};
        p.defaultExtension = ".tex";
        p.highlight = "latex";
        p.lineComment = "%";
        p.isLatex = true;
        p.templateCode =
            "\\documentclass[11pt]{article}\n"
            "\\usepackage[utf8]{inputenc}\n"
            "\\usepackage[italian]{babel}\n"
            "\\usepackage{amsmath,amssymb}\n\n"
            "\\title{Titolo}\n"
            "\\author{}\n"
            "\\date{\\today}\n\n"
            "\\begin{document}\n"
            "\\maketitle\n\n"
            "\\section{Introduzione}\n\n"
            "\\end{document}\n";
        p.languageServer = {"texlab", {}, "latex"};
        m_builtins.push_back(p);
    }

    // Linguaggi comuni per uso quotidiano
    auto addExtra = [&](const QString &id, const QString &label, const QStringList &exts, const QString &hl,
                        const QString &comment, const QString &tpl, const QVector<RunStepSpec> &run = {},
                        const LanguageServerSpec &lsp = {}, const QStringList &kws = {}, const QStringList &types = {}) {
        LanguageProfile p;
        p.id = id;
        p.label = label;
        p.extensions = exts;
        p.defaultExtension = exts.isEmpty() ? QStringLiteral(".txt") : exts.first();
        p.highlight = hl;
        p.lineComment = comment;
        p.templateCode = tpl;
        p.runSteps = run;
        p.languageServer = lsp;
        p.keywords = kws;
        p.types = types;
        m_builtins.push_back(p);
    };

    addExtra("javascript", "JavaScript", {".js", ".mjs", ".cjs"}, "javascript", "//",
             "console.log(\"Ciao da JavaScript!\");\n",
             {{"node", {"{file}"}, "{fileDir}"}}, {},
             {"async", "await", "break", "case", "catch", "class", "const", "continue", "default", "else",
              "export", "extends", "false", "finally", "for", "function", "if", "import", "in", "let",
              "new", "null", "of", "return", "switch", "this", "throw", "true", "try", "typeof", "var", "while"});

    addExtra("typescript", "TypeScript", {".ts", ".tsx"}, "javascript", "//",
             "const saluto: string = \"Ciao da TypeScript!\";\nconsole.log(saluto);\n",
             {}, {},
             {"interface", "type", "enum", "implements", "private", "public", "protected", "readonly",
              "const", "let", "function", "return", "if", "else", "for", "while", "import", "export", "async", "await"},
             {"string", "number", "boolean", "void", "any", "unknown", "never", "Promise"});

    addExtra("bash", "Shell (Bash)", {".sh", ".bash"}, "bash", "#",
             "#!/usr/bin/env bash\nset -euo pipefail\necho \"Ciao dalla shell!\"\n",
             {{"bash", {"{file}"}, "{fileDir}"}});

    addExtra("cmake", "CMake", {".cmake"}, "cmake", "#",
             "cmake_minimum_required(VERSION 3.21)\nproject(App LANGUAGES C CXX)\n");
    addExtra("json", "JSON", {".json"}, "json", "", "{\n  \n}\n");
    addExtra("yaml", "YAML", {".yaml", ".yml"}, "yaml", "#", "");
    addExtra("markdown", "Markdown", {".md", ".markdown"}, "markdown", "", "# Titolo\n\n");
    addExtra("html", "HTML", {".html", ".htm"}, "html", "",
             "<!DOCTYPE html>\n<html lang=\"it\">\n<head><meta charset=\"utf-8\"><title></title></head>\n<body>\n</body>\n</html>\n");
    addExtra("css", "CSS", {".css"}, "css", "", "");
    addExtra("sql", "SQL", {".sql"}, "sql", "--", "SELECT 1;\n");
    addExtra("xml", "XML", {".xml", ".svg"}, "xml", "", "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n");
    addExtra("ruby", "Ruby", {".rb"}, "ruby", "#", "puts \"Ciao da Ruby!\"\n",
             {{"ruby", {"{file}"}, "{fileDir}"}}, {"ruby-lsp", {}, "ruby"});
    addExtra("text", "Testo semplice", {".txt"}, "text", "", "");
}

QString LanguageRegistry::userProfilesDir() const
{
    return QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + QStringLiteral("/languages");
}

bool LanguageRegistry::parseProfileJson(const QJsonObject &obj, LanguageProfile &out, QString *error)
{
    const QString id = obj.value(QStringLiteral("id")).toString().trimmed();
    const QString label = obj.value(QStringLiteral("label")).toString().trimmed();
    if (id.isEmpty() || label.isEmpty()) {
        if (error)
            *error = QStringLiteral("Campi 'id' e 'label' obbligatori nel profilo JSON.");
        return false;
    }
    out = LanguageProfile{};
    out.id = id;
    out.label = label;
    out.isUserDefined = true;
    out.highlight = obj.value(QStringLiteral("highlight")).toString(id).trimmed();
    out.lineComment = obj.value(QStringLiteral("lineComment")).toString();
    out.blockCommentStart = obj.value(QStringLiteral("blockCommentStart")).toString();
    out.blockCommentEnd = obj.value(QStringLiteral("blockCommentEnd")).toString();
    out.templateCode = obj.value(QStringLiteral("template")).toString();
    out.isLatex = (out.id == QLatin1String("latex") || out.highlight == QLatin1String("latex"));

    for (const QJsonValue &v : obj.value(QStringLiteral("extensions")).toArray()) {
        QString ext = v.toString().trimmed();
        if (!ext.isEmpty()) {
            if (!ext.startsWith('.'))
                ext.prepend('.');
            out.extensions << ext.toLower();
        }
    }
    if (!out.extensions.isEmpty())
        out.defaultExtension = out.extensions.first();
    for (const QJsonValue &v : obj.value(QStringLiteral("keywords")).toArray()) {
        const QString kw = v.toString().trimmed();
        if (!kw.isEmpty())
            out.keywords << kw;
    }
    for (const QJsonValue &v : obj.value(QStringLiteral("types")).toArray()) {
        const QString t = v.toString().trimmed();
        if (!t.isEmpty())
            out.types << t;
    }
    for (const QJsonValue &v : obj.value(QStringLiteral("run")).toArray()) {
        const QJsonObject step = v.toObject();
        RunStepSpec rs;
        rs.program = step.value(QStringLiteral("program")).toString();
        rs.cwd = step.value(QStringLiteral("cwd")).toString(QStringLiteral("{fileDir}"));
        for (const QJsonValue &a : step.value(QStringLiteral("args")).toArray())
            rs.args << a.toString();
        if (!rs.program.isEmpty())
            out.runSteps.push_back(rs);
    }
    if (obj.contains(QStringLiteral("languageServer")) && obj.value(QStringLiteral("languageServer")).isObject()) {
        const QJsonObject ls = obj.value(QStringLiteral("languageServer")).toObject();
        out.languageServer.program = ls.value(QStringLiteral("program")).toString();
        out.languageServer.languageId = ls.value(QStringLiteral("languageId")).toString(out.id);
        for (const QJsonValue &a : ls.value(QStringLiteral("args")).toArray())
            out.languageServer.args << a.toString();
    }
    return true;
}

void LanguageRegistry::loadJsonDir(const QString &dirPath)
{
    if (dirPath.isEmpty())
        return;
    QDir dir(dirPath);
    if (!dir.exists())
        return;
    const QFileInfoList files = dir.entryInfoList({QStringLiteral("*.json")}, QDir::Files, QDir::Name);
    for (const QFileInfo &fi : files) {
        QFile f(fi.absoluteFilePath());
        if (!f.open(QIODevice::ReadOnly))
            continue;
        QJsonParseError pe;
        const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &pe);
        if (pe.error != QJsonParseError::NoError || !doc.isObject())
            continue;
        LanguageProfile lp;
        if (!parseProfileJson(doc.object(), lp))
            continue;
        lp.sourceJsonPath = fi.absoluteFilePath();
        // Sostituisce profilo con lo stesso id o lo aggiunge.
        bool replaced = false;
        for (LanguageProfile &existing : m_profiles) {
            if (existing.id == lp.id) {
                existing = lp;
                replaced = true;
                break;
            }
        }
        if (!replaced)
            m_profiles.push_back(lp);
    }
}

void LanguageRegistry::reloadUserProfiles(const QString &extraDir)
{
    m_profiles = m_builtins;
    loadJsonDir(userProfilesDir());
    if (!extraDir.isEmpty())
        loadJsonDir(extraDir);
    emit profilesChanged();
}

const LanguageProfile *LanguageRegistry::findById(const QString &id) const
{
    for (const LanguageProfile &p : m_profiles)
        if (p.id == id)
            return &p;
    return nullptr;
}

const LanguageProfile *LanguageRegistry::detectForFile(const QString &filePath) const
{
    const QFileInfo fi(filePath);
    const QString name = fi.fileName();
    if (name == QLatin1String("CMakeLists.txt"))
        return findById(QStringLiteral("cmake"));
    if (name == QLatin1String("Makefile") || name == QLatin1String("GNUmakefile"))
        return findById(QStringLiteral("bash"));
    const QString suffix = fi.suffix().toLower();
    if (!suffix.isEmpty()) {
        const QString dotExt = '.' + suffix;
        for (const LanguageProfile &p : m_profiles) {
            if (p.extensions.contains(dotExt))
                return &p;
        }
    }
    return findById(QStringLiteral("text"));
}

QStringList LanguageRegistry::recentLanguageIds() const
{
    QStringList out;
    for (const QString &id : m_recent) {
        if (findById(id) && !out.contains(id))
            out << id;
        if (out.size() == 4)
            break;
    }
    return out;
}

void LanguageRegistry::recordUsed(const QString &id)
{
    if (!findById(id) || id == QLatin1String("text"))
        return;
    m_recent.removeAll(id);
    m_recent.prepend(id);
    while (m_recent.size() > 8)
        m_recent.removeLast();
    QSettings s;
    s.setValue(QStringLiteral("languages/recent"), m_recent);
}

QString LanguageRegistry::configuredTool(const QString &langId, const QString &role) const
{
    QSettings s;
    return s.value(QStringLiteral("tools/%1/%2").arg(langId, role)).toString().trimmed();
}

void LanguageRegistry::setConfiguredTool(const QString &langId, const QString &role, const QString &exePath)
{
    QSettings s;
    const QString key = QStringLiteral("tools/%1/%2").arg(langId, role);
    if (exePath.trimmed().isEmpty())
        s.remove(key);
    else
        s.setValue(key, exePath.trimmed());
    m_exeCache.clear();
    emit toolsChanged();
}

QString LanguageRegistry::resolveExecutable(const QString &langId, const QString &role, const QString &defaultProgram) const
{
    const QString cacheKey = langId + '|' + role + '|' + defaultProgram;
    auto it = m_exeCache.constFind(cacheKey);
    if (it != m_exeCache.constEnd())
        return *it;

    QString result;
    const QString custom = configuredTool(langId, role);
    if (!custom.isEmpty()) {
        if (QFileInfo(custom).isExecutable())
            result = custom;
        else
            result = QStandardPaths::findExecutable(custom);
    } else if (!defaultProgram.isEmpty()) {
        if (QFileInfo::exists(defaultProgram) && QFileInfo(defaultProgram).isExecutable())
            result = defaultProgram;
        else
            result = QStandardPaths::findExecutable(defaultProgram);
    }
    m_exeCache.insert(cacheKey, result);
    return result;
}

ToolStatus LanguageRegistry::checkToolStatus(const QString &langId) const
{
    ToolStatus st;
    const LanguageProfile *p = findById(langId);
    if (!p)
        return st;

    // 1. Verifica compilatore / interprete
    QString buildProg;
    QString buildLabel;
    if (p->isLatex) {
        buildProg = QStringLiteral("pdflatex");
        buildLabel = QStringLiteral("pdfLaTeX");
    } else if (!p->runSteps.isEmpty()) {
        buildProg = p->runSteps.first().program;
        buildLabel = buildProg;
        if (p->id == QLatin1String("c"))
            buildLabel = QStringLiteral("GCC / cc");
        else if (p->id == QLatin1String("cpp"))
            buildLabel = QStringLiteral("G++ / c++");
    }
    if (!buildProg.isEmpty() && !buildProg.startsWith('{')) {
        st.buildExecutable = resolveExecutable(p->id, QStringLiteral("compiler"), buildProg);
        st.buildAvailable = !st.buildExecutable.isEmpty();
    }

    // 2. Verifica LSP
    if (!p->languageServer.program.isEmpty()) {
        st.lspExecutable = resolveExecutable(p->id, QStringLiteral("lsp"), p->languageServer.program);
        // Fallback per Pyright: pyright-langserver oppure basedpyright-langserver
        if (st.lspExecutable.isEmpty() && p->id == QLatin1String("python"))
            st.lspExecutable = resolveExecutable(p->id, QStringLiteral("lsp_alt"), QStringLiteral("basedpyright-langserver"));
        st.lspAvailable = !st.lspExecutable.isEmpty();
    }

    // 3. Messaggio chiaro per l'utente (spec §3)
    if (!st.buildAvailable && !st.lspAvailable && !p->languageServer.program.isEmpty()) {
        st.summaryMessage = QStringLiteral("Mancano %1 e %2. Puoi comunque modificare il file o configurare i percorsi.")
                                .arg(buildProg, p->languageServer.program);
    } else if (!st.buildAvailable) {
        st.summaryMessage = QStringLiteral("Manca %1. Configura un eseguibile già installato per eseguire con F5.").arg(buildProg);
    } else if (!st.lspAvailable && !p->languageServer.program.isEmpty()) {
        if (p->isLatex) {
            st.summaryMessage = QStringLiteral("Manca %1. Puoi comunque compilare e usare i completamenti locali.")
                                    .arg(p->languageServer.program);
        } else {
            st.summaryMessage = QStringLiteral("Manca %1. Puoi comunque compilare/eseguire con %2.")
                                    .arg(p->languageServer.program, buildLabel);
        }
    }
    return st;
}

QString LanguageRegistry::substituteVar(const QString &tpl, const QHash<QString, QString> &vars)
{
    QString out = tpl;
    for (auto it = vars.cbegin(); it != vars.cend(); ++it)
        out.replace('{' + it.key() + '}', it.value());
    return out;
}

QStringList LanguageRegistry::substituteArgs(const QStringList &args, const QHash<QString, QString> &vars)
{
    QStringList out;
    out.reserve(args.size());
    for (const QString &a : args)
        out << substituteVar(a, vars);
    return out;
}

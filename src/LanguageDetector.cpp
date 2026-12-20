#include "LanguageDetector.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMap>
#include <QRegularExpression>

#include <algorithm>

namespace LanguageDetector {

namespace {

QString resolveAlias(const QString &rawName, const QVector<LanguageProfile> &profiles)
{
    const QString key = rawName.trimmed().toLower();
    if (key.isEmpty())
        return {};
    if (const LanguageProfile *p = LanguageRegistry::findInSnapshot(profiles, key))
        return p->id;
    for (const LanguageProfile &p : profiles) {
        if (p.aliases.contains(key))
            return p.id;
        if (p.label.toLower() == key)
            return p.id;
    }
    return {};
}

bool matchSimpleGlob(const QString &pattern, const QString &text, Qt::CaseSensitivity cs = Qt::CaseSensitive)
{
    // Converte glob semplice (*, ?, {a,b}) in regex
    QString rx = QStringLiteral("^");
    bool inBrace = false;
    for (int i = 0; i < pattern.size(); ++i) {
        const QChar c = pattern.at(i);
        if (c == '*') {
            if (i + 1 < pattern.size() && pattern.at(i + 1) == '*') {
                rx += QStringLiteral(".*");
                ++i;
            } else {
                rx += QStringLiteral("[^/]*");
            }
        } else if (c == '?') {
            rx += QStringLiteral("[^/]");
        } else if (c == '{') {
            rx += '(';
            inBrace = true;
        } else if (c == '}' && inBrace) {
            rx += ')';
            inBrace = false;
        } else if (c == ',' && inBrace) {
            rx += '|';
        } else if (QStringLiteral(".+^$()[]|\\").contains(c)) {
            rx += '\\';
            rx += c;
        } else {
            rx += c;
        }
    }
    rx += '$';
    QRegularExpression re(rx, cs == Qt::CaseInsensitive ? QRegularExpression::CaseInsensitiveOption
                                                        : QRegularExpression::NoPatternOption);
    return re.match(text).hasMatch();
}

QString matchFilenamePatterns(const QString &fileName, const QVector<LanguageProfile> &profiles)
{
    if (fileName.isEmpty())
        return {};
    // 1) Corrispondenza esatta prioritaria (es. Makefile, CMakeLists.txt, Dockerfile, .bashrc)
    for (const LanguageProfile &p : profiles) {
        for (const QString &pat : p.filenamePatterns) {
            if (!pat.contains('*') && !pat.contains('?') && pat == fileName)
                return p.id;
        }
    }
    // 2) Pattern glob (es. Dockerfile.*, *.mk)
    for (const LanguageProfile &p : profiles) {
        for (const QString &pat : p.filenamePatterns) {
            if ((pat.contains('*') || pat.contains('?')) && matchSimpleGlob(pat, fileName))
                return p.id;
        }
    }
    return {};
}

bool contentLooksLikeCpp(const QByteArray &content)
{
    if (content.isEmpty())
        return false;
    const QString s = QString::fromUtf8(content.left(32768));
    static const QRegularExpression cppRe(QStringLiteral(
        "(^|\\n)\\s*(#\\s*include\\s*<(iostream|vector|string|memory|map|unordered_map|algorithm|optional|variant|span|array|functional|thread|mutex|Q[A-Z]\\w*)>"
        "|namespace\\s+[A-Za-z_]"
        "|template\\s*<"
        "|class\\s+[A-Za-z_][A-Za-z0-9_]*\\s*([:{]|final\\b)"
        "|(public|private|protected)\\s*:"
        "|using\\s+namespace\\s+"
        "|constexpr\\b|nullptr\\b|noexcept\\b|std::|override\\b|virtual\\b|Q_OBJECT\\b)"));
    return cppRe.match(s).hasMatch();
}

bool dirHasCppFiles(const QString &dirPath)
{
    if (dirPath.isEmpty())
        return false;
    const QDir d(dirPath);
    if (!d.exists())
        return false;
    static const QStringList cppGlobs{QStringLiteral("*.cpp"), QStringLiteral("*.cc"),
                                      QStringLiteral("*.cxx"), QStringLiteral("*.hpp"),
                                      QStringLiteral("*.hh"), QStringLiteral("*.hxx")};
    if (!d.entryList(cppGlobs, QDir::Files).isEmpty())
        return true;
    // Controlla eventuale CMakeLists.txt nella cartella
    QFile cm(d.filePath(QStringLiteral("CMakeLists.txt")));
    if (cm.open(QIODevice::ReadOnly)) {
        const QByteArray txt = cm.read(16384);
        if (txt.contains("CXX") || txt.contains(".cpp") || txt.contains(".cc") || txt.contains("cxx_std"))
            return true;
    }
    return false;
}

QString detectFromShebangInSnapshot(const QByteArray &content, const QVector<LanguageProfile> &profiles)
{
    if (!content.startsWith("#!"))
        return {};
    int nl = content.indexOf('\n');
    const QString line = QString::fromUtf8(nl < 0 ? content : content.left(nl)).mid(2).trimmed();
    if (line.isEmpty())
        return {};

    static const QRegularExpression wsRe(QStringLiteral("\\s+"));
    const QStringList parts = line.split(wsRe, Qt::SkipEmptyParts);
    if (parts.isEmpty())
        return {};

    QString interp = QFileInfo(parts.first()).fileName();
    if (interp == QLatin1String("env")) {
        // Salta flag come -S, -i, VAR=val
        interp.clear();
        for (int i = 1; i < parts.size(); ++i) {
            const QString &tok = parts.at(i);
            if (tok.startsWith('-') || tok.contains('='))
                continue;
            interp = QFileInfo(tok).fileName();
            break;
        }
    }
    if (interp.isEmpty())
        return {};

    // Normalizza suffissi versione tipo python3.12, perl5.38, ruby3.2, lua5.4
    QString base = interp.toLower();
    static const QRegularExpression verRe(QStringLiteral("^([a-z][a-z0-9+_-]*?)[0-9]+(\\.[0-9]+)*$"));
    const QRegularExpressionMatch vm = verRe.match(base);
    const QString stripped = vm.hasMatch() ? vm.captured(1) : base;

    for (const LanguageProfile &p : profiles) {
        for (const QString &sb : p.shebangNames) {
            const QString sbl = sb.toLower();
            if (sbl == base || sbl == stripped)
                return p.id;
        }
    }
    return resolveAlias(stripped, profiles);
}

QString detectFromModelineInSnapshot(const QByteArray &content, const QVector<LanguageProfile> &profiles)
{
    if (content.isEmpty())
        return {};
    const QList<QByteArray> allLines = content.split('\n');
    QList<QByteArray> sample;
    const int n = allLines.size();
    for (int i = 0; i < qMin(5, n); ++i)
        sample.push_back(allLines.at(i));
    for (int i = qMax(5, n - 5); i < n; ++i)
        sample.push_back(allLines.at(i));

    // Vim modeline: vim: set ft=python:  /  vi: filetype=rust
    static const QRegularExpression vimRe(
        QStringLiteral("\\b(?:vi|vim|ex):[^\\n]*\\b(?:ft|filetype|syntax)=([A-Za-z0-9_+.-]+)"));
    // Emacs mode: -*- mode: python -*-  o  -*- python -*-
    static const QRegularExpression emacsModeRe(
        QStringLiteral("-\\*-\\s*(?:[^*]*?\\bmode\\s*:\\s*)?([A-Za-z0-9_+.-]+)(?:-mode)?\\s*(?:;[^*]*)?-\\*-"),
        QRegularExpression::CaseInsensitiveOption);

    for (const QByteArray &raw : sample) {
        const QString line = QString::fromUtf8(raw);
        auto m = vimRe.match(line);
        if (m.hasMatch()) {
            const QString resolved = resolveAlias(m.captured(1), profiles);
            if (!resolved.isEmpty())
                return resolved;
        }
        auto em = emacsModeRe.match(line);
        if (em.hasMatch()) {
            const QString resolved = resolveAlias(em.captured(1), profiles);
            if (!resolved.isEmpty())
                return resolved;
        }
    }
    return {};
}

} // namespace

QString detectFromShebang(const QByteArray &content)
{
    const auto snap = LanguageRegistry::instance().snapshotProfiles();
    return snap ? detectFromShebangInSnapshot(content, *snap) : QString();
}

QString detectFromModeline(const QByteArray &content)
{
    const auto snap = LanguageRegistry::instance().snapshotProfiles();
    return snap ? detectFromModelineInSnapshot(content, *snap) : QString();
}

bool isCppHeaderContext(const QString &filePath, const QByteArray &content, const QString &projectDir)
{
    if (contentLooksLikeCpp(content))
        return true;

    const QFileInfo fi(filePath);
    const QString base = fi.completeBaseName();
    const QDir fileDir = fi.absoluteDir();
    // Stesso nome con estensione C++ (es. Foo.h + Foo.cpp)
    for (const QString &ext : {QStringLiteral(".cpp"), QStringLiteral(".cc"), QStringLiteral(".cxx")}) {
        if (QFileInfo::exists(fileDir.filePath(base + ext)))
            return true;
    }
    if (dirHasCppFiles(fileDir.absolutePath()))
        return true;
    if (!projectDir.isEmpty() && QDir(projectDir).absolutePath() != fileDir.absolutePath()) {
        if (dirHasCppFiles(projectDir))
            return true;
        if (dirHasCppFiles(QDir(projectDir).filePath(QStringLiteral("src"))))
            return true;
    }
    return false;
}

QString detectForFile(const QString &filePath, const QByteArray &content, const QString &projectDir)
{
    const auto snap = LanguageRegistry::instance().snapshotProfiles();
    return snap ? detectForFile(filePath, content, projectDir, *snap) : QStringLiteral("text");
}

QString detectForFile(const QString &filePath,
                      const QByteArray &content,
                      const QString &projectDir,
                      const QVector<LanguageProfile> &profiles)
{
    const QFileInfo fi(filePath);
    const QString fileName = fi.fileName();

    // 1. Nome file esatto o pattern (Makefile, Dockerfile, CMakeLists.txt, .bashrc, ...)
    const QString byName = matchFilenamePatterns(fileName, profiles);
    if (!byName.isEmpty())
        return byName;

    // 2. Modeline (Vim / Emacs) ha priorità esplicita
    const QString byModeline = detectFromModelineInSnapshot(content, profiles);
    if (!byModeline.isEmpty())
        return byModeline;

    // 3. Estensione
    const QString suffix = fi.suffix();
    if (!suffix.isEmpty()) {
        const QString dotExt = '.' + suffix.toLower();
        if (dotExt == QLatin1String(".h")) {
            if (isCppHeaderContext(filePath, content, projectDir))
                return QStringLiteral("cpp");
            return QStringLiteral("c");
        }
        // Controllo case-sensitive prima (es. .R / .S) poi case-insensitive
        const QString exactExt = '.' + suffix;
        for (const LanguageProfile &p : profiles) {
            if (p.extensions.contains(exactExt))
                return p.id;
        }
        for (const LanguageProfile &p : profiles) {
            for (const QString &e : p.extensions) {
                if (e.compare(dotExt, Qt::CaseInsensitive) == 0)
                    return p.id;
            }
        }
    }

    // 4. Shebang (#!) — fondamentale per script senza estensione!
    const QString byShebang = detectFromShebangInSnapshot(content, profiles);
    if (!byShebang.isEmpty())
        return byShebang;

    return QStringLiteral("text");
}

LanguageProposal proposeFromContent(const QByteArray &content)
{
    const QByteArray trimmed = content.trimmed();
    if (trimmed.size() < 6)
        return {};

    // 1. Shebang
    const QString sb = detectFromShebang(content);
    if (!sb.isEmpty() && sb != QLatin1String("text"))
        return {sb, QStringLiteral("shebang")};

    // 2. Modeline
    const QString ml = detectFromModeline(content);
    if (!ml.isEmpty() && ml != QLatin1String("text"))
        return {ml, QStringLiteral("modeline")};

    const QString s = QString::fromUtf8(content.left(8192));

    // 3. Euristiche conservative ad alta confidenza (evitano falsi positivi su testo libero)
    if (s.contains(QLatin1String("\\documentclass")) || s.contains(QLatin1String("\\begin{document}")))
        return {QStringLiteral("latex"), QStringLiteral("contenuto")};
    if (s.startsWith(QLatin1String("<?php")))
        return {QStringLiteral("php"), QStringLiteral("contenuto")};
    if (s.startsWith(QLatin1String("<!DOCTYPE html"), Qt::CaseInsensitive) ||
        s.contains(QLatin1String("<html"), Qt::CaseInsensitive))
        return {QStringLiteral("html"), QStringLiteral("contenuto")};
    if (s.startsWith(QLatin1String("<?xml")))
        return {QStringLiteral("xml"), QStringLiteral("contenuto")};
    if (QRegularExpression(QStringLiteral("^\\s*package\\s+\\w+\\s*\\n[\\s\\S]*\\bfunc\\s+\\w+\\s*\\(")).match(s).hasMatch())
        return {QStringLiteral("go"), QStringLiteral("contenuto")};
    if (QRegularExpression(QStringLiteral("(^|\\n)\\s*(pub\\s+)?fn\\s+\\w+\\s*\\([^)]*\\)\\s*(->|\\{)")).match(s).hasMatch())
        return {QStringLiteral("rust"), QStringLiteral("contenuto")};
    if (QRegularExpression(QStringLiteral("(^|\\n)\\s*(public\\s+)?class\\s+[A-Z]\\w*\\s*\\{[\\s\\S]*\\bstatic\\s+void\\s+main\\b")).match(s).hasMatch())
        return {QStringLiteral("java"), QStringLiteral("contenuto")};
    if (QRegularExpression(QStringLiteral("(^|\\n)\\s*#\\s*include\\s*<iostream>")).match(s).hasMatch() ||
        contentLooksLikeCpp(content))
        return {QStringLiteral("cpp"), QStringLiteral("contenuto")};
    if (QRegularExpression(QStringLiteral("(^|\\n)\\s*#\\s*include\\s*<std(io|lib|int|bool)\\.h>")).match(s).hasMatch())
        return {QStringLiteral("c"), QStringLiteral("contenuto")};
    if (QRegularExpression(QStringLiteral("(^|\\n)\\s*(def\\s+\\w+\\s*\\([^)]*\\)\\s*(->\\s*[^:]+)?:|if\\s+__name__\\s*==\\s*[\"']__main__[\"']\\s*:)")).match(s).hasMatch())
        return {QStringLiteral("python"), QStringLiteral("contenuto")};
    if (QRegularExpression(QStringLiteral("^\\s*FROM\\s+[A-Za-z0-9._:/-]+\\s*\\n[\\s\\S]*^(RUN|COPY|WORKDIR|CMD|ENTRYPOINT)\\s+"),
                           QRegularExpression::MultilineOption).match(s).hasMatch())
        return {QStringLiteral("dockerfile"), QStringLiteral("contenuto")};
    if (QRegularExpression(QStringLiteral("^\\s*(SELECT|CREATE\\s+TABLE|INSERT\\s+INTO)\\b[\\s\\S]*\\b(FROM|VALUES|INTEGER|VARCHAR)\\b"),
                           QRegularExpression::CaseInsensitiveOption).match(s).hasMatch())
        return {QStringLiteral("sql"), QStringLiteral("contenuto")};
    if (trimmed.startsWith('{') && trimmed.endsWith('}') &&
        QRegularExpression(QStringLiteral("\"[^\"]+\"\\s*:")).match(s).hasMatch())
        return {QStringLiteral("json"), QStringLiteral("contenuto")};

    return {};
}

bool parseEditorConfigForFile(const QString &filePath, IndentStyle &out)
{
    if (filePath.isEmpty())
        return false;
    const QFileInfo targetFi(filePath);
    const QString targetAbs = targetFi.absoluteFilePath();
    QDir dir = targetFi.absoluteDir();

    // Raccoglie i file .editorconfig risalendo verso la radice (fino a root = true)
    QStringList configPaths;
    for (int depth = 0; depth < 32; ++depth) {
        const QString cfg = dir.filePath(QStringLiteral(".editorconfig"));
        if (QFileInfo::exists(cfg)) {
            configPaths.prepend(cfg); // ordine: da più esterno a più vicino
            QFile f(cfg);
            bool isRoot = false;
            if (f.open(QIODevice::ReadOnly)) {
                while (!f.atEnd()) {
                    const QString line = QString::fromUtf8(f.readLine()).trimmed();
                    if (line.startsWith('['))
                        break;
                    if (line.startsWith('#') || line.startsWith(';'))
                        continue;
                    const int eq = line.indexOf('=');
                    if (eq > 0 && line.left(eq).trimmed().compare(QLatin1String("root"), Qt::CaseInsensitive) == 0 &&
                        line.mid(eq + 1).trimmed().compare(QLatin1String("true"), Qt::CaseInsensitive) == 0) {
                        isRoot = true;
                        break;
                    }
                }
            }
            if (isRoot)
                break;
        }
        if (!dir.cdUp())
            break;
    }

    if (configPaths.isEmpty())
        return false;

    bool hasStyle = false;
    bool hasSize = false;
    bool indentSizeIsTab = false;
    bool useTabs = out.useTabs;
    int indentSize = out.tabWidth;
    int tabWidth = -1;

    for (const QString &cfgPath : configPaths) {
        QFile f(cfgPath);
        if (!f.open(QIODevice::ReadOnly))
            continue;
        const QDir cfgDir = QFileInfo(cfgPath).absoluteDir();
        const QString relPath = QDir::cleanPath(cfgDir.relativeFilePath(targetAbs));
        const QString baseName = targetFi.fileName();
        bool sectionMatches = false;

        while (!f.atEnd()) {
            const QString line = QString::fromUtf8(f.readLine()).trimmed();
            if (line.isEmpty() || line.startsWith('#') || line.startsWith(';'))
                continue;
            if (line.startsWith('[') && line.endsWith(']')) {
                const QString sec = line.mid(1, line.size() - 2).trimmed();
                if (sec.contains('/'))
                    sectionMatches = matchSimpleGlob(sec, relPath);
                else
                    sectionMatches = matchSimpleGlob(sec, baseName) || matchSimpleGlob(sec, relPath);
                continue;
            }
            if (!sectionMatches)
                continue;
            const int eq = line.indexOf('=');
            if (eq <= 0)
                continue;
            const QString k = line.left(eq).trimmed().toLower();
            const QString v = line.mid(eq + 1).trimmed().toLower();
            if (k == QLatin1String("indent_style")) {
                if (v == QLatin1String("tab")) {
                    useTabs = true;
                    hasStyle = true;
                } else if (v == QLatin1String("space")) {
                    useTabs = false;
                    hasStyle = true;
                }
            } else if (k == QLatin1String("indent_size")) {
                if (v == QLatin1String("tab")) {
                    // N12: mantieni 'tab' simbolico finché non sono state lette tutte le proprietà (tab_width incluso)!
                    hasSize = true;
                    indentSizeIsTab = true;
                } else {
                    bool ok = false;
                    const int n = v.toInt(&ok);
                    if (ok && n >= 1 && n <= 16) {
                        indentSize = n;
                        indentSizeIsTab = false;
                        hasSize = true;
                    }
                }
            } else if (k == QLatin1String("tab_width")) {
                bool ok = false;
                const int n = v.toInt(&ok);
                if (ok && n >= 1 && n <= 16)
                    tabWidth = n;
            }
        }
    }

    if (!hasStyle && !hasSize && tabWidth < 0)
        return false;
    out.useTabs = useTabs;
    if (indentSizeIsTab)
        out.tabWidth = (tabWidth > 0) ? tabWidth : out.tabWidth;
    else if (hasSize)
        out.tabWidth = indentSize;
    else if (tabWidth > 0)
        out.tabWidth = tabWidth;
    out.fromEditorConfig = true;
    return true;
}

bool detectIndentFromContent(const QByteArray &content, IndentStyle &out)
{
    if (content.isEmpty())
        return false;

    int tabLines = 0;
    int spaceLines = 0;
    QMap<int, int> diffHist; // differenza di spazi fra righe adiacenti (2, 4, 8)
    int prevSpaces = 0;
    int scanned = 0;

    int pos = 0;
    const int n = content.size();
    while (pos < n && scanned < 400) {
        int nl = content.indexOf('\n', pos);
        if (nl < 0)
            nl = n;
        int i = pos;
        int tabs = 0, spaces = 0;
        while (i < nl && (content.at(i) == ' ' || content.at(i) == '\t')) {
            if (content.at(i) == '\t')
                ++tabs;
            else
                ++spaces;
            ++i;
        }
        // Ignora righe vuote o commenti blocco continuati (" * ...")
        const bool isEmpty = (i == nl);
        const bool isStarCont = (!isEmpty && content.at(i) == '*');
        if (!isEmpty && !isStarCont) {
            ++scanned;
            if (tabs > 0 && spaces == 0) {
                ++tabLines;
            } else if (spaces >= 2 && tabs == 0) {
                ++spaceLines;
                const int delta = std::abs(spaces - prevSpaces);
                if (delta == 2 || delta == 3 || delta == 4 || delta == 8)
                    diffHist[delta] += 2;
                if (spaces == 2 || spaces == 4 || spaces == 8)
                    diffHist[spaces] += 1;
            }
            prevSpaces = (tabs == 0) ? spaces : 0;
        }
        pos = nl + 1;
    }

    if (tabLines == 0 && spaceLines == 0)
        return false;

    if (tabLines > spaceLines) {
        out.useTabs = true;
        out.fromFileContent = true;
        return true;
    }

    out.useTabs = false;
    int bestWidth = out.tabWidth;
    int bestScore = 0;
    for (int w : {2, 4, 8}) {
        const int score = diffHist.value(w);
        if (score > bestScore) {
            bestScore = score;
            bestWidth = w;
        }
    }
    out.tabWidth = bestWidth;
    out.fromFileContent = true;
    return true;
}

IndentStyle detectIndentStyle(const QString &filePath,
                              const QByteArray &content,
                              const LanguageProfile *profile)
{
    IndentStyle st;
    if (profile) {
        st.useTabs = profile->indent.useTabs;
        st.tabWidth = qBound(1, profile->indent.tabWidth, 16);
    }
    // 1. .editorconfig ha sempre la precedenza
    if (parseEditorConfigForFile(filePath, st))
        return st;
    // 2. Stile già presente nel file (tab o spazi 2/4/8)
    if (detectIndentFromContent(content, st))
        return st;
    // 3. Predefinito del profilo
    return st;
}

} // namespace LanguageDetector

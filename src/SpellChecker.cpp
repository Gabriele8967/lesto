#include "SpellChecker.h"

#include "LatexContext.h"
#include "LatexEditor.h"
#include "ThemeManager.h"

#include <QDir>
#include <QFile>
#include <QLibrary>
#include <QLocale>
#include <QPointer>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>

namespace {
using S = QsciScintillaBase;

struct HunspellApi {
    void *(*create)(const char *, const char *) = nullptr;
    void (*destroy)(void *) = nullptr;
    int (*spell)(void *, const char *) = nullptr;
    int (*suggest)(void *, char ***, const char *) = nullptr;
    void (*freeList)(void *, char ***, int) = nullptr;
    char *(*encoding)(void *) = nullptr;
};

const HunspellApi *hunspell()
{
    static const HunspellApi *api = []() -> const HunspellApi * {
        static HunspellApi a;
        const QList<QPair<QString, QString>> names{{"hunspell-1.7", "0"}, {"hunspell-1.7", ""}, {"hunspell", ""},
            {"/opt/homebrew/lib/libhunspell-1.7", "0"}, {"/usr/local/lib/libhunspell-1.7", "0"}};
        for (const auto &[name, version] : names) {
            QLibrary lib;
            if (version.isEmpty())
                lib.setFileName(name);
            else
                lib.setFileNameAndVersion(name, version);
            if (!lib.load())
                continue;
            a.create = reinterpret_cast<decltype(a.create)>(lib.resolve("Hunspell_create"));
            a.destroy = reinterpret_cast<decltype(a.destroy)>(lib.resolve("Hunspell_destroy"));
            a.spell = reinterpret_cast<decltype(a.spell)>(lib.resolve("Hunspell_spell"));
            a.suggest = reinterpret_cast<decltype(a.suggest)>(lib.resolve("Hunspell_suggest"));
            a.freeList = reinterpret_cast<decltype(a.freeList)>(lib.resolve("Hunspell_free_list"));
            a.encoding = reinterpret_cast<decltype(a.encoding)>(lib.resolve("Hunspell_get_dic_encoding"));
            if (a.create && a.destroy && a.spell && a.suggest && a.freeList && a.encoding)
                return &a;
        }
        return nullptr;
    }();
    return api;
}

QString userDictionaryPath()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + QStringLiteral("/dizionario.txt");
}

QString normalized(QString w) { return w.replace(QChar(0x2019), '\''); }
} // namespace

// Tutto ciò che tocca hunspell gira in un solo thread.
struct SpellService::Engine : QObject {
    struct Dictionary {
        void *handle = nullptr;
        bool utf8 = true;
    };
    QHash<QString, Dictionary> dictionaries;

    ~Engine() override
    {
        for (const Dictionary &d : dictionaries)
            if (d.handle)
                hunspell()->destroy(d.handle);
    }
    Dictionary &open(const QString &language)
    {
        auto it = dictionaries.find(language);
        if (it == dictionaries.end()) {
            Dictionary d;
            const QString base = dictionaryFor(language);
            if (!base.isEmpty() && hunspell()) {
                d.handle = hunspell()->create(QFile::encodeName(base + ".aff").constData(), QFile::encodeName(base + ".dic").constData());
                if (d.handle)
                    d.utf8 = QByteArray(hunspell()->encoding(d.handle)).toUpper().startsWith("UTF");
            }
            it = dictionaries.insert(language, d);
        }
        return *it;
    }
    bool spellOne(Dictionary &d, const QString &w)
    {
        return !d.handle || hunspell()->spell(d.handle, (d.utf8 ? w.toUtf8() : w.toLatin1()).constData()) != 0;
    }
    bool good(const QString &language, const QString &w)
    {
        Dictionary &d = open(language);
        if (!d.handle || spellOne(d, w))
            return true;
        if (w.contains('\'')) { // dell'automa: ogni parte per conto suo
            const QStringList parts = w.split('\'');
            bool all = true;
            for (int i = 0; i < parts.size() && all; ++i)
                all = parts[i].size() < 2 || spellOne(d, parts[i]) || (i + 1 < parts.size() && spellOne(d, parts[i] + '\''));
            if (all)
                return true;
        }
        // Termini tecnici inglesi in un testo in un'altra lingua: non sono errori.
        return language != QLatin1String("en") && w.size() > 3 && open(QStringLiteral("en")).handle &&
               spellOne(open(QStringLiteral("en")), w);
    }
    QStringList suggestions(const QString &language, const QString &w)
    {
        Dictionary &d = open(language);
        QStringList out;
        if (!d.handle)
            return out;
        char **list = nullptr;
        const int n = hunspell()->suggest(d.handle, &list, (d.utf8 ? w.toUtf8() : w.toLatin1()).constData());
        for (int i = 0; i < n && i < 6; ++i)
            out << (d.utf8 ? QString::fromUtf8(list[i]) : QString::fromLatin1(list[i]));
        hunspell()->freeList(d.handle, &list, n);
        return out;
    }
};

SpellService &SpellService::instance()
{
    static SpellService s;
    return s;
}

SpellService::SpellService() : m_engine(new Engine), m_library(hunspell() != nullptr)
{
    QFile f(userDictionaryPath());
    if (f.open(QIODevice::ReadOnly))
        for (const QString &w : QString::fromUtf8(f.readAll()).split('\n', Qt::SkipEmptyParts))
            m_user.insert(w.trimmed().toLower());
    m_engine->moveToThread(&m_thread);
    connect(&m_thread, &QThread::finished, m_engine, &QObject::deleteLater);
    m_thread.setObjectName(QStringLiteral("ortografia"));
    m_thread.start(QThread::LowPriority);
}

SpellService::~SpellService()
{
    m_thread.quit();
    m_thread.wait();
}

QString SpellService::dictionaryFor(const QString &language)
{
    const QHash<QString, QStringList> preferred{{"it", {"it_IT"}}, {"en", {"en_US", "en_GB"}}, {"fr", {"fr", "fr_FR"}},
        {"de", {"de_DE", "de_DE_frami"}}, {"es", {"es", "es_ES"}}, {"pt", {"pt_PT", "pt_BR"}}};
    const QStringList dirs{"/usr/share/hunspell", "/usr/share/myspell/dicts", "/opt/homebrew/share/hunspell",
                           "/usr/local/share/hunspell", QDir::homePath() + "/Library/Spelling",
                           QDir::homePath() + "/.local/share/hunspell"};
    for (const QString &dir : dirs)
        for (const QString &name : preferred.value(language))
            if (QFile::exists(dir + '/' + name + ".dic") && QFile::exists(dir + '/' + name + ".aff"))
                return dir + '/' + name;
    return {};
}

bool SpellService::available(const QString &language) const { return m_library && !dictionaryFor(language).isEmpty(); }

SpellService::Verdict SpellService::verdict(const QString &language, const QString &raw) const
{
    const QString w = normalized(raw);
    // Sigle e nomi in CamelCase non sono prosa.
    if (w.size() < 2 || w.mid(1) != w.mid(1).toLower() || m_user.contains(w.toLower()))
        return Verdict::Good;
    const auto it = m_known.constFind(language + ':' + w);
    return it == m_known.constEnd() ? Verdict::Unknown : *it ? Verdict::Good : Verdict::Bad;
}

void SpellService::request(const QString &language, const QStringList &words)
{
    QStringList ask;
    for (const QString &raw : words) {
        const QString w = normalized(raw), key = language + ':' + w;
        if (!m_pending.contains(key) && !m_known.contains(key)) {
            m_pending.insert(key);
            ask << w;
        }
    }
    if (ask.isEmpty())
        return;
    QMetaObject::invokeMethod(m_engine, [this, language, ask] {
        QVector<bool> good;
        for (const QString &w : ask)
            good << m_engine->good(language, w);
        QMetaObject::invokeMethod(this, [this, language, ask, good] {
            if (m_known.size() > 200000)
                m_known.clear();
            for (int i = 0; i < ask.size(); ++i) {
                m_known.insert(language + ':' + ask[i], good[i]);
                m_pending.remove(language + ':' + ask[i]);
            }
            emit checked(language);
        });
    });
}

void SpellService::suggest(const QString &language, const QString &word, std::function<void(const QStringList &)> done)
{
    QMetaObject::invokeMethod(m_engine, [this, language, w = normalized(word), done] {
        const QStringList s = m_engine->suggestions(language, w);
        QMetaObject::invokeMethod(this, [done, s] { done(s); });
    });
}

void SpellService::addToUserDictionary(const QString &word)
{
    m_user.insert(normalized(word).toLower());
    QDir().mkpath(QFileInfo(userDictionaryPath()).absolutePath());
    QStringList all(m_user.cbegin(), m_user.cend());
    all.sort();
    QSaveFile f(userDictionaryPath());
    if (f.open(QIODevice::WriteOnly)) {
        f.write(all.join('\n').toUtf8() + '\n');
        f.commit();
    }
    emit checked({});
}

// ------------------------------------------------------------------ sottolineature nell'editor

SpellMarker::SpellMarker(LatexEditor *editor) : QObject(editor), m_editor(editor)
{
    m_timer.setSingleShot(true);
    m_timer.setInterval(400);
    connect(&m_timer, &QTimer::timeout, this, &SpellMarker::check);
    connect(&SpellService::instance(), &SpellService::checked, this, [this] {
        if (m_enabled)
            m_timer.start(0);
    });
    connect(editor, &QsciScintillaBase::SCN_UPDATEUI, this, [this](int updated) {
        if (m_enabled && (updated & (S::SC_UPDATE_V_SCROLL | S::SC_UPDATE_CONTENT)))
            schedule();
    });
}

void SpellMarker::schedule()
{
    m_timer.start(400);
}

void SpellMarker::setEnabled(bool on)
{
    if (m_enabled == on)
        return;
    m_enabled = on;
    if (on) {
        schedule();
        return;
    }
    m_timer.stop();
    m_marked = 0;
    m_editor->SendScintilla(S::SCI_SETINDICATORCURRENT, (unsigned long)kIndicator);
    m_editor->SendScintilla(S::SCI_INDICATORCLEARRANGE, 0UL, m_editor->SendScintilla(S::SCI_GETTEXTLENGTH));
}

QString SpellMarker::languageOf(const QString &source)
{
    static const QHash<QString, QString> names{{"italian", "it"}, {"english", "en"}, {"american", "en"}, {"british", "en"},
        {"french", "fr"}, {"ngerman", "de"}, {"german", "de"}, {"spanish", "es"}, {"portuguese", "pt"}};
    static const QRegularExpression babel(
        QStringLiteral(R"re(\\(?:usepackage\s*\[([^\]]*)\]\s*\{babel\}|setdefaultlanguage(?:\[[^\]]*\])?\{([^}]*)\}))re"));
    const auto m = babel.match(LatexContext::withoutComments(source.left(20000)));
    QString main;
    for (const QString &o : (m.captured(1) + m.captured(2)).split(',')) {
        const QString name = o.trimmed();
        if (name.startsWith(QLatin1String("main=")))
            return names.value(name.mid(5));
        if (names.contains(name))
            main = names.value(name); // babel: l'ultima è la principale
    }
    return main.isEmpty() ? QLocale::system().name().left(2) : main;
}

void SpellMarker::check()
{
    if (!m_enabled || !m_editor->isLatex() || !m_editor->isVisible())
        return;
    if (m_languageRev != m_editor->revision()) {
        m_languageRev = m_editor->revision();
        m_language = languageOf(QString::fromUtf8(m_editor->utf8Text().left(20000)));
    }
    SpellService &service = SpellService::instance();
    if (!service.available(m_language))
        return;
    const QPair<int, int> visible = m_editor->visibleByteRange(5);
    const auto lineOf = [this](int pos) { return int(m_editor->SendScintilla(S::SCI_LINEFROMPOSITION, (unsigned long)pos)); };
    const int first = lineOf(visible.first), last = lineOf(visible.second), cursor = m_editor->cursorPosition();
    const int from = int(m_editor->SendScintilla(S::SCI_POSITIONFROMLINE, (unsigned long)first));
    // Il preambolo non è prosa.
    const QByteArray all = m_editor->utf8Text();
    const qsizetype body = all.indexOf("\\begin{document}");
    bool math = !LatexContext::inLiteral(QString::fromUtf8(all.left(from))) && m_editor->isMathAt(from);
    m_editor->SendScintilla(S::SCI_SETINDICATORCURRENT, (unsigned long)kIndicator);
    m_editor->SendScintilla(S::SCI_INDICATORCLEARRANGE, (unsigned long)from, long(visible.second - from));
    m_editor->SendScintilla(S::SCI_INDICSETSTYLE, (unsigned long)kIndicator, long(S::INDIC_SQUIGGLELOW));
    const QColor c = ThemeManager::instance().palette().errorFg;
    m_editor->SendScintilla(S::SCI_INDICSETFORE, (unsigned long)kIndicator, long(c.red() | (c.green() << 8) | (c.blue() << 16)));
    m_marked = 0;
    QStringList unknown;
    // Codice e listati non sono prosa; le posizioni restano le stesse.
    const QStringList clean = LatexContext::withoutLiterals(QString::fromUtf8(all)).split('\n');
    for (int line = first; line <= last && line < m_editor->lines(); ++line) {
        const int start = int(m_editor->SendScintilla(S::SCI_POSITIONFROMLINE, (unsigned long)line));
        if (start < body)
            continue;
        const QString text = clean.value(line);
        if (text.size() > 20000)
            continue;
        for (const auto &[at, len] : LatexContext::proseWords(text, math)) {
            const QString word = text.mid(at, len);
            const auto v = service.verdict(m_language, word);
            if (v == SpellService::Verdict::Good)
                continue;
            if (v == SpellService::Verdict::Unknown) {
                unknown << word;
                continue;
            }
            const int a = start + int(text.left(at).toUtf8().size()), bytes = int(word.toUtf8().size());
            if (cursor >= a && cursor <= a + bytes && m_editor->hasFocus())
                continue; // la parola che si sta scrivendo
            m_editor->SendScintilla(S::SCI_INDICATORFILLRANGE, (unsigned long)a, long(bytes));
            ++m_marked;
        }
    }
    if (!unknown.isEmpty())
        service.request(m_language, unknown);
}

QString SpellMarker::misspelledAt(int pos, int *start) const
{
    if (!m_enabled || !m_editor->SendScintilla(S::SCI_INDICATORVALUEAT, (unsigned long)kIndicator, long(pos)))
        return {};
    const int a = int(m_editor->SendScintilla(S::SCI_INDICATORSTART, (unsigned long)kIndicator, long(pos)));
    const int b = int(m_editor->SendScintilla(S::SCI_INDICATOREND, (unsigned long)kIndicator, long(pos)));
    if (start)
        *start = a;
    return QString::fromUtf8(m_editor->utf8Text().mid(a, b - a));
}

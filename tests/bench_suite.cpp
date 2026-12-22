// Suite di benchmark ripetibili e profilazione memoria PSS (spec §8, fase 5).
// Misura separatamente ogni metrica della tabella di accettazione §8 e la memoria PSS
// reale letta da /proc/<pid>/smaps_rollup, riportando piattaforma, CPU, mediana, p95 e massimo.

#include "AutoIndent.h"
#include "BottomPanel.h"
#include "Clock.h"
#include "FileExplorer.h"
#include "FindReplaceBar.h"
#include "GitClient.h"
#include "LatexEditor.h"
#include "LspClient.h"
#include "MainWindow.h"
#include "MarkdownPreviewPane.h"
#include "PdfDocumentTab.h"
#include "PdfView.h"
#include "PreviewController.h"
#include "TerminalWidget.h"

#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFont>
#include <QLineEdit>
#include <QPainter>
#include <QPageSize>
#include <QPdfWriter>
#include <QProcess>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QSysInfo>
#include <QTemporaryDir>
#include <QSettings>
#include <QTest>
#include <QThread>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <vector>

namespace {

struct Stats {
    int n = 0;
    double median = 0;
    double p95 = 0;
    double max = 0;
};

Stats computeStats(std::vector<double> v)
{
    Stats s;
    s.n = int(v.size());
    if (v.empty())
        return s;
    std::sort(v.begin(), v.end());
    s.median = (v.size() % 2) ? v[v.size() / 2] : 0.5 * (v[v.size() / 2 - 1] + v[v.size() / 2]);
    s.p95 = v[std::max<size_t>(0, size_t(std::ceil(0.95 * v.size())) - 1)];
    s.max = v.back();
    return s;
}

bool spinUntil(const std::function<bool()> &pred, int timeoutMs)
{
    if (pred())
        return true;
    QElapsedTimer t;
    t.start();
    QEventLoop loop;
    QTimer tick;
    tick.setTimerType(Qt::PreciseTimer);
    tick.setInterval(1);
    QObject::connect(&tick, &QTimer::timeout, &loop, [&] {
        if (pred() || t.elapsed() >= timeoutMs)
            loop.quit();
    });
    tick.start();
    loop.exec();
    return pred();
}

void spin(int ms)
{
    spinUntil([] { return false; }, ms);
}

QString cpuModelName()
{
    QFile f(QStringLiteral("/proc/cpuinfo"));
    if (f.open(QIODevice::ReadOnly)) {
        for (const QByteArray &line : f.readAll().split('\n')) {
            if (line.startsWith("model name")) {
                const int colon = line.indexOf(':');
                if (colon > 0)
                    return QString::fromUtf8(line.mid(colon + 1)).trimmed();
            }
        }
    }
    return QStringLiteral("Sconosciuta");
}

double readPssMiB(qint64 pid)
{
    QFile f(QStringLiteral("/proc/%1/smaps_rollup").arg(pid));
    if (!f.open(QIODevice::ReadOnly))
        return -1.0;
    for (const QByteArray &line : f.readAll().split('\n')) {
        if (line.startsWith("Pss:")) {
            const QList<QByteArray> parts = line.simplified().split(' ');
            if (parts.size() >= 2)
                return parts.at(1).toDouble() / 1024.0; // kB -> MiB
        }
    }
    return -1.0;
}

QVector<qint64> childPidsOf(qint64 parentPid)
{
    QVector<qint64> out;
    QDir proc(QStringLiteral("/proc"));
    for (const QString &entry : proc.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        bool ok = false;
        const qint64 pid = entry.toLongLong(&ok);
        if (!ok || pid == parentPid)
            continue;
        QFile sf(QStringLiteral("/proc/%1/stat").arg(pid));
        if (!sf.open(QIODevice::ReadOnly))
            continue;
        const QByteArray data = sf.readAll();
        const int rp = data.lastIndexOf(')');
        if (rp < 0)
            continue;
        const QList<QByteArray> fields = data.mid(rp + 2).split(' ');
        if (fields.size() >= 2 && fields.at(1).toLongLong() == parentPid)
            out << pid;
    }
    return out;
}

double aggregatePssMiB()
{
    const qint64 self = QCoreApplication::applicationPid();
    double sum = qMax(0.0, readPssMiB(self));
    for (qint64 cp : childPidsOf(self)) {
        const double p = readPssMiB(cp);
        if (p > 0)
            sum += p;
    }
    return sum;
}

QString fmtRow(const QString &name, const Stats &s, double targetMs, int &failedCount)
{
    const bool p95Ok = s.p95 <= targetMs;
    const bool maxOk = s.max <= targetMs;
    QString verdict;
    if (p95Ok && maxOk) {
        verdict = QStringLiteral("OK");
    } else if (!p95Ok && !maxOk) {
        verdict = QStringLiteral("MANCATA (p95+max)");
        ++failedCount;
    } else if (!p95Ok) {
        verdict = QStringLiteral("MANCATA (p95)");
        ++failedCount;
    } else {
        verdict = QStringLiteral("MANCATA (max)");
        ++failedCount;
    }
    return QStringLiteral("| %1 | %2 | %3 ms | %4 ms | %5 ms | ≤ %6 ms | %7 |")
        .arg(name)
        .arg(s.n)
        .arg(s.median, 0, 'f', 1)
        .arg(s.p95, 0, 'f', 1)
        .arg(s.max, 0, 'f', 1)
        .arg(targetMs, 0, 'f', 0)
        .arg(verdict);
}

} // namespace

int main(int argc, char **argv)
{
    static QTemporaryDir home;
    qputenv("XDG_CACHE_HOME", (home.path() + "/cache").toUtf8());
    qputenv("XDG_CONFIG_HOME", (home.path() + "/config").toUtf8());
    qputenv("XDG_DATA_HOME", (home.path() + "/data").toUtf8());
    qputenv("XDG_STATE_HOME", (home.path() + "/state").toUtf8());
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");

    QApplication app(argc, argv);
    QApplication::setOrganizationName(QStringLiteral("LestoBench"));
    QApplication::setApplicationName(QStringLiteral("LestoBench"));
    // Queste prove riguardano l'anteprima mentre si scrive (il predefinito è "solo a richiesta").
    QSettings().setValue(QStringLiteral("latex/previewMode"), QStringLiteral("live"));

    QStringList report;
    report << "# Lesto IDE · Risultati Benchmark (Fase 5, Spec §8)"
           << ""
           << QStringLiteral("- Data: %1").arg(QDateTime::currentDateTime().toString(Qt::ISODate))
           << QStringLiteral("- CPU: %1 (%2 thread logici)").arg(cpuModelName()).arg(QThread::idealThreadCount())
           << QStringLiteral("- Sistema: %1").arg(QSysInfo::prettyProductName())
           << QStringLiteral("- Qt: %1 · Piattaforma: `%2` · Build: Release")
                  .arg(qVersion(), QGuiApplication::platformName())
           << "- Nota metodologica: le misure su piattaforma `offscreen` o `xcb` (Xvfb) misurano il completamento "
              "del disegno nel backing store Qt, non la presentazione fisica del fotogramma a 60 Hz sul portatile "
              "di riferimento (Intel Core i5 + Iris Xe + monitor fisico)."
           << ""
           << "| Operazione | Prove | Mediana | p95 | Massimo | Soglia (p95 & max) | Esito |"
           << "|---|---:|---:|---:|---:|---:|---|";

    // -------------------------------------------------------- 1. Memoria base (5 sorgenti brevi, PDF chiuso)
    QTemporaryDir workProj;
    QDir wd(workProj.path());
    for (int i = 0; i < 5; ++i) {
        QFile f(wd.filePath(QStringLiteral("src_%1.c").arg(i)));
        if (f.open(QIODevice::WriteOnly))
            f.write("#include <stdio.h>\nint func(int x) { return x + 1; }\nint main(void) { return func(41); }\n");
    }
    // File da 100 KB per benchmark apertura
    const QString file100k = wd.filePath(QStringLiteral("grande_100kb.c"));
    {
        QFile f(file100k);
        if (f.open(QIODevice::WriteOnly)) {
            QByteArray line = "int calcola_valore_automa(int stato, int simbolo) { return (stato * 31 + simbolo) & 255; }\n";
            QByteArray data;
            data.reserve(105000);
            while (data.size() < 102400)
                data.append(line);
            f.write(data);
        }
    }

    // -------------------------------------------------------- 2. Avvio a caldo (20 prove)
    std::vector<double> warmStartupTimes;
    {
        // Riscaldamento
        MainWindow warm;
        warm.resize(1280, 800);
        warm.show();
        (void)QTest::qWaitForWindowExposed(&warm);
        warm.openFolder(workProj.path(), true);
        warm.openFile(wd.filePath("src_0.c"), true, false);
        spinUntil([&] { return warm.fileLoaded(); }, 3000);
        warm.persistSession();
    }
    for (int i = 0; i < 20; ++i) {
        const double t0 = Clock::nowMs();
        MainWindow w;
        w.resize(1280, 800);
        w.show();
        (void)QTest::qWaitForWindowExposed(&w);
        w.openFolder(workProj.path(), true);
        spinUntil([&] { return w.fileLoaded(); }, 3000);
        w.editor()->setFocus();
        QTest::keyClicks(w.editor(), "a");
        spin(2);
        warmStartupTimes.push_back(Clock::nowMs() - t0);
        w.editor()->setModified(false);
    }

    // Finestra principale per le misure successive
    MainWindow win;
    win.resize(1360, 860);
    win.show();
    (void)QTest::qWaitForWindowExposed(&win);
    win.openFolder(workProj.path(), true);
    for (int i = 0; i < 5; ++i) {
        win.openFile(wd.filePath(QStringLiteral("src_%1.c").arg(i)), true, false);
        spinUntil([&] { return win.fileLoaded(); }, 3000);
    }
    spin(200);
    const double pss5FilesMiB = readPssMiB(QCoreApplication::applicationPid());

    // -------------------------------------------------------- 3. Apertura file già indicizzato da 100 KB (100 prove)
    std::vector<double> open100kTimes;
    for (int i = 0; i < 100; ++i) {
        const int existing = win.activeTabIndex();
        Q_UNUSED(existing);
        // Chiudi se già aperto
        for (int k = 0; k < win.tabCount(); ++k) {
            if (win.tabAt(k)->filePath == file100k) {
                win.tabAt(k)->editor->setModified(false);
                win.closeTab(k);
                break;
            }
        }
        const double t0 = Clock::nowMs();
        win.openFile(file100k, true, false);
        spinUntil([&] { return win.fileLoaded(); }, 3000);
        open100kTimes.push_back(Clock::nowMs() - t0);
    }

    // -------------------------------------------------------- 4. Cambio linguaggio su 500 righe (100 prove)
    std::vector<double> langSwitchTimes;
    {
        QString code500;
        for (int i = 0; i < 500; ++i)
            code500 += QStringLiteral("int var_%1 = %1 * 2; // commento riga %1\n").arg(i);
        win.newUntitledTab(QStringLiteral("c"));
        win.editor()->setText(code500);
        spin(30);
        const QStringList langs = {QStringLiteral("python"), QStringLiteral("rust"), QStringLiteral("go"),
                                   QStringLiteral("latex"), QStringLiteral("c")};
        for (int i = 0; i < 100; ++i) {
            const double t0 = Clock::nowMs();
            win.setActiveTabLanguage(langs.at(i % langs.size()));
            QCoreApplication::processEvents();
            win.editor()->repaint();
            langSwitchTimes.push_back(Clock::nowMs() - t0);
        }
        win.editor()->setModified(false);
    }

    // -------------------------------------------------------- 5. Riapertura del terminale (100 prove)
    std::vector<double> termReopenTimes;
    {
        win.setBottomPanelVisible(true);
        win.bottomPanel()->showView(BottomPanel::View::Terminal);
        spin(200); // shell avviata una volta
        for (int i = 0; i < 100; ++i) {
            win.setBottomPanelVisible(false);
            QCoreApplication::processEvents();
            const double t0 = Clock::nowMs();
            win.setBottomPanelVisible(true);
            QCoreApplication::processEvents();
            termReopenTimes.push_back(Clock::nowMs() - t0);
        }
        win.setBottomPanelVisible(false);
    }

    // -------------------------------------------------------- 6. Suggerimenti locali LaTeX (100 prove, senza TexLab)
    std::vector<double> completionTimes;
    {
        LatexEditor ed;
        ed.resize(800, 500);
        ed.show();
        (void)QTest::qWaitForWindowExposed(&ed);
        ed.setFocus();
        for (int i = 0; i < 100; ++i) {
            ed.setText(QStringLiteral("$ "));
            ed.setCursorPosition(0, 2);
            QTest::keyClicks(&ed, QStringLiteral("\\fr"));
            spin(1);
            QTest::keyClicks(&ed, QStringLiteral("a"));
            spin(12);
            QTest::keyClick(&ed, Qt::Key_Escape);
        }
        completionTimes = ed.completionLatencies();
    }

    // -------------------------------------------------------- 7. Digitazione durante build + Anteprima LaTeX 2 pagine (isolate!)
    std::vector<double> keystrokeDuringBuild;
    std::vector<double> preview2PagesTimes;
    std::vector<double> previewCompileOnly;
    std::vector<double> previewDebounceOnly;
    {
        QTemporaryDir texProj;
        QString texPath = texProj.path() + "/bench.tex";
        const QString page = QStringLiteral(
            "\\section*{Automi finiti}\n"
            "Revisione X. Una parola viene letta da sinistra a destra.\n"
            "\\[\\hat{\\delta}(q,wa)=\\delta(\\hat{\\delta}(q,w),a)\\]\n").repeated(4);
        const QString doc = QStringLiteral("\\documentclass{article}\\begin{document}\n") +
                            page + QStringLiteral("\n\\newpage\n") + page + QStringLiteral("\n\\end{document}\n");
        {
            QFile f(texPath);
            f.open(QIODevice::WriteOnly);
            f.write(doc.toUtf8());
        }
        win.openFile(texPath, true, false);
        spinUntil([&] {
            return win.pdfView()->hasDocument() && win.preview()->state() == PreviewController::State::Idle &&
                   win.lastShownRevision() == win.editor()->revision();
        }, 20000);

        // Prima: 20 anteprime complete su 2 pagine con pausa base 120 ms (prima della prova lenta!)
        win.editor()->setCursorPosition(3, 0);
        for (int i = 0; i < 21; ++i) {
            QTest::keyClicks(win.editor(), QString::number(i % 10));
            spinUntil([&] {
                return win.lastShownRevision() == win.editor()->revision() &&
                       !win.pdfView()->pendingRevision() &&
                       win.preview()->state() == PreviewController::State::Idle;
            }, 15000);
            if (i > 0 && win.lastPreviewMs() >= 0) {
                preview2PagesTimes.push_back(win.lastPreviewMs());
                previewCompileOnly.push_back(win.lastResult().compileMs);
                previewDebounceOnly.push_back(win.lastResult().requestedAt - win.lastResult().editedAt);
            }
            spin(140);
        }

        // Poi: digitazione durante build lenta (100 tasti)
        win.setSimulatedDelay(1200);
        win.editor()->resetLatencies();
        for (int i = 0; i < 100; ++i) {
            QTest::keyClicks(win.editor(), QString(QChar('a' + (i % 26))));
            spin(18);
        }
        keystrokeDuringBuild = win.editor()->keyLatencies();
        win.setSimulatedDelay(0);
        spinUntil([&] {
            return win.lastShownRevision() == win.editor()->revision() &&
                   win.preview()->state() == PreviewController::State::Idle;
        }, 15000);
        win.editor()->setModified(false);
    }

    const double pssAggregateActiveMiB = aggregatePssMiB();

    // -------------------------------------------------------- 8. Stato Git locale su 5.000 file con 10 modifiche (20 prove)
    std::vector<double> gitStatus5000Times;
    {
        QString tmpBase = QDir::cleanPath(QDir::currentPath() + "/.dev/tmp");
        if (!QFileInfo::exists(QDir::currentPath() + "/CMakeLists.txt"))
            tmpBase = QDir::cleanPath(QDir::currentPath() + "/../.dev/tmp");
        QDir().mkpath(tmpBase);
        qputenv("GIT_CEILING_DIRECTORIES", tmpBase.toUtf8());
        QTemporaryDir gitDir(tmpBase + "/bench-git-XXXXXX");
        if (gitDir.isValid()) {
            QDir gd(gitDir.path());
            auto runGit = [&](const QStringList &args) {
                QProcess p;
                p.setWorkingDirectory(gitDir.path());
                p.start(QStringLiteral("git"), args);
                p.waitForFinished(30000);
            };
            runGit({"init", "-q"});
            runGit({"config", "user.email", "bench@lesto.local"});
            runGit({"config", "user.name", "Bench"});
            // Crea 50 cartelle x 100 file = 5.000 file
            for (int d = 0; d < 50; ++d) {
                const QString sub = QStringLiteral("pkg_%1").arg(d, 2, 10, QChar('0'));
                gd.mkpath(sub);
                for (int f = 0; f < 100; ++f) {
                    QFile file(gd.filePath(QStringLiteral("%1/f_%2.c").arg(sub).arg(f, 3, 10, QChar('0'))));
                    if (file.open(QIODevice::WriteOnly))
                        file.write("int x = 1;\n");
                }
            }
            runGit({"add", "."});
            runGit({"commit", "-q", "-m", "5000 file"});
            // 10 modifiche
            for (int m = 0; m < 10; ++m) {
                QFile file(gd.filePath(QStringLiteral("pkg_00/f_%1.c").arg(m, 3, 10, QChar('0'))));
                if (file.open(QIODevice::WriteOnly | QIODevice::Append))
                    file.write("// mod\n");
            }

            GitClient gc;
            gc.setRepositoryDir(gitDir.path());
            spinUntil([&] { return gc.lastStatus().isRepo; }, 10000); // warmup

            for (int i = 0; i < 20; ++i) {
                bool done = false;
                auto conn = QObject::connect(&gc, &GitClient::statusUpdated, [&](const GitStatusSnapshot &st) {
                    if (st.modifiedCount() == 10)
                        done = true;
                });
                const double t0 = Clock::nowMs();
                gc.refreshStatusNow();
                spinUntil([&] { return done; }, 5000);
                gitStatus5000Times.push_back(Clock::nowMs() - t0);
                QObject::disconnect(conn);
            }
        }
    }

    // -------------------------------------------------------- 9. Nuove funzioni: FileExplorer 2500 file (stall max GUI), AutoIndent parola completa, snapshotProfiles O(1)
    std::vector<double> explorerMaxGapTimes;
    {
        QTemporaryDir bigDir;
        for (int i = 0; i < 2500; ++i) {
            QFile f(bigDir.path() + QStringLiteral("/f_%1.c").arg(i, 4, 10, QChar('0')));
            if (f.open(QIODevice::WriteOnly))
                f.close();
        }
        FileExplorer exp;
        exp.resize(280, 600);
        exp.show();
        (void)QTest::qWaitForWindowExposed(&exp);
        for (int run = 0; run < 5; ++run) {
            bool done = false;
            auto c = QObject::connect(&exp, &FileExplorer::refreshFinished, [&] { done = true; });
            double lastTick = Clock::nowMs();
            double maxGap = 0.0;
            QTimer wd;
            wd.setInterval(4);
            QObject::connect(&wd, &QTimer::timeout, [&] {
                const double now = Clock::nowMs();
                const double gap = now - lastTick;
                lastTick = now;
                if (gap > maxGap)
                    maxGap = gap;
            });
            wd.start();
            if (run == 0)
                exp.setRootPath(bigDir.path());
            else
                exp.refresh();
            spinUntil([&] { return done && exp.tree()->topLevelItemCount() == 2500; }, 8000);
            wd.stop();
            QObject::disconnect(c);
            explorerMaxGapTimes.push_back(maxGap);
        }
    }

    std::vector<double> autoIndentNewlineTimes;
    {
        const LanguageProfile *bashProf = LanguageRegistry::instance().findById(QStringLiteral("bash"));
        IndentStyle st;
        st.useTabs = false;
        st.tabWidth = 4;
        const QStringList prev{QStringLiteral("if true; then"), QStringLiteral("    find ."), QStringLiteral("    done_x=1")};
        if (bashProf) {
            for (int i = 0; i < 100; ++i) {
                const double t0 = Clock::nowMs();
                (void)AutoIndent::computeNewlineKeywordDedent(QStringLiteral("    fi"), prev, *bashProf, st);
                (void)AutoIndent::computeNewline(QStringLiteral("fi"), 2, *bashProf, st);
                autoIndentNewlineTimes.push_back(Clock::nowMs() - t0);
            }
        }
    }

    std::vector<double> snapshotTimes;
    for (int i = 0; i < 200; ++i) {
        const double t0 = Clock::nowMs();
        auto s = LanguageRegistry::instance().snapshotProfiles();
        Q_UNUSED(s);
        snapshotTimes.push_back(Clock::nowMs() - t0);
    }

    // -----------------------------------------------------------------
    // 10. Nuove funzioni Incarico C:
    //     - Apertura barra Trova (<= 50 ms p95)
    //     - Primo risultato in un file da 10 MB (<= 100 ms p95)
    //     - Digitazione con tutte le occorrenze evidenziate (<= 16 ms p95)
    // -----------------------------------------------------------------
    std::vector<double> findBarOpenTimes;
    std::vector<double> find10MbFirstTimes;
    std::vector<double> typingWithFindHighlightsTimes;
    {
        MainWindow win;
        win.resize(1280, 800);
        win.show();
        (void)QTest::qWaitForWindowExposed(&win);
        LatexEditor *ed = win.editor();

        // 10a) Apertura barra Trova (include prima creazione lazy + 29 riaperture)
        QStringList docLines;
        for (int i = 0; i < 500; ++i)
            docLines << QStringLiteral("int tok_%1 = tok + %2; // riga di prova tok").arg(i).arg(i * 3);
        ed->setLanguage(QStringLiteral("cpp"));
        ed->setText(docLines.join('\n'));
        QCoreApplication::processEvents();

        for (int i = 0; i < 30; ++i) {
            if (FindReplaceBar *fb = win.findReplaceBar(); fb && fb->isVisible()) {
                fb->closeBar();
                QCoreApplication::processEvents();
            }
            const double t0 = Clock::nowMs();
            win.openFindBar(false);
            QCoreApplication::processEvents();
            if (FindReplaceBar *fb = win.findReplaceBar())
                fb->repaint();
            findBarOpenTimes.push_back(Clock::nowMs() - t0);
        }

        // 10b) Digitazione con tutte le occorrenze evidenziate (500+ occorrenze nel file)
        FindReplaceBar *bar = win.findReplaceBar();
        bar->findInput()->setText(QStringLiteral("tok"));
        spinUntil([&] { return !bar->isSearchRunning() && bar->totalMatchCount() >= 500; }, 3000);
        ed->setCursorPosition(0, 0);
        ed->setFocus();
        QCoreApplication::processEvents();
        ed->resetLatencies();
        for (int i = 0; i < 100; ++i) {
            QTest::keyClick(ed, Qt::Key_A);
            QCoreApplication::processEvents();
            ed->viewport()->repaint();
            QCoreApplication::processEvents();
        }
        typingWithFindHighlightsTimes = ed->keyLatencies();

        // 10c) Primo risultato in un file di 10 MB (occorrenza in fondo al file = caso peggiore)
        QByteArray chunk("linea di codice benchmark 0123456789 abcdefghijklmnopqrstuvwxyz lorem ipsum\n");
        QByteArray big10mb;
        big10mb.reserve(10 * 1024 * 1024 + 256);
        while (big10mb.size() < 10 * 1024 * 1024)
            big10mb.append(chunk);
        big10mb.append("MARCATORE_FINALE_10MB_ALFA\nMARCATORE_FINALE_10MB_BETA\n");
        bar->findInput()->clear();
        QCoreApplication::processEvents();
        ed->setLanguage(QStringLiteral("text"));
        ed->setText(QString::fromUtf8(big10mb));
        ed->setCursorPosition(0, 0);
        QCoreApplication::processEvents();

        QSignalSpy firstSpy(bar, &FindReplaceBar::firstMatchLocated);
        for (int i = 0; i < 20; ++i) {
            const QString q = (i % 2 == 0) ? QStringLiteral("MARCATORE_FINALE_10MB_ALFA")
                                           : QStringLiteral("MARCATORE_FINALE_10MB_BETA");
            ed->setCursorPosition(0, 0);
            firstSpy.clear();
            const double t0 = Clock::nowMs();
            bar->findInput()->setText(q);
            spinUntil([&] { return firstSpy.count() >= 1; }, 3000);
            find10MbFirstTimes.push_back(Clock::nowMs() - t0);
            spinUntil([&] { return !bar->isSearchRunning(); }, 3000);
        }
    }

    // -----------------------------------------------------------------
    // 11. Nuove funzioni Incarico D:
    //     - Prima pagina di un PDF di 200 pagine (<= 200 ms p95)
    //     - Cambio pagina PDF già in cache (<= 16 ms p95)
    //     - Anteprima Markdown aggiornata dopo ultimo tasto, 500 righe (<= 100 ms p95)
    //     - Digitazione in Markdown di 5.000 righe con anteprima aperta (<= 16 ms p95)
    //     - Alt+Z (A capo automatico) su 10.000 righe (<= 100 ms p95)
    // -----------------------------------------------------------------
    std::vector<double> pdf200FirstPageTimes;
    std::vector<double> pdfCachedPageSwitchTimes;
    std::vector<double> md500UpdateTimes;
    std::vector<double> md5000TypingTimes;
    std::vector<double> md5000SecVisTimes;
    std::vector<double> md5000SecFullTimes;
    std::vector<double> md5000SecGuiStallTimes;
    std::vector<double> wrap10kToggleTimes;
    {
        QTemporaryDir dDir;
        const QString pdf200Path = dDir.path() + QStringLiteral("/manuale_200.pdf");
        {
            QPdfWriter writer(pdf200Path);
            writer.setPageSize(QPageSize(QPageSize::A4));
            writer.setResolution(72);
            QPainter p(&writer);
            p.setFont(QFont(QStringLiteral("DejaVu Sans"), 11));
            for (int pg = 0; pg < 200; ++pg) {
                if (pg > 0)
                    writer.newPage();
                p.drawText(QRect(48, 48, 490, 36), QStringLiteral("Capitolo %1 — Manuale Lesto IDE").arg(pg + 1));
                p.drawText(QRect(48, 100, 490, 200),
                           Qt::TextWordWrap,
                           QStringLiteral("Contenuto della pagina %1 di 200 per la misura delle prestazioni "
                                          "del visualizzatore PDF nativo con cache e rendering asincrono.")
                               .arg(pg + 1));
            }
            p.end();
        }

        MainWindow win;
        win.resize(1280, 820);
        win.show();
        (void)QTest::qWaitForWindowExposed(&win);

        // 11a) Prima pagina PDF 200 pagine (15 aperture pulite)
        for (int i = 0; i < 15; ++i) {
            const double t0 = Clock::nowMs();
            win.openFile(pdf200Path, true, false);
            PdfDocumentTab *pt = win.activePdfTab();
            spinUntil([&] {
                return pt && pt->pdfView() && pt->pdfView()->hasDocument() && pt->pdfView()->visiblePagesReady();
            }, 5000);
            if (pt && pt->pdfView())
                pt->pdfView()->viewport()->repaint();
            pdf200FirstPageTimes.push_back(Clock::nowMs() - t0);
            if (i < 14) {
                win.closeTab(win.activeTabIndex());
                QCoreApplication::processEvents();
            }
        }

        // 11b) Cambio pagina già in cache (pagine 0, 1, 2 precaricate in cache)
        if (PdfDocumentTab *pt = win.activePdfTab()) {
            PdfView *pv = pt->pdfView();
            pv->setFitPage();
            QCoreApplication::processEvents();
            for (int p = 0; p < 3; ++p) {
                pv->scrollToPage(p, 0.0);
                spinUntil([&] { return pv->visiblePagesReady(); }, 3000);
            }
            for (int i = 0; i < 50; ++i) {
                const int target = i % 3;
                const double t0 = Clock::nowMs();
                pv->scrollToPage(target, 0.0);
                QCoreApplication::processEvents();
                pv->viewport()->repaint();
                pdfCachedPageSwitchTimes.push_back(Clock::nowMs() - t0);
            }
            win.closeTab(win.activeTabIndex());
            QCoreApplication::processEvents();
        }

        auto writeFile = [](const QString &path, const QString &text) {
            QFile f(path);
            if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
                f.write(text.toUtf8());
        };

        // 11c) Anteprima Markdown aggiornata dopo ultimo tasto (500 righe)
        const QString md500Path = dDir.path() + QStringLiteral("/doc500.md");
        {
            QStringList lines;
            lines.reserve(510);
            lines << QStringLiteral("# Documento Markdown di 500 righe")
                  << QStringLiteral("")
                  << QStringLiteral("- [x] Voce completata")
                  << QStringLiteral("- [ ] Voce da verificare")
                  << QStringLiteral("")
                  << QStringLiteral("| Chiave | Valore |")
                  << QStringLiteral("|---|---|")
                  << QStringLiteral("| Alfa | 123 |")
                  << QStringLiteral("")
                  << QStringLiteral("```python")
                  << QStringLiteral("def somma(a: int, b: int) -> int:")
                  << QStringLiteral("    return a + b")
                  << QStringLiteral("```")
                  << QStringLiteral("");
            for (int i = lines.size(); i < 500; ++i)
                lines << QStringLiteral("Paragrafo **%1** con *enfasi* e `codice_%1` per test GFM.").arg(i);
            writeFile(md500Path, lines.join('\n'));
        }
        win.openFile(md500Path, true, false);
        spinUntil([&] { return win.editor() && win.fileLoaded() && win.markdownPreview() && win.markdownPreview()->isVisible(); }, 3000);
        MarkdownPreviewPane *mdPane = win.markdownPreview();
        QSignalSpy mdSpy(mdPane, &MarkdownPreviewPane::previewUpdated);
        spinUntil([&] { return !mdPane->renderedHtml().isEmpty(); }, 3000);
        LatexEditor *mdEd = win.editor();
        mdEd->setCursorPosition(0, 10);
        mdEd->setFocus();
        QCoreApplication::processEvents();
        for (int i = 0; i < 20; ++i) {
            mdSpy.clear();
            const double t0 = Clock::nowMs();
            QTest::keyClick(mdEd, (i % 2 == 0) ? Qt::Key_A : Qt::Key_Backspace);
            spinUntil([&] { return mdSpy.count() >= 1; }, 3000);
            md500UpdateTimes.push_back(Clock::nowMs() - t0);
        }
        win.saveTab(win.activeTabIndex(), false);
        win.closeTab(win.activeTabIndex());
        QCoreApplication::processEvents();

        // 11d) Digitazione in Markdown di 5.000 righe con anteprima aperta
        const QString md5000Path = dDir.path() + QStringLiteral("/doc5000.md");
        {
            QStringList lines;
            lines.reserve(5005);
            lines << QStringLiteral("# Documento grande 5000 righe") << QStringLiteral("");
            for (int i = 0; i < 5000; ++i)
                lines << QStringLiteral("- Elemento **%1** con `tok_%1` e testo di prova.").arg(i);
            writeFile(md5000Path, lines.join('\n'));
        }
        win.openFile(md5000Path, true, false);
        spinUntil([&] { return win.editor() && win.fileLoaded() && win.markdownPreview() && win.markdownPreview()->isVisible(); }, 4000);
        QTest::qWait(250);
        LatexEditor *mdBigEd = win.editor();
        mdBigEd->setCursorPosition(0, 10);
        mdBigEd->setFocus();
        QCoreApplication::processEvents();
        mdBigEd->resetLatencies();
        for (int i = 0; i < 100; ++i) {
            QTest::keyClick(mdBigEd, Qt::Key_B);
            QCoreApplication::processEvents();
            mdBigEd->viewport()->repaint();
            QCoreApplication::processEvents();
        }
        md5000TypingTimes = mdBigEd->keyLatencies();
        win.saveTab(win.activeTabIndex(), false);
        win.closeTab(win.activeTabIndex());
        QCoreApplication::processEvents();

        // 11f) Anteprima Markdown aggiornata su 5.000 sezioni (= 10.000 righe, ~350 KB, scenario m5/m6):
        //      visibile <= 150 ms, documento completo <= 500 ms, pausa GUI max <= 16 ms (p95 & max).
        const QString md5000SecPath = dDir.path() + QStringLiteral("/doc5000sec.md");
        {
            QStringList lines;
            lines.reserve(5000);
            for (int i = 0; i < 5000; ++i)
                lines << QStringLiteral("## Sezione %1\nParagrafo con **testo** numero %1.").arg(i);
            writeFile(md5000SecPath, lines.join('\n'));
        }
        win.openFile(md5000SecPath, true, false);
        spinUntil([&] { return win.editor() && win.fileLoaded() && win.markdownPreview() && win.markdownPreview()->isVisible(); }, 5000);
        MarkdownPreviewPane *mdSecPane = win.markdownPreview();
        bool secVisDone = false;
        bool secFullDone = false;
        double secVisWall = -1.0;
        double secT0 = 0.0;
        auto cVis = QObject::connect(mdSecPane, &MarkdownPreviewPane::visiblePreviewUpdated, [&](quint64, double) {
            if (!secVisDone) {
                secVisDone = true;
                secVisWall = Clock::nowMs() - secT0;
            }
        });
        auto cFull = QObject::connect(mdSecPane, &MarkdownPreviewPane::previewUpdated, [&](quint64, double) {
            secFullDone = true;
        });
        spinUntil([&] { return secFullDone; }, 5000);

        LatexEditor *mdSecEd = win.editor();
        mdSecEd->setFocus();
        QCoreApplication::processEvents();
        for (int i = 0; i < 20; ++i) {
            if (i == 0) {
                mdSecEd->setCursorPosition(0, 0);
                mdSecEd->scrollToDocLine(0);
                QCoreApplication::processEvents();
            } else if (i == 10) {
                const int lastLine = qMax(0, mdSecEd->lines() - 1);
                mdSecEd->setCursorPosition(lastLine, mdSecEd->text(lastLine).size());
                mdSecEd->scrollToDocLine(lastLine);
                QCoreApplication::processEvents();
            }
            secVisDone = false;
            secFullDone = false;
            secVisWall = -1.0;
            double lastTick = Clock::nowMs();
            double maxGap = 0.0;
            QTimer wd;
            wd.setTimerType(Qt::PreciseTimer);
            wd.setInterval(2);
            QObject::connect(&wd, &QTimer::timeout, [&] {
                const double now = Clock::nowMs();
                const double gap = now - lastTick;
                lastTick = now;
                if (gap > maxGap)
                    maxGap = gap;
            });
            wd.start();
            secT0 = Clock::nowMs();
            QTest::keyClick(mdSecEd, (i % 2 == 0) ? Qt::Key_X : Qt::Key_Backspace);
            spinUntil([&] { return secFullDone; }, 5000);
            const double fullWall = Clock::nowMs() - secT0;
            wd.stop();
            md5000SecVisTimes.push_back(secVisWall >= 0.0 ? secVisWall : fullWall);
            md5000SecFullTimes.push_back(fullWall);
            md5000SecGuiStallTimes.push_back(maxGap);
        }
        QObject::disconnect(cVis);
        QObject::disconnect(cFull);
        win.saveTab(win.activeTabIndex(), false);
        win.closeTab(win.activeTabIndex());
        QCoreApplication::processEvents();

        // 11e) Alt+Z (A capo automatico) su 10.000 righe
        const QString wrap10kPath = dDir.path() + QStringLiteral("/r10k.py");
        {
            QStringList lines;
            lines.reserve(10000);
            for (int i = 0; i < 10000; ++i)
                lines << QStringLiteral("valore_%1 = 'testo abbastanza lungo da richiedere il calcolo del wrap automatico %1'").arg(i);
            writeFile(wrap10kPath, lines.join('\n'));
        }
        win.openFile(wrap10kPath, true, false);
        spinUntil([&] { return win.editor() && win.fileLoaded(); }, 4000);
        LatexEditor *wEd = win.editor();
        wEd->setCursorPosition(5000, 0);
        QCoreApplication::processEvents();
        QAction *wrapAct = nullptr;
        for (QAction *a : win.findChildren<QAction *>()) {
            if (a->shortcut() == QKeySequence(Qt::ALT | Qt::Key_Z)) {
                wrapAct = a;
                break;
            }
        }
        for (int i = 0; i < 20; ++i) {
            const double t0 = Clock::nowMs();
            if (wrapAct)
                wrapAct->trigger();
            else
                wEd->setWordWrapEnabled(!wEd->wordWrapEnabled());
            QCoreApplication::processEvents();
            wEd->viewport()->repaint();
            wrap10kToggleTimes.push_back(Clock::nowMs() - t0);
        }
    }

    int failedThresholds = 0;
    report << fmtRow(QStringLiteral("Digitazione durante build"), computeStats(keystrokeDuringBuild), 33, failedThresholds)
           << fmtRow(QStringLiteral("Suggerimenti locali LaTeX"), computeStats(completionTimes), 50, failedThresholds)
           << fmtRow(QStringLiteral("Cambio linguaggio (500 righe)"), computeStats(langSwitchTimes), 50, failedThresholds)
           << fmtRow(QStringLiteral("Riapertura del terminale"), computeStats(termReopenTimes), 50, failedThresholds)
           << fmtRow(QStringLiteral("Apertura file 100 KB"), computeStats(open100kTimes), 100, failedThresholds)
           << fmtRow(QStringLiteral("Stato Git locale (5.000 file, 10 mod.)"), computeStats(gitStatus5000Times), 300, failedThresholds)
           << fmtRow(QStringLiteral("Avvio a caldo (finestra + primo carattere)"), computeStats(warmStartupTimes), 500, failedThresholds)
           << fmtRow(QStringLiteral("Anteprima LaTeX breve (2 pagine)"), computeStats(preview2PagesTimes), 400, failedThresholds)
           << ""
           << "## Nuove funzioni (Incarico B, C e D)"
           << ""
           << "| Operazione | Prove | Mediana | p95 | Massimo | Soglia (p95 & max) | Esito |"
           << "|---|---:|---:|---:|---:|---:|---|"
           << fmtRow(QStringLiteral("Albero file 2.500 voci (pausa max GUI)"), computeStats(explorerMaxGapTimes), 33, failedThresholds)
           << fmtRow(QStringLiteral("AutoIndent parola completa (Invio)"), computeStats(autoIndentNewlineTimes), 5, failedThresholds)
           << fmtRow(QStringLiteral("Snapshot profili O(1) (N6)"), computeStats(snapshotTimes), 1, failedThresholds)
           << fmtRow(QStringLiteral("Apertura barra Trova"), computeStats(findBarOpenTimes), 50, failedThresholds)
           << fmtRow(QStringLiteral("Primo risultato file 10 MB"), computeStats(find10MbFirstTimes), 100, failedThresholds)
           << fmtRow(QStringLiteral("Digitazione con tutte le occorrenze evidenziate"),
                     computeStats(typingWithFindHighlightsTimes), 16, failedThresholds)
           << fmtRow(QStringLiteral("Prima pagina PDF 200 pagine"), computeStats(pdf200FirstPageTimes), 200, failedThresholds)
           << fmtRow(QStringLiteral("Cambio pagina PDF già in cache"), computeStats(pdfCachedPageSwitchTimes), 16, failedThresholds)
           << fmtRow(QStringLiteral("Anteprima Markdown aggiornata (500 righe)"), computeStats(md500UpdateTimes), 100, failedThresholds)
           << fmtRow(QStringLiteral("Digitazione Markdown 5.000 righe con anteprima"), computeStats(md5000TypingTimes), 16, failedThresholds)
           << fmtRow(QStringLiteral("Anteprima Markdown aggiornata (5.000 sezioni)"), computeStats(md5000SecVisTimes), 150, failedThresholds)
           << fmtRow(QStringLiteral("Anteprima Markdown completa (5.000 sezioni)"), computeStats(md5000SecFullTimes), 500, failedThresholds)
           << fmtRow(QStringLiteral("Anteprima Markdown 5.000 sezioni (pausa max GUI)"), computeStats(md5000SecGuiStallTimes), 16, failedThresholds)
           << fmtRow(QStringLiteral("Alt+Z a capo automatico (10.000 righe)"), computeStats(wrap10kToggleTimes), 100, failedThresholds)
           << ""
           << QStringLiteral("- Dettaglio anteprima LaTeX (mediana / p95): pausa `%1 / %2 ms`, pdfLaTeX `%3 / %4 ms`.")
                  .arg(computeStats(previewDebounceOnly).median, 0, 'f', 1)
                  .arg(computeStats(previewDebounceOnly).p95, 0, 'f', 1)
                  .arg(computeStats(previewCompileOnly).median, 0, 'f', 1)
                  .arg(computeStats(previewCompileOnly).p95, 0, 'f', 1)
           << ""
           << "## Memoria PSS (`/proc/<pid>/smaps_rollup`)"
           << ""
           << QStringLiteral("- Processo IDE con 5 sorgenti brevi aperti e PDF chiuso: **%1 MiB PSS** (obiettivo ≤ 180 MiB — %2)")
                  .arg(pss5FilesMiB, 0, 'f', 1)
                  .arg(pss5FilesMiB <= 180.0 ? QStringLiteral("OK") : QStringLiteral("SOGLIA MANCATA"))
           << QStringLiteral("- Consumo aggregato con visualizzatore PDF, terminale e server attivi: **%1 MiB PSS**")
                  .arg(pssAggregateActiveMiB, 0, 'f', 1)
           << "";

    if (pss5FilesMiB > 180.0)
        ++failedThresholds;

    const QString fullReport = report.join('\n');
    std::printf("%s\n", qPrintable(fullReport));

    const QString outPath = qEnvironmentVariable("LESTO_BENCH_REPORT");
    if (!outPath.isEmpty()) {
        QDir().mkpath(QFileInfo(outPath).absolutePath());
        QFile f(outPath);
        if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
            f.write(fullReport.toUtf8());
    }
    return failedThresholds == 0 ? 0 : 1;
}

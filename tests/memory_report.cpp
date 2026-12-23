// Memoria di Lesto in uno scenario ripetibile: un documento LaTeX ricompilato e tre PDF da 40 pagine.
// Linux: memoria privata (smaps_rollup). macOS: phys_footprint, il valore di Monitoraggio Attività.
#include "LatexEditor.h"
#include "MainWindow.h"
#include "MemoryTrim.h"
#include "PdfDocumentTab.h"
#include "PdfView.h"
#include "PreviewController.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QPainter>
#include <QPdfWriter>
#include <QScrollBar>
#include <QTemporaryDir>

#include <cstdio>
#include <functional>

#ifdef __APPLE__
#include <mach/mach.h>
#endif

namespace {

double memoryMiB()
{
#ifdef __APPLE__
    task_vm_info_data_t info;
    mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
    if (task_info(mach_task_self(), TASK_VM_INFO, reinterpret_cast<task_info_t>(&info), &count) != KERN_SUCCESS)
        return -1;
    return double(info.phys_footprint) / (1024 * 1024);
#else
    QFile f(QStringLiteral("/proc/self/smaps_rollup"));
    if (!f.open(QIODevice::ReadOnly))
        return -1;
    for (const QByteArray &line : f.readAll().split('\n'))
        if (line.startsWith("Private_Dirty:"))
            return line.simplified().split(' ').value(1).toDouble() / 1024;
    return -1;
#endif
}

bool waitFor(const std::function<bool()> &done, int ms)
{
    QElapsedTimer t;
    t.start();
    while (!done() && t.elapsed() < ms)
        QApplication::processEvents(QEventLoop::AllEvents, 10);
    return done();
}

void report(const char *step)
{
    waitFor([] { return false; }, 400);
    std::printf("%-32s %7.1f MiB\n", step, memoryMiB());
    std::fflush(stdout);
}

void scrollThrough(PdfView *view, int steps)
{
    QScrollBar *bar = view->verticalScrollBar();
    for (int i = 0; i <= steps; ++i) {
        bar->setValue(bar->maximum() * i / steps);
        waitFor([] { return false; }, 80);
    }
}

} // namespace

int main(int argc, char **argv)
{
    MemoryTrim::tuneAllocator();
    QApplication app(argc, argv);
    QApplication::setOrganizationName(QStringLiteral("LestoMemoria"));
    QApplication::setApplicationName(QStringLiteral("LestoMemoria"));

    QTemporaryDir dir;
    const QString main = dir.filePath("main.tex");
    {
        QByteArray body;
        for (int i = 0; i < 60; ++i)
            body += "\\section{Sezione " + QByteArray::number(i) + "}\n" +
                    QByteArray("Testo di prova con $x^2+y^2$ e parole. ").repeated(60) + "\n\n";
        QFile f(main);
        if (!f.open(QIODevice::WriteOnly) ||
            f.write("\\documentclass{article}\n\\begin{document}\n" + body + "\\end{document}\n") < 0)
            return 1;
    }
    for (int k = 0; k < 3; ++k) {
        QPdfWriter pdf(dir.filePath(QStringLiteral("doc%1.pdf").arg(k)));
        QPainter p(&pdf);
        for (int i = 0; i < 40; ++i) {
            if (i)
                pdf.newPage();
            p.drawText(500, 900, QStringLiteral("Pagina %1").arg(i));
        }
    }

    report("Solo Qt");
    MainWindow win;
    win.resize(1512, 920);
    win.show();
    report("Finestra vuota");
    std::printf("  schermo %s, densita %.1f\n", qPrintable(QGuiApplication::platformName()), win.devicePixelRatioF());

    win.openFolder(dir.path(), true);
    win.openFile(main, true, false);
    if (!waitFor([&] { return win.pdfView()->hasDocument() && win.pdfView()->visiblePagesReady(); }, 60000)) {
        std::printf("Anteprima LaTeX non pronta: %s\n", qPrintable(win.lastResult().failure));
        return 1;
    }
    report("LaTeX con anteprima");
    scrollThrough(win.pdfView(), 20);
    report("PDF appena sfogliato");
    for (int i = 0; i < 25; ++i) {
        const quint64 rev = win.lastResult().rev;
        win.editor()->insertAt("% modifica\n", 2, 0);
        win.preview()->requestDraftNow();
        waitFor([&] { return win.lastResult().rev != rev && !win.pdfView()->pendingRevision(); }, 5000);
    }
    report("Dopo 25 ricompilazioni");
    for (int k = 0; k < 3; ++k) {
        win.openFile(dir.filePath(QStringLiteral("doc%1.pdf").arg(k)), true, false);
        PdfView *view = nullptr;
        waitFor([&] {
            view = win.activePdfTab() ? win.activePdfTab()->findChild<PdfView *>() : nullptr;
            return view && view->visiblePagesReady();
        }, 10000);
        if (view)
            scrollThrough(view, 12);
    }
    report("Altri 3 PDF aperti e sfogliati");
    waitFor([] { return false; }, 11000);
    report("Dopo 11 secondi di riposo");
    for (int i = 0; i < win.tabCount(); ++i)
        if (EditorTab *tab = win.tabAt(i); tab && tab->editor)
            tab->editor->setModified(false);
    win.close();
    return 0;
}

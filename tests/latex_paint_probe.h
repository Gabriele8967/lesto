// Stesso percorso tasto → paintEvent nei due binari Release. Un campione per fotogramma.
#pragma once
#include "LatexEditor.h"
#include <QTest>
#include <QElapsedTimer>
#include <QHBoxLayout>
#include <algorithm>
#if __has_include("OutlinePanel.h")
#include "OutlinePanel.h"
#include "SpellChecker.h"
#endif

class PaintProbeEditor : public LatexEditor {
public:
    QElapsedTimer clock;
    std::vector<double> samples;
protected:
    void paintEvent(QPaintEvent *event) override
    {
        LatexEditor::paintEvent(event);
        if (clock.isValid()) {
            samples.push_back(clock.nsecsElapsed() / 1e6);
            clock.invalidate();
        }
    }
};

inline void measureLatexPaint()
{
    QWidget window;
    QHBoxLayout layout(&window);
    PaintProbeEditor ed;
    ed.setFixedSize(800, 600);
    layout.addWidget(&ed);
    QByteArray doc = "\\usepackage[italian]{babel}\n";
    for (int i = 1; i < 10000; ++i)
        doc += i % 100 ? "Una frase in italiano.\n" : "\\section{Titolo}\n";
    doc.chop(1);
    ed.setUtf8Text(doc);

#if __has_include("OutlinePanel.h")
    OutlinePanel outline;
    outline.setEditor(&ed);
    layout.addWidget(&outline);
    ed.spelling()->setEnabled(true);
#endif
    window.show();
    ed.setFocus();
#if __has_include("OutlinePanel.h")
    QCOMPARE(outline.tree()->topLevelItemCount(), 99);
#endif
    ed.setCursorPosition(9999, 0);
    QTest::qWait(700);
    QCOMPARE(ed.lines(), 10000);
    for (int i = 0; i < 100; ++i) {
        if (i && i % 20 == 0)
            QTest::qWait(500); // lascia aggiornare struttura e ortografia tra le raffiche
        ed.clock.start();
        QTest::keyClick(&ed, i % 2 ? Qt::Key_Backspace : Qt::Key_A);
        QTRY_COMPARE_WITH_TIMEOUT(ed.samples.size(), size_t(i + 1), 2000);
    }
    auto times = ed.samples;
    std::sort(times.begin(), times.end());
    qInfo() << "10000 righe, 100 campioni, mediana ms" << (times[49] + times[50]) / 2 << "p95 ms" << times[94];
}

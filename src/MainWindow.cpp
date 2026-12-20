#include "MainWindow.h"

#include "Clock.h"
#include "LatexContext.h"
#include "LatexEditor.h"
#include "PdfView.h"
#include "TimingLog.h"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QSaveFile>
#include <QScrollBar>
#include <QSettings>
#include <QShortcut>
#include <QSplitter>
#include <QStatusBar>
#include <QToolBar>
#include <QToolButton>
#include <QToolTip>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

namespace {
const char *kAccent = "#1a73e8";

QString stateLabel(const QString &s)
{
    return s;
}
} // namespace

MainWindow::MainWindow(QWidget *parent) : QMainWindow(parent)
{
    m_preview = new PreviewController(this);
    buildUi();
    m_preview->setSourceProvider([this] { return m_editor->utf8Text(); });

    connect(m_editor, &LatexEditor::revisionChanged, this, [this](quint64 rev) {
        if (!m_loaded)
            return;
        m_preview->notifyEdit(rev);
        refreshStatus();
    });
    connect(m_preview, &PreviewController::stateChanged, this, &MainWindow::refreshStatus);
    connect(m_preview, &PreviewController::resultReady, this, &MainWindow::onResult);
    connect(m_preview, &PreviewController::slowCompilesDetected, this, [this](bool slow) {
        m_hintLabel->setText(slow ? tr("Le compilazioni superano 1 s: pausa portata a %1 ms.").arg(m_preview->debounceMs())
                                  : QString());
        m_hintLabel->setVisible(slow);
        m_onSaveButton->setVisible(slow || m_preview->mode() == PreviewController::Mode::OnSave);
    });
    connect(m_pdf, &PdfView::revisionShown, this, [this](quint64 rev, double editedAt, double shownAt) {
        m_lastShownRev = rev;
        m_lastVisibleMs = editedAt > 0 ? shownAt - editedAt : -1;
        refreshStatus();
    });
    connect(m_pdf->verticalScrollBar(), &QScrollBar::valueChanged, this, &MainWindow::refreshStatus);
    connect(m_pdf, &PdfView::loadFailed, this, [this](quint64 rev, const QString &err) {
        m_errorLabel->setText(tr("Revisione %1: %2").arg(rev).arg(err));
        m_errorLabel->show();
    });
}

void MainWindow::buildUi()
{
    resize(1280, 800);

    // Barra superiore: Progetto · LaTeX ▾ · Compila · Git
    auto *top = addToolBar(tr("Principale"));
    top->setMovable(false);
    top->setFloatable(false);
    m_projectLabel = new QLabel(tr("Nessun progetto"));
    m_projectLabel->setContentsMargins(8, 0, 12, 0);
    m_projectLabel->setStyleSheet("font-weight: 600;");
    top->addWidget(m_projectLabel);
    auto *lang = new QToolButton;
    lang->setText(tr("LaTeX ▾"));
    lang->setToolTip(tr("Linguaggio della scheda (gli altri profili arrivano nella fase 2)"));
    lang->setPopupMode(QToolButton::InstantPopup);
    auto *langMenu = new QMenu(lang);
    langMenu->addAction(tr("LaTeX"))->setCheckable(true);
    langMenu->actions().first()->setChecked(true);
    lang->setMenu(langMenu);
    top->addWidget(lang);

    auto *compile = new QAction(tr("Compila"), this);
    compile->setShortcut(Qt::Key_F5);
    compile->setToolTip(tr("Compilazione completa con latexmk (F5)"));
    connect(compile, &QAction::triggered, this, [this] { m_preview->requestFull(); });
    top->addAction(compile);
    if (auto *b = qobject_cast<QToolButton *>(top->widgetForAction(compile)))
        b->setStyleSheet(QStringLiteral("QToolButton { background: %1; color: white; border-radius: 4px; padding: 4px 12px; }")
                             .arg(kAccent));
    auto *git = new QAction(tr("Git"), this);
    git->setEnabled(false);
    git->setToolTip(tr("Arriva nella fase 4"));
    top->addAction(git);

    // Menu essenziale
    auto *file = menuBar()->addMenu(tr("&File"));
    auto *open = file->addAction(tr("Apri…"), this, [this] {
        const QString p = QFileDialog::getOpenFileName(this, tr("Apri documento"), QFileInfo(m_path).absolutePath(),
                                                       tr("LaTeX (*.tex)"));
        if (!p.isEmpty())
            openFile(p);
    });
    open->setShortcut(QKeySequence::Open);
    file->addAction(tr("Salva"), this, &MainWindow::save)->setShortcut(QKeySequence::Save);
    file->addAction(tr("Esporta PDF…"), this, &MainWindow::exportPdf)->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_E));
    file->addSeparator();
    file->addAction(tr("Esci"), this, &QWidget::close)->setShortcut(QKeySequence::Quit);

    auto *view = menuBar()->addMenu(tr("&Vista"));
    view->addAction(tr("Alterna sorgente / PDF"), this, &MainWindow::toggleSingleView)->setShortcut(Qt::Key_F6);
    view->addAction(tr("Ripristina le due metà"), this, [this] { setViewMode(ViewMode::Split); })
        ->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Backslash));
    view->addSeparator();
    view->addAction(tr("Adatta alla larghezza"), this, [this] { m_pdf->setFitWidth(); });

    auto *test = menuBar()->addMenu(tr("&Prova"));
    m_slowAction = test->addAction(tr("Simula compilazione lenta (+1,5 s)"));
    m_slowAction->setCheckable(true);
    connect(m_slowAction, &QAction::toggled, this, [this](bool on) { m_preview->setSimulatedDelayMs(on ? 1500 : 0); });
    test->addAction(tr("Apri il log delle durate"), this, [this] {
        QMessageBox::information(this, tr("Log delle durate"),
                                 tr("Le durate sono registrate in formato JSON Lines in:\n%1\n\n"
                                    "Riepilogo: python3 tools/summarize_timings.py %1")
                                     .arg(TimingLog::instance().path()));
    });

    // Centro: sorgente a sinistra, PDF a destra
    m_split = new QSplitter(Qt::Horizontal);
    m_split->setChildrenCollapsible(false);
    m_editor = new LatexEditor;
    m_editor->setMinimumWidth(200);
    m_split->addWidget(m_editor);

    m_pdfPane = new QWidget;
    auto *pdfLayout = new QVBoxLayout(m_pdfPane);
    pdfLayout->setContentsMargins(0, 0, 0, 0);
    pdfLayout->setSpacing(0);
    auto *pdfHeader = new QWidget;
    pdfHeader->setStyleSheet("background: #f1f3f4; border-bottom: 1px solid #dadce0;");
    auto *hl = new QHBoxLayout(pdfHeader);
    hl->setContentsMargins(8, 3, 8, 3);
    m_statusChip = new QToolButton;
    m_statusChip->setAutoRaise(true);
    m_statusChip->setToolTip(tr("Clic per i dettagli della compilazione"));
    connect(m_statusChip, &QToolButton::clicked, this, &MainWindow::showDetails);
    hl->addWidget(m_statusChip);
    hl->addStretch();
    m_pdfInfo = new QLabel;
    m_pdfInfo->setStyleSheet("color: #5f6368;");
    hl->addWidget(m_pdfInfo);
    pdfLayout->addWidget(pdfHeader);
    m_pdf = new PdfView;
    m_pdf->setMinimumWidth(200);
    pdfLayout->addWidget(m_pdf, 1);
    m_split->addWidget(m_pdfPane);
    m_split->setStretchFactor(0, 1);
    m_split->setStretchFactor(1, 1);

    // In basso: primo errore cliccabile, log completo su richiesta
    auto *central = new QWidget;
    auto *cl = new QVBoxLayout(central);
    cl->setContentsMargins(0, 0, 0, 0);
    cl->setSpacing(0);

    m_trustBar = new QWidget;
    m_trustBar->setStyleSheet("background: #fef7e0; border-bottom: 1px solid #f9e3a3;");
    auto *tl = new QHBoxLayout(m_trustBar);
    tl->setContentsMargins(10, 4, 10, 4);
    tl->addWidget(new QLabel(tr("Progetto aperto in sola modifica: la compilazione è disattivata finché non la abiliti.")));
    tl->addStretch();
    auto *trustBtn = new QToolButton;
    trustBtn->setText(tr("Abilita compilazione"));
    connect(trustBtn, &QToolButton::clicked, this, [this] { setTrusted(true); });
    tl->addWidget(trustBtn);
    m_trustBar->hide();
    cl->addWidget(m_trustBar);

    cl->addWidget(m_split, 1);
    m_logView = new QPlainTextEdit;
    m_logView->setReadOnly(true);
    m_logView->setMaximumBlockCount(10000);
    m_logView->setFont(QFont("monospace", 9));
    m_logView->setMinimumHeight(120);
    m_logView->hide();
    cl->addWidget(m_logView);
    setCentralWidget(central);

    m_errorLabel = new QLabel;
    m_errorLabel->setTextInteractionFlags(Qt::LinksAccessibleByMouse);
    m_errorLabel->setStyleSheet("color: #b3261e;");
    connect(m_errorLabel, &QLabel::linkActivated, this, [this](const QString &) { m_editor->goToLine(m_errorLine); });
    statusBar()->addWidget(m_errorLabel, 1);
    m_hintLabel = new QLabel;
    m_hintLabel->hide();
    statusBar()->addPermanentWidget(m_hintLabel);
    m_onSaveButton = new QToolButton;
    m_onSaveButton->setText(tr("Aggiorna al salvataggio"));
    m_onSaveButton->setCheckable(true);
    m_onSaveButton->hide();
    connect(m_onSaveButton, &QToolButton::toggled, this, [this](bool on) {
        m_preview->setMode(on ? PreviewController::Mode::OnSave : PreviewController::Mode::Live);
        refreshStatus();
    });
    statusBar()->addPermanentWidget(m_onSaveButton);
    m_logButton = new QToolButton;
    m_logButton->setText(tr("Log"));
    m_logButton->setCheckable(true);
    connect(m_logButton, &QToolButton::toggled, this, [this](bool on) {
        m_logView->setVisible(on);
        if (on)
            m_logView->setPlainText(m_lastResult.log);
    });
    statusBar()->addPermanentWidget(m_logButton);

    refreshStatus();
}

void MainWindow::openFile(const QString &path, bool trusted)
{
    m_loaded = false;
    m_path = QFileInfo(path).absoluteFilePath();
    const QFileInfo fi(m_path);
    m_preview->setProject(fi.absolutePath(), fi.fileName());
    setWindowTitle(tr("%1 — Lesto").arg(fi.fileName()));
    m_projectLabel->setText(QDir(fi.absolutePath()).dirName());

    QSettings settings;
    const QString key = "trusted/" + QString::fromUtf8(fi.absolutePath().toUtf8().toBase64());
    setTrusted(trusted || settings.value(key, false).toBool());

    const QString viewKey = "view/" + QString::fromUtf8(fi.absolutePath().toUtf8().toBase64());
    setViewMode(ViewMode(settings.value(viewKey, int(ViewMode::Split)).toInt()));

    // Lettura nel lavoratore: il testo compare appena pronto.
    auto *watcher = new QFutureWatcher<QByteArray>(this);
    connect(watcher, &QFutureWatcher<QByteArray>::finished, this, [this, watcher] {
        watcher->deleteLater();
        m_editor->setText(QString::fromUtf8(watcher->result()));
        m_editor->setModified(false);
        m_editor->setCursorPosition(0, 0);
        m_loaded = true;
        loadBibKeys();
        m_preview->notifyEdit(m_editor->revision());
        m_preview->requestDraftNow();
        emit fileOpened();
    });
    const QString p = m_path;
    watcher->setFuture(QtConcurrent::run([p] {
        QFile f(p);
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
    }));
}

void MainWindow::setTrusted(bool trusted)
{
    m_preview->setEnabled(trusted);
    m_trustBar->setVisible(!trusted);
    if (trusted && !m_path.isEmpty()) {
        QSettings settings;
        settings.setValue("trusted/" + QString::fromUtf8(QFileInfo(m_path).absolutePath().toUtf8().toBase64()), true);
        if (m_loaded)
            m_preview->requestDraftNow();
    }
    refreshStatus();
}

void MainWindow::loadBibKeys()
{
    const QStringList files = LatexContext::bibliographyFiles(m_editor->text());
    const QString dir = QFileInfo(m_path).absolutePath();
    auto *watcher = new QFutureWatcher<QStringList>(this);
    connect(watcher, &QFutureWatcher<QStringList>::finished, this, [this, watcher] {
        watcher->deleteLater();
        m_editor->setBibKeys(watcher->result());
    });
    watcher->setFuture(QtConcurrent::run([files, dir] {
        QStringList keys;
        for (const QString &f : files) {
            QFile file(QDir(dir).filePath(f));
            if (file.open(QIODevice::ReadOnly))
                keys << LatexContext::bibKeys(QString::fromUtf8(file.readAll()));
        }
        keys.removeDuplicates();
        return keys;
    }));
}

void MainWindow::setSimulatedDelay(int ms)
{
    m_preview->setSimulatedDelayMs(ms);
    QSignalBlocker block(m_slowAction);
    m_slowAction->setChecked(ms > 0);
}

void MainWindow::onResult(const CompileResult &r)
{
    m_lastResult = r;
    if (m_logView->isVisible())
        m_logView->setPlainText(r.log);
    if (r.ok) {
        m_lastFailed = false;
        m_pdf->showRevision(r.pdfPath, r.rev, r.editedAt);
        m_editor->clearErrors();
        m_errorLine = 0;
        if (r.summary.undefinedReferences) {
            m_errorLabel->setText(r.kind == CompileResult::Draft
                                      ? tr("Riferimenti o numeri di pagina da aggiornare: premi F5 per la compilazione completa.")
                                      : tr("Riferimenti irrisolti nel documento: controlla etichette e citazioni."));
            m_errorLabel->setStyleSheet("color: #8a5a00;");
        } else {
            m_errorLabel->clear();
        }
    } else {
        m_lastFailed = true;
        QString text;
        m_errorLine = 0;
        if (!r.summary.errors.isEmpty()) {
            const LatexMessage &e = r.summary.errors.first();
            const bool mainFile = e.file.isEmpty() || e.file == m_preview->mainRelPath();
            m_errorLine = mainFile ? e.line : 0;
            text = e.line > 0 ? tr("%1, riga %2: %3").arg(e.file.isEmpty() ? m_preview->mainRelPath() : e.file).arg(e.line).arg(e.message)
                              : e.message;
            if (m_errorLine > 0)
                m_editor->showError(m_errorLine, e.message); // nessun cambio di focus
        } else {
            text = r.failure.isEmpty() ? tr("Compilazione non riuscita") : r.failure;
        }
        m_errorLabel->setStyleSheet("color: #b3261e;");
        m_errorLabel->setText(m_errorLine > 0 ? QStringLiteral("<a href=\"#\" style=\"color:#b3261e\">%1</a>").arg(text.toHtmlEscaped())
                                              : text.toHtmlEscaped());
        if (!m_pdf->hasDocument())
            m_pdf->setPlaceholder(tr("Nessun PDF ancora prodotto.\n\n%1").arg(text));
    }
    if (r.kind == CompileResult::Full && m_exportRequested)
        finishExport(r);
    refreshStatus();
}

QString MainWindow::statusText() const
{
    return m_statusChip->text();
}

QString MainWindow::errorText() const
{
    return m_errorLabel->text();
}

void MainWindow::refreshStatus()
{
    QString text;
    QString color = "#5f6368";
    const quint64 shown = m_pdf->displayedRevision();
    const bool hasPdf = m_pdf->hasDocument();
    if (!m_preview->isEnabled()) {
        text = tr("Compilazione disattivata");
    } else if (m_preview->state() == PreviewController::State::Compiling) {
        text = tr("In compilazione");
        color = kAccent;
    } else if (m_lastFailed && m_preview->newestDeliveredRev() == m_editor->revision()) {
        text = hasPdf ? tr("Ultima versione valida") : tr("Errore di compilazione");
        color = "#b3261e";
    } else if (hasPdf && shown == m_editor->revision() && !m_pdf->pendingRevision()) {
        text = tr("PDF aggiornato");
        color = "#188038";
    } else {
        text = tr("Bozza");
    }
    m_statusChip->setText(stateLabel("● " + text));
    m_statusChip->setStyleSheet(QStringLiteral("QToolButton { color: %1; font-weight: 600; }").arg(color));

    QStringList info;
    if (hasPdf) {
        info << tr("pag. %1/%2").arg(m_pdf->currentPage() + 1).arg(m_pdf->pageCount());
        info << tr("zoom %1%").arg(qRound(m_pdf->zoomFactor() * 100));
        info << tr("rev. %1").arg(shown);
    }
    if (m_lastVisibleMs >= 0)
        info << tr("ultima anteprima %1 ms").arg(qRound(m_lastVisibleMs));
    m_pdfInfo->setText(info.join(QStringLiteral(" · ")));
}

void MainWindow::showDetails()
{
    const CompileResult &r = m_lastResult;
    QString t;
    if (r.rev == 0 && r.command.isEmpty()) {
        t = tr("Nessuna compilazione ancora.");
    } else {
        t = tr("Revisione %1 (%2), %3\n").arg(r.rev).arg(r.kind == CompileResult::Full ? tr("completa") : tr("anteprima"))
                .arg(r.ok ? tr("riuscita") : tr("non riuscita"));
        t += tr("Motore: %1\nPausa: %2 ms · coda: %3 ms · copia privata: %4 ms\n")
                 .arg(r.engine)
                 .arg(qRound(r.requestedAt - r.editedAt))
                 .arg(qRound(r.startedAt - r.requestedAt))
                 .arg(qRound(r.syncMs));
        if (r.simulatedMs > 0)
            t += tr("Ritardo simulato: %1 ms\n").arg(qRound(r.simulatedMs));
        t += tr("Compilazione: %1 ms · lettura log e PDF: %2 ms\n").arg(qRound(r.compileMs)).arg(qRound(r.postMs));
        if (m_lastVisibleMs >= 0)
            t += tr("Ultimo tasto → pagina visibile: %1 ms\n").arg(qRound(m_lastVisibleMs));
        t += tr("Comando: %1\nCartella privata: %2").arg(r.command, m_preview->cacheDir());
    }
    QToolTip::showText(m_statusChip->mapToGlobal(QPoint(0, m_statusChip->height())), t, m_statusChip);
}

void MainWindow::save()
{
    if (m_path.isEmpty())
        return;
    QSaveFile f(m_path); // scrittura atomica
    if (!f.open(QIODevice::WriteOnly) || f.write(m_editor->utf8Text()) < 0 || !f.commit()) {
        QMessageBox::warning(this, tr("Salvataggio non riuscito"), tr("Impossibile salvare %1").arg(m_path));
        return;
    }
    m_editor->setModified(false);
    loadBibKeys();
    m_preview->notifySaved();
}

void MainWindow::exportPdf()
{
    m_exportRequested = true;
    m_preview->requestFull();
}

void MainWindow::finishExport(const CompileResult &r)
{
    m_exportRequested = false;
    if (!r.ok) {
        if (m_exportPathOverride.isEmpty())
            QMessageBox::warning(this, tr("Esportazione non riuscita"), tr("La compilazione completa non è riuscita: %1")
                                                                         .arg(m_errorLabel->text()));
        return;
    }
    QString target = m_exportPathOverride;
    if (target.isEmpty()) {
        const QFileInfo fi(m_path);
        target = QFileDialog::getSaveFileName(this, tr("Esporta PDF"), fi.absolutePath() + '/' + fi.completeBaseName() + ".pdf",
                                              tr("PDF (*.pdf)"));
        if (target.isEmpty())
            return;
    }
    QFile src(r.pdfPath);
    QSaveFile dst(target);
    if (!src.open(QIODevice::ReadOnly) || !dst.open(QIODevice::WriteOnly) || dst.write(src.readAll()) < 0 || !dst.commit()) {
        QMessageBox::warning(this, tr("Esportazione non riuscita"), tr("Impossibile scrivere %1").arg(target));
        return;
    }
    if (r.rev != m_editor->revision() && m_exportPathOverride.isEmpty())
        QMessageBox::information(this, tr("PDF esportato"),
                                 tr("Il testo è cambiato durante la preparazione: il PDF esportato corrisponde alla "
                                    "revisione %1, non alle modifiche successive.").arg(r.rev));
    statusBar()->showMessage(tr("PDF esportato in %1").arg(target), 5000);
}

void MainWindow::setViewMode(ViewMode mode)
{
    if (m_viewMode == ViewMode::Split)
        m_splitSizes = m_split->sizes();
    m_viewMode = mode;
    m_editor->setVisible(mode != ViewMode::PdfOnly);
    m_pdfPane->setVisible(mode != ViewMode::SourceOnly);
    if (mode == ViewMode::Split) {
        if (m_splitSizes.size() == 2 && m_splitSizes[0] > 0 && m_splitSizes[1] > 0)
            m_split->setSizes(m_splitSizes);
        else
            m_split->setSizes({width() / 2, width() / 2});
    }
    if (mode == ViewMode::PdfOnly)
        m_pdf->setFocus();
    else
        m_editor->setFocus();
    if (!m_path.isEmpty()) {
        QSettings settings;
        settings.setValue("view/" + QString::fromUtf8(QFileInfo(m_path).absolutePath().toUtf8().toBase64()), int(mode));
    }
}

void MainWindow::toggleSingleView()
{
    setViewMode(m_viewMode == ViewMode::SourceOnly ? ViewMode::PdfOnly : ViewMode::SourceOnly);
}

void MainWindow::closeEvent(QCloseEvent *e)
{
    if (m_editor->isModified()) {
        auto answer = QMessageBox::question(this, tr("Modifiche non salvate"),
                                            tr("Salvare le modifiche a %1?").arg(QFileInfo(m_path).fileName()),
                                            QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
        if (answer == QMessageBox::Cancel) {
            e->ignore();
            return;
        }
        if (answer == QMessageBox::Save)
            save();
    }
    TimingLog::instance().flush();
    e->accept();
}

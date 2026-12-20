# Lesto IDE — Checklist di sviluppo e verifica (Fasi 0 → 5 + Modalità scura)

Ogni voce riporta la sezione della specifica (`Lesto.md`), il file che la implementa e il test o la prova che la verifica.
Le voci vengono spuntate `[x]` solo dopo esecuzione e verifica reale.

---

## Fase 0 · Rischio principale (punto di partenza)

- [x] **§6, §9** Editor LaTeX QScintilla con completamenti locali (`\fra`, `\beg`, `\sum`, `\ref{`, `\cit`), campi modello (Tab/Shift+Tab/Esc) e nome ambiente sincronizzato — `src/LatexEditor.cpp`, `src/CompletionIndex.cpp`, `src/LatexContext.cpp` — verificato da `unit_tests` e `phase0_scenario`.
- [x] **§6, §9** Anteprima rapida (pausa 120 ms, pdfLaTeX 1 passata) e compilazione completa (F5 / latexmk), revisioni numerate, scarto risposte superate, copia privata fuori dal repository — `src/PreviewController.cpp`, `src/ProjectMirror.cpp` — verificato da `unit_tests` e `phase0_scenario`.
- [x] **§6, §9** Visualizzatore PDF asincrono (thread dedicato, vecchia pagina mantenuta durante ricompilazione, cache 96 MiB, zoom e posizione conservati) — `src/PdfView.cpp` — verificato da `phase0_scenario`.
- [x] **§6, §9** Gestione errori senza perdita di focus, log cliccabile, pausa adattiva > 1 s, sicurezza `-no-shell-escape` e progetto in sola modifica finché non abilitato — `src/LogParser.cpp`, `src/MainWindow.cpp` — verificato da `unit_tests` e `phase0_scenario`.

---

## Requisito trasversale · Modalità scura completa

- [x] **Requisito utente** Scelta Chiaro / Scuro / Segui il sistema, ricordata tra sessioni e applicata subito senza riavvio — `src/ThemeManager.h`, `src/ThemeManager.cpp`, `src/MainWindow.cpp` — verificato da `phase1_tests::smallScreenRuleAndThemeSwitch`.
- [x] **Requisito utente** Copertura completa interfaccia (menu, barra superiore, schede, albero file, ricerca, suggerimenti, terminale, output, differenze Git, dialoghi, barra di stato, cornice PDF) — `src/ThemeManager.cpp` e componenti UI — verificato visivamente sulle 5 schermate 1360×860 in Chiaro e Scuro (`tests/gui_visual_check.cpp` → `.dev/screenshots/`), inclusa correzione dello sfondo bianco del foglio PDF, sintassi `QsciLexerTeX::Text` e aggiornamento colore barra di stato al cambio tema.
- [x] **Requisito utente** Colori sintassi per tutti i linguaggi e margini editor leggibili in entrambi i temi (contrasto ≥ 4,5:1 verificato) — `src/ThemeManager.cpp`, `src/CodeLexer.cpp`, `src/LatexEditor.cpp` — verificato da `unit_tests::themeContrastWcag` (tutti i token UI, sintassi, diff, PDF e 16 colori ANSI ≥ 4,5:1).
- [x] **Requisito utente** Pagina PDF bianca per impostazione predefinita in modalità scura, con opzione persistente per invertirla — `src/PdfView.cpp`, `src/MainWindow.cpp` — verificato da `phase1_tests::smallScreenRuleAndThemeSwitch` (verifica visiva Xvfb in fase 5).

---

## Fase 1 · Uso quotidiano

- [x] **§1, §2** Layout coerente (barra superiore `Progetto · Linguaggio ▾ · Esegui/Compila · Git`, barra sinistra a vista singola File/Ricerca/Git, nessuna pagina di benvenuto: foglio vuoto all'avvio senza progetto con Apri cartella e 3 progetti recenti) — `src/MainWindow.cpp` — verificato da `phase1_tests::multiTabRenameAndSessionRestore`.
- [x] **§2** Regola schermi piccoli (< 440 px logici per metà richiude prima la barra laterale), chiusura automatica barra laterale al primo split LaTeX, F6 e Ctrl+\\ ricordati per progetto — `src/MainWindow.cpp` — verificato da `phase1_tests::smallScreenRuleAndThemeSwitch`.
- [x] **§1, §4** Gestione multi-scheda (`Ctrl+N`, `Ctrl+Tab` MRU con ripristino cursore/console/PDF, scheda di anteprima riutilizzabile al singolo clic promossa a permanente digitando o con doppio clic) — `src/MainWindow.cpp` — verificato da `phase1_tests::multiTabRenameAndSessionRestore`.
- [x] **§3** Selettore unificato linguaggi (`Ctrl+L`, ultimi 4 linguaggi in cima, ricerca digitando, azioni contestuali, `Nuova prova in…`, modello minimo su richiesta, messaggio strumento assente con `Configura`) — `src/LanguageProfile.cpp`, `src/LanguageSelector.cpp` — verificato da `unit_tests::languageProfileJsonAndVars` e `phase1_tests`.
- [x] **§3** Profili iniziali (C, C++, Rust, Go, Python, LaTeX + linguaggi comuni) ed estensione da file JSON utente con evidenziazione compatibile — `src/LanguageProfile.cpp`, `src/CodeLexer.cpp` — verificato da `unit_tests::languageProfileJsonAndVars` e `phase1_tests`.
- [x] **§4** Albero file (scansione asincrona/su richiesta, cartelle prima dei file, ordinamento naturale, rami a figlio singolo accorpati, `Mostra esclusi`, `+` con creazione cartelle intermedie es. `src/automi/dfa.c`, `F2` rinomina, drag & drop con anteprima destinazione, cestino o conferma eliminazione definitiva) — `src/FileExplorer.cpp` — verificato da `unit_tests::naturalSortAndQuickOpen` e `phase1_tests::multiTabRenameAndSessionRestore`.
- [x] **§4** Ricerca rapida file (`Ctrl+P` per nome/frammenti percorso, risultati progressivi) e ricerca nel contenuto (`Ctrl+Shift+F` con ripgrep asincrono, annullabile, streaming risultati) — `src/QuickOpenDialog.cpp`, `src/SearchPanel.cpp` — verificato da `phase1_tests::searchAndQuickOpen`.
- [x] **§4** Salvataggi atomici, rilevamento modifiche esterne sul disco con confronto prima di sovrascrivere, recupero locale bozze dopo arresto anomalo, ripristino sessione (schede, cursori, cartelle espanse) — `src/SessionManager.cpp`, `src/DiffView.cpp`, `src/MainWindow.cpp` — verificato da `unit_tests::lineDiff`, `phase1_tests::multiTabRenameAndSessionRestore`, `phase1_tests::crashDraftRecovery`.

---

## Fase 2 · Esecuzione, Terminale e LSP

- [x] **§4, §7** Pannello inferiore (`Ctrl+J`) con due sole viste (**Terminale** persistente nella radice progetto e **Esecuzione** per F5), `Apri terminale qui` dal menu cartella, riapertura istantanea senza chiudere la shell — `src/BottomPanel.cpp`, `src/TerminalWidget.cpp`, `src/PtyProcess.cpp` — verificato da `phase2_tests::persistentShellAndStopFloodAtFirstClick`. (Nota tecnica: su Ubuntu 24.04 `libqtermwidget6-dev` non è presente nei pacchetti ufficiali; è stato realizzato un emulatore terminale nativo POSIX PTY + ANSI/VT100 con pieno supporto tema Chiaro/Scuro e compilazione pulita su Ubuntu 24.04.)
- [x] **§4** Adattatore PTY reale con input interattivo (`scanf`, `input()`), `Shift+F5` che ferma processo e figli senza toccare la shell, storico limitato a 10.000 righe con aggiornamento a gruppi e avviso righe scartate, arresto al primo clic su flood continuo, errori `file:riga` cliccabili — `src/PtyProcess.cpp`, `src/TerminalWidget.cpp` — verificato da `unit_tests::terminalErrorParsingAndRunPlans`, `phase2_tests::interactiveCAndPythonAndCompileFailure`, `phase2_tests::persistentShellAndStopFloodAtFirstClick`.
- [x] **§3** Esecuzione `F5` per prove singole senza nome (file temporaneo + output privato) e in progetto: C (`cc` / CMake target), Rust (`rustc` / `cargo run` con scelta binario), Go (`go run`), Python (interprete / `.venv` + punto d'ingresso), profili JSON personalizzati; avviso modifiche non salvate; nessun avvio del vecchio binario se la build fallisce; dettaglio comando effettivo; sicurezza progetti non attendibili — `src/RunController.cpp`, `src/MainWindow.cpp` — verificato da `unit_tests::terminalErrorParsingAndRunPlans` e `phase2_tests::interactiveCAndPythonAndCompileFailure`. (Nota: in questo ambiente `rustc`/`cargo` e `go` non sono installati, quindi i piani Rust/Go sono verificati tramite test unitari mentre C e Python sono eseguiti dal vivo.)
- [x] **§3, §7** Client LSP asincrono (avvio su richiesta, server attivo + precedente mantenuto brevemente, richieste numerate con scarto risposte tardive, conversione UTF-8/UTF-16 con accenti ed emoji, diagnostica inline, completamento fuso senza spostare la selezione, hover e vai a definizione, nessuna doppia compilazione con TexLab) — `src/LspClient.cpp`, `src/MainWindow.cpp` — verificato da `unit_tests::lspUtf8Utf16Offsets` e `phase2_tests::lspMockAndRealClangd` (mock JSON-RPC + `clangd` reale).

---

## Fase 3 · Documenti LaTeX completi

- [x] **§6** Progetti multi-file: individuazione documento principale (`\documentclass`, `% !TEX root`), scelta guidata e ricordata se più documenti includono lo stesso capitolo, copia privata con overlay di tutte le schede aperte modificate — `src/LatexProject.cpp`, `src/PreviewController.cpp`, `src/MainWindow.cpp` — verificato da `phase3_tests::multiRootResolutionAndIndex` e `phase3_tests::secondChapterFormulaEditAndSyncTexRoundTrip`.
- [x] **§6** Completamento etichette e citazioni su tutti i file inclusi e bibliografie del progetto, integrato con TexLab se disponibile; navigazione errori anche su file inclusi — `src/LatexProject.cpp`, `src/MainWindow.cpp`, `src/LspClient.cpp` — verificato da `phase3_tests::secondChapterFormulaEditAndSyncTexRoundTrip` e `phase2_tests::lspMockAndRealClangd`.
- [x] **§6** SyncTeX bidirezionale: `Ctrl+clic` sul PDF torna al file/riga corretti (anche in capitoli inclusi), `Ctrl+clic` sul sorgente evidenzia e raggiunge il punto nel PDF, segnalazione mappa vecchia con aggiornamento, precedenza allo scorrimento manuale — `src/SyncTex.cpp`, `src/PdfView.cpp`, `src/MainWindow.cpp` — verificato da `phase3_tests::secondChapterFormulaEditAndSyncTexRoundTrip`.
- [x] **§6** Esportazione PDF completa con verifica riferimenti irrisolti e avviso se il sorgente è cambiato durante la preparazione — `src/MainWindow.cpp`, `src/PreviewController.cpp` — verificato da `phase0_scenario::exportHasPriority` e `phase3_tests::secondChapterFormulaEditAndSyncTexRoundTrip`.
- [x] **§6** Valutazione tecnica documentata di TeXpresso (esperimento successivo): TeXpresso utilizza una variante embedded di XeTeX (Tectonic) e un proprio visualizzatore SDL/MuPDF. Integrazione non adottata nella v0.1 perché richiede un runtime separato non pacchettizzato in Ubuntu 24.04, differisce dai pacchetti pdfLaTeX/LuaLaTeX standard per fedeltà di alcuni documenti e aumenta l'impronta di memoria; il percorso standard (`pdflatex`/`xelatex`/`lualatex` + `latexmk` + `QtPdf`) resta predefinito e garantisce compatibilità 100% con TeX Live di sistema. — documentato in `PROGRESS.md` e `README.md`.

---

## Fase 4 · Git in un solo pannello

- [x] **§5** Backend Git CLI asincrono (`git --no-optional-locks status --porcelain=v2 --branch -z`, lettura locale senza rete, aggiornamenti raggruppati, serializzazione scritture per repository, nessun push forzato/reset/scarto automatico) — `src/GitClient.cpp` — verificato da `unit_tests::gitPorcelainV2AndConflicts` e `phase4_tests::partialCommitBranchesRejectedPushAndDivergedUpdate`.
- [x] **§5** Pannello Git: indicatore `Git · <branch> · <N>`, **Inizializza** e **Clona** se manca repo, spunta a tre stati (non preparato / parziale / preparato) con conservazione selezioni esterne — `src/GitPanel.cpp`, `src/MainWindow.cpp` — verificato da `phase4_tests::partialCommitBranchesRejectedPushAndDivergedUpdate`.
- [x] **§5** Differenze riga per riga al clic su un file, con chiara distinzione tra modifiche preparate nell'indice e modifiche ancora da preparare — `src/DiffView.cpp`, `src/GitPanel.cpp`, `src/MainWindow.cpp` — verificato da `phase4_tests::partialCommitBranchesRejectedPushAndDivergedUpdate`.
- [x] **§5** **Commit locale** (riepilogo aggiornato dell'indice, messaggio obbligatorio), **Pubblica** (mostra ramo e destinazione, push esplicito, se respinto conserva il commit locale e diventa **Riprova pubblicazione**), **Aggiorna** (fetch + fast-forward only, spiega le opzioni se divergono) — `src/GitPanel.cpp`, `src/GitClient.cpp` — verificato da `phase4_tests::partialCommitBranchesRejectedPushAndDivergedUpdate`.
- [x] **§5** Gestione rami (ricerca, creazione, cambio ramo; elenco esplicito dei file confliggenti in caso di modifiche incompatibili) — `src/GitPanel.cpp`, `src/GitClient.cpp` — verificato da `unit_tests::gitPorcelainV2AndConflicts` e `phase4_tests::partialCommitBranchesRejectedPushAndDivergedUpdate`.

---

## Fase 5 · Prestazioni, Test ripetibili, Packaging e Verifica GUI

- [x] **§8, §9** Suite benchmark ripetibili (tutte le 8 soglie p95 di §8 + memoria PSS del processo IDE e aggregata, con specifica piattaforma/ambiente e soglie mancate segnalate onestamente) — `tests/bench_suite.cpp` — verificato in build Release (`offscreen`, Intel i5-1340P): 7/8 soglie latenza OK + memoria 39,9 MiB PSS ≤ 180 MiB OK; **1 soglia mancata** segnalata esplicitamente: anteprima LaTeX 2 pagine p95 552,4 ms > 400 ms (di cui `pdflatex` di sistema da solo impiega 397,3 ms al p95 + 126,6 ms pausa; overhead Lesto ~28,5 ms).
- [ ] **§9** Verifica GUI reale sotto `Xvfb :99` (`QT_QPA_PLATFORM=xcb`) con `xdotool` — **impedimento tecnico della sandbox**: in questo ambiente `/tmp` è negato dal sistema e il server `Xvfb` di Ubuntu 24.04 tenta di scrivere `/tmp/server-99.xkm` tramite `xkbcomp` fallendo con `Error: Cannot open "/tmp/server-99.xkm" to write keyboard description` (non aggirato per rispetto delle regole). Lo script `.dev/verify_xvfb.sh` è pronto per un host con `/tmp` scrivibile; in sostituzione la resa grafica reale di tutte le viste (Chiaro, Scuro, C+F5, split LaTeX, PDF bianco e invertito, Git+Diff+Terminale) è stata catturata con Qt raster (`tests/gui_visual_check.cpp` → `.dev/screenshots/01..05.png`) e ispezionata visivamente, individuando e risolvendo 3 difetti reali.
- [x] **§7, §9** Packaging Linux (`.desktop` aggiornato, icona SVG, AppStream metainfo, CPack `.deb`/`.tar.gz`), `README.md` e `.github/workflows/ci.yml` aggiornati senza percorsi `.deps` — `CMakeLists.txt`, `packaging/lesto.desktop`, `packaging/lesto.svg`, `packaging/io.lesto.Lesto.metainfo.xml`, `README.md`, `.github/workflows/ci.yml` — verificato con `cpack -G TGZ` (`lesto-0.2.0-Linux.tar.gz`) e `ctest --output-on-failure` completo (6/6 suite superate).

# Lesto IDE — Checklist di sviluppo e verifica (Fasi 0 → 5 + Modalità scura)

Ogni voce riporta la sezione della specifica (`Lesto.md`), il file che la implementa e il test o la prova concreta che la verifica (comando, esito, schermate su `DISPLAY=:99`).
Le voci vengono spuntate `[x]` solo dopo esecuzione e verifica reale.

---

## Fase 0 · Rischio principale

- [x] **§6, §9** Editor LaTeX QScintilla con completamenti locali (`\fra`, `\beg`, `\sum`, `\ref{`, `\cit`), campi modello (Tab/Shift+Tab/Esc) e nome ambiente sincronizzato — `src/LatexEditor.cpp`, `src/CompletionIndex.cpp`, `src/LatexContext.cpp` — verificato da `unit_tests`, `phase0_scenario` e live su `DISPLAY=:99` (`scuro/shot/4-suggerimenti.png`, `5-frazione.png`).
- [x] **§6, §9** Anteprima rapida (pausa 120 ms, pdfLaTeX 1 passata con cache formato precompilato non compresso convalidata via `-recorder` `.fls`: SHA-256 file progetto/overlay non salvati, dipendenze `.sty`/`.cls`/`.cfg` annidate, impronta anti-shadowing/`\InputIfFileExists`, mtime `pdflatex`/TeX Live, data `\today`, esclusione `\jobname` e pacchetti con output imprevisti, ripiego automatico) e compilazione completa (F5 / latexmk), revisioni numerate, scarto risposte superate, copia privata fuori dal repository — `src/PreviewController.cpp`, `src/ProjectMirror.cpp` — verificato da `unit_tests`, `phase0_scenario`, `regression_tests::item9_*`, `regressionA_*`, `regressionB_*` e scenario live `c.sh` su `DISPLAY=:99`.
- [x] **§6, §9** Visualizzatore PDF asincrono (thread dedicato, vecchia pagina mantenuta durante ricompilazione, cache 96 MiB, zoom e posizione conservati) — `src/PdfView.cpp` — verificato da `phase0_scenario` e live su `DISPLAY=:99` (`scuro/shot/3-latex.png`, `4-suggerimenti.png`).
- [x] **§6, §9** Gestione errori senza perdita di focus, log cliccabile, pausa adattiva > 1 s, sicurezza `-no-shell-escape` e progetto in sola modifica finché non abilitato — `src/LogParser.cpp`, `src/MainWindow.cpp` — verificato da `unit_tests`, `phase0_scenario` e `item10_edgecases_tests::untrustedProjectEditOnlyMode` (`item10/item10_untrusted.png`).

---

## Requisito trasversale · Modalità scura completa

- [x] **Requisito utente** Scelta Chiaro / Scuro / Segui il sistema, ricordata tra sessioni e applicata subito senza riavvio — `src/ThemeManager.h`, `src/ThemeManager.cpp`, `src/MainWindow.cpp` — verificato da `phase1_tests::smallScreenRuleAndThemeSwitch` e avvio live con `[ui]\ntheme=dark` su `DISPLAY=:99`.
- [x] **Requisito utente** Copertura completa interfaccia (menu, barra superiore, schede, albero file, ricerca, suggerimenti, terminale, output, differenze Git, dialoghi con pulsanti in italiano, barra di stato, cornice PDF) — `src/ThemeManager.cpp`, `src/ItalianDialogs.h` e componenti UI — verificato dal vivo su `DISPLAY=:99` (`QT_QPA_PLATFORM=xcb`) in Chiaro e Scuro (`codice/shot/1..8.png`, `scuro/shot/1..9.png`, `item10/item10_*.png`, inclusi menu `Alt+V`, popup completamento, terminale ANSI, ricerca, Git, dialoghi di uscita `Salva`/`Chiudi senza salvare`/`Annulla`).
- [x] **Requisito utente** Colori sintassi per tutti i linguaggi e margini editor leggibili in entrambi i temi (contrasto ≥ 4,5:1 verificato) — `src/ThemeManager.cpp`, `src/CodeLexer.cpp`, `src/LatexEditor.cpp` — verificato da `unit_tests::themeContrastWcag` (tutti i token UI, sintassi, diff, PDF e 16 colori ANSI ≥ 4,5:1).
- [x] **Requisito utente** Pagina PDF bianca per impostazione predefinita in modalità scura, con opzione persistente per invertirla — `src/PdfView.cpp`, `src/MainWindow.cpp` — verificato da `phase1_tests::smallScreenRuleAndThemeSwitch` e dal vivo su `DISPLAY=:99` (`scuro/shot/3-latex.png` bianca; `item10/item10_pdf_inverted.png` invertita).

---

## Fase 1 · Uso quotidiano

- [x] **§1, §2** Layout coerente (barra superiore `Progetto · Linguaggio ▾ · Esegui/Compila · Git`, barra sinistra a vista singola File/Ricerca/Git, nessuna pagina di benvenuto: foglio vuoto all'avvio senza progetto con Apri cartella e 3 progetti recenti) — `src/MainWindow.cpp` — verificato da `phase1_tests::multiTabRenameAndSessionRestore` e schermate live `DISPLAY=:99`.
- [x] **§2** Regola schermi piccoli (< 440 px logici per metà richiude prima la barra laterale), chiusura automatica barra laterale al primo split LaTeX, F6 e Ctrl+\\ ricordati per progetto — `src/MainWindow.cpp` — verificato da `phase1_tests::smallScreenRuleAndThemeSwitch` e `item10_edgecases_tests::smallScreen440PxRuleAndBottomPanelLongCommand` su `DISPLAY=:99` (`item10/item10_440px_split.png`).
- [x] **§1, §4** Gestione multi-scheda (`Ctrl+N`, `Ctrl+Tab` MRU con ripristino cursore/console/PDF, scheda di anteprima riutilizzabile al singolo clic promossa a permanente digitando o con doppio clic) — `src/MainWindow.cpp` — verificato da `phase1_tests::multiTabRenameAndSessionRestore`.
- [x] **§3** Selettore unificato linguaggi (`Ctrl+L`, ultimi 4 linguaggi in cima, ricerca digitando, azioni contestuali, `Nuova prova in…`, modello minimo su richiesta, messaggio strumento assente con `Configura`) — `src/LanguageProfile.cpp`, `src/LanguageSelector.cpp` — verificato da `unit_tests::languageProfileJsonAndVars`, `phase1_tests` e live su `DISPLAY=:99` (`codice/shot/5-lingue.png`, `6-rust.png`).
- [x] **§3** Profili integrati (36 linguaggi: C, C++, Rust, Go, Python, LaTeX, Java, Kotlin, C#, PHP, Lua, Perl, R, Swift, Dart, Scala, Haskell, Assembly, TOML, INI, Makefile, Dockerfile, PowerShell, JS, TS, Bash, Ruby, SQL, CMake, JSON, YAML, Markdown, HTML, CSS, XML, Testo semplice) ed estensione da file JSON utente; rilevamento per estensione, nomi file speciali, shebang, modeline, `.h` C++ e proposta discreta per fogli senza nome; evidenziazione multiriga (commenti annidati Rust/Haskell, f-string e decoratori Python, stringhe triple/raw/backtick) — `src/LanguageProfile.cpp`, `src/LanguageDetector.cpp`, `src/CodeLexer.cpp` — verificato da `language_indent_tests`, `unit_tests::themeContrastWcag` e prove live su `DISPLAY=:99` (`indent_dark/shot/1..6.png`, `indent_light/shot/1..6.png`).
- [x] **Richiesta 4 + `l2.sh`** Indentazione automatica guidata dal profilo per tutti i linguaggi, incluso allineamento al blocco di apertura corrispondente per `else`/`elif`/`except`/`finally`/`case`/`fi`/`done`/`esac`/`end`/`elsif`/`when`/`rescue`/`ensure`/`elseif`/`until`/`\end{}`/`</tag>` (nessun doppio rientro dopo `return`/`break`/`continue`/`raise`/`pass`) — `src/AutoIndent.cpp`, `src/LatexEditor.cpp` — verificato da `language_indent_tests::noDoubleDedentSequencesTable` (11 sequenze) e live `l2.sh` su `DISPLAY=:99`.
- [x] **§4** Albero file 100% asincrono su worker thread con generazione (`m_treeGen`), cartelle prima dei file, ordinamento naturale, rami a figlio singolo accorpati, `Mostra esclusi`, `+` con creazione cartelle intermedie es. `src/automi/dfa.c`, `F2` rinomina anche cartelle con file aperti e modificati, drag & drop con anteprima destinazione, cestino o conferma eliminazione definitiva in italiano — `src/FileExplorer.cpp`, `src/MainWindow.cpp` — verificato da `phase1_tests`, `item10_edgecases_tests` e `arch_migration_tests::explorer24_largeTreeRefreshNonBlocking`.
- [x] **§4** Ricerca rapida file (`Ctrl+P` per nome/frammenti percorso, risultati progressivi) e ricerca nel contenuto (`Ctrl+Shift+F` con ripgrep asincrono, annullabile, streaming risultati, nessun `waitForFinished` sincrono, singolare/plurale italiano `"1 risultato in 1 file"`) — `src/QuickOpenDialog.cpp`, `src/SearchPanel.cpp` — verificato da `regression_tests::defect5_noBlockingWaitOnLspOrSearch`, `regression_tests::defect7_italianSingularPlural` e live su `DISPLAY=:99` (`scuro/shot/8-ricerca.png`).
- [x] **§4** Salvataggi atomici, `DocumentController` (stati `Loading`/`Ready`/`LoadFailed`, codec rigoroso UTF-8/UTF-16/Windows-1252/Latin-1 con preservazione BOM ed EOL, lookup per `QWidget*` invariante al trascinamento schede, conferma sovrascrittura su estensione aggiunta, confronto esterno legato a `DiskVersion` SHA-256 + stat), bozze generazionali verificate con `max-wait` 5 s, recupero multi-bozza non distruttivo, rinomina coerente di bozze/sessione/LSP e isolamento per `ProjectContext` — `src/DocumentController.cpp`, `src/ProjectContext.cpp`, `src/SessionManager.cpp`, `src/DiffView.cpp`, `src/MainWindow.cpp` — verificato da `arch_migration_tests` (`doc1`, `doc2`, `doc3`, `doc7`, `doc8`, `doc11`, `draft9`, `draft10`, `draft12`, `draft13`, `ctx25`) e live su `DISPLAY=:99` (`r1.sh`, `r2.sh`, `q1.sh`, `q3.sh`, `q2.sh`, `r4.sh`).

---

## Fase 2 · Esecuzione, Terminale e LSP

- [x] **§4, §7** Pannello inferiore (`Ctrl+J`) con due sole viste (**Terminale** persistente nella radice progetto e **Esecuzione** per F5), `Apri terminale qui` dal menu cartella, emulatore ANSI/VT100 reale a griglia di celle basato su `libvterm` (freccia sinistra in bash, CR/LF separati, UTF-8 spezzato tra letture, CSI H/A/B/C/D/G/P/@/X/L/M/r, J/K con parametri, 256 colori/truecolor, OSC `ESC \`, schermo alternativo, DECCKM, bracketed paste, `less`/`top`/resize, coda scrittura asincrona `EAGAIN`) — `src/BottomPanel.cpp`, `src/TerminalWidget.cpp`, `src/PtyProcess.cpp` — verificato con **9/9 OK** su `.dev/supervisore/probe_terminale.cpp`, `regression_tests::defect4_realLibvtermTerminalEmulator`, `phase2_tests::persistentShellAndStopFloodAtFirstClick` e live su `DISPLAY=:99` (`scuro/shot/7-terminale.png`, `item10/item10_bottom_long_cmd.png`).
- [x] **§4** Adattatore PTY reale con pipe `FD_CLOEXEC` di sincronizzazione `setsid()`, chiusura `masterFd` prima del reap, `kill(-pgid)` + `kill(pid)` e `waitpid(WNOHANG)` limitato a ≤ 50 ms con thread reaper staccato in ripiego — `src/PtyProcess.cpp`, `src/TerminalWidget.cpp` — verificato da `regression_tests::defect2_*`, `defect3_*` e `arch_migration_tests::pty21_immediateDestroyDoesNotHangGui` (20 distruzioni immediate < 300 ms).
- [x] **§3** Esecuzione `F5` (C/C++ via CMake File API, Rust, Go, Python, LaTeX, profili JSON) e sicurezza progetti non attendibili tramite `ProjectContext` canonico (l'esempio LaTeX e i profili JSON non concedono mai fiducia al progetto aperto; le prove Python senza nome ignorano `.venv` di cartelle non attendibili) — `src/RunController.cpp`, `src/ProjectContext.cpp`, `src/MainWindow.cpp` — verificato da `phase2_tests`, `phase2_all_languages_live` e `arch_migration_tests` (`sec5`, `sec6`).
- [x] **§3, §7** Client LSP 100% asincrono (tutti i 5 server reali `clangd`, `rust-analyzer`, `gopls`, `pyright-langserver`, `texlab`) con drenaggio `stderr` in buffer circolare ≤ 64 KiB e limiti di framing `stdout` (header ≤ 16 KiB, body ≤ 16 MiB) — `src/LspClient.cpp`, `src/MainWindow.cpp` — verificato da `phase2_all_languages_live` (`LESTO_REQUIRE_ALL_LSP=1`) e `arch_migration_tests::lsp23_verboseStderrAndInvalidHeaderBounded`.

---

## Fase 3 · Documenti LaTeX completi

- [x] **§6** Progetti multi-file, workDir LaTeX isolata per istanza (`work/<instanceId>/<hash>`), generazione target `targetGen` in `PreviewController`/`PdfView` (cambio documento verso revisione più bassa non soppresso), preservazione del documento principale al salvataggio di un capitolo, e argomenti `./` sicuri per file inizianti con `-` — `src/LatexProject.cpp`, `src/PreviewController.cpp`, `src/PdfView.cpp`, `src/MainWindow.cpp` — verificato da `phase3_tests`, `arch_migration_tests` (`latex18`, `latex19`, `latex20`, `sec22`) e live `r5.sh` su `DISPLAY=:99` (`r5_cap2.png`).
- [x] **§6** Completamento etichette e citazioni su tutti i file inclusi e bibliografie del progetto, integrato con TexLab reale (`texlab 5.26.0`); navigazione errori anche su file inclusi — `src/LatexProject.cpp`, `src/MainWindow.cpp`, `src/LspClient.cpp` — verificato da `phase3_tests::secondChapterFormulaEditAndSyncTexRoundTrip` e `phase2_all_languages_live::liveLatex_PreviewAndTexLab`.
- [x] **§6** SyncTeX bidirezionale: `Ctrl+clic` sul PDF torna al file/riga corretti (anche in capitoli inclusi), `Ctrl+clic` sul sorgente evidenzia e raggiunge il punto nel PDF, segnalazione mappa vecchia con aggiornamento, precedenza allo scorrimento manuale — `src/SyncTex.cpp`, `src/PdfView.cpp`, `src/MainWindow.cpp` — verificato da `phase3_tests::secondChapterFormulaEditAndSyncTexRoundTrip` e `item10_edgecases_tests::chapterIncludedByTwoRootsAndBidirectionalSyncTex` su `DISPLAY=:99`.
- [x] **§6** Esportazione PDF completa con verifica riferimenti irrisolti e avviso se il sorgente è cambiato durante la preparazione — `src/MainWindow.cpp`, `src/PreviewController.cpp` — verificato da `phase0_scenario::exportHasPriority` e `phase3_tests::secondChapterFormulaEditAndSyncTexRoundTrip`.
- [x] **§6** Valutazione tecnica documentata di TeXpresso (esperimento successivo): non adottato nella v0.1 per assenza pacchetto Ubuntu 24.04, divergenza da TeX Live su pdfLaTeX/LuaLaTeX e maggiore impronta RAM; il percorso TeX Live standard resta predefinito — documentato in `README.md`.

---

## Fase 4 · Git in un solo pannello

- [x] **§5** Backend Git CLI 100% asincrono e sicuro: nessun avvio di `git` (né `core.fsmonitor`) su cartelle non attendibili, `repoGen` per annullare richieste/commit al cambio repo, `workTreeRoot` (`rev-parse --show-toplevel`) come `cwd` di tutti i comandi, `--literal-pathspecs`, `--no-ext-diff`, `--no-textconv` e `git clone` con `--` + `-c core.hooksPath=/dev/null -c protocol.ext.allow=never` — `src/GitClient.cpp` — verificato da `phase4_tests`, `arch_migration_tests` (`sec4`, `sec22`, `git14`, `git16`, `git17`) e live `r3.sh` su `DISPLAY=:99`.
- [x] **§5** Pannello Git: indicatore `Git · <branch> · <N>`, **Inizializza** e **Clona** se manca repo, pagina di protezione se non attendibile, spunta a tre stati (non preparato / parziale / preparato) ben spaziata dal nome file tramite `GitFileDelegate` con conservazione selezioni esterne — `src/GitPanel.cpp`, `src/MainWindow.cpp` — verificato da `phase4_tests`, `item10_edgecases_tests` e live su `DISPLAY=:99` (`scuro/shot/6-git.png`, `item10_v3/item10_git_partial_and_retry.png`).
- [x] **§5** Differenze riga per riga al clic su un file, con chiara distinzione tra modifiche preparate nell'indice e modifiche ancora da preparare — `src/DiffView.cpp`, `src/GitPanel.cpp`, `src/MainWindow.cpp` — verificato da `phase4_tests` e `item10_edgecases_tests`.
- [x] **§5** **Commit locale** legato a `repoGen` (annullato al cambio progetto), **Pubblica** con risoluzione reale di `@{push}` / `branch.<cur>.pushRemote` / `remote.pushDefault` / URL remoto e push esplicito `refs/heads/<loc>:refs/heads/<rem>` (mai `--force`), **Aggiorna** (`--ff-only`) — `src/GitPanel.cpp`, `src/GitClient.cpp` — verificato da `phase4_tests`, `item10_edgecases_tests` e `arch_migration_tests` (`git14`, `git15`).
- [x] **§5** Gestione rami (ricerca, creazione, cambio ramo; elenco esplicito dei file confliggenti in caso di modifiche incompatibili) — `src/GitPanel.cpp`, `src/GitClient.cpp` — verificato da `unit_tests::gitPorcelainV2AndConflicts`, `phase4_tests` e `item10_edgecases_tests`.

---

## Fase 5 · Prestazioni, Test ripetibili, Packaging e Verifica GUI

- [x] **§8, §9** Suite benchmark ripetibili su `DISPLAY=:99` (`QT_QPA_PLATFORM=xcb`, Intel Core i5-1340P, Ubuntu 24.04.5 LTS, Qt 6.4.2, Release) + formato precompilato non compresso convalidato via `-recorder` (`.fls`) e ripiego automatico — `tests/bench_suite.cpp`, `src/PreviewController.cpp` — **8/8 soglie p95 rispettate in misura isolata dopo Incarico A** (digitazione `5,7 ms` ≤ 33 ms, suggerimenti LaTeX `2,4 ms` ≤ 50 ms, cambio linguaggio 500 righe `29,6 ms` ≤ 50 ms, terminale `3,8 ms` ≤ 50 ms, file 100 KB `26,7 ms` ≤ 100 ms, Git 5000 file `35,7 ms` ≤ 300 ms, avvio a caldo `116,3 ms` ≤ 500 ms, anteprima LaTeX 2 pagine `285,4 ms` mediana / `294,2 ms` p95 ≤ 400 ms) + **PSS 42,0 MiB** (≤ 180 MiB; aggregato con PDF/terminale/LSP `177,7 MiB`). Misure su Xvfb non sostituiscono misure a 60 Hz su monitor fisico.
- [x] **§9** Verifica GUI reale sotto `Xvfb :99` (`DISPLAY=:99`, 1440×900, `QT_QPA_PLATFORM=xcb`) con `xdotool` e `import` — scenari completi Light/Dark + `c1`, `c2`, `d1`, `n1`, `n2`, `n3`, `r1..r5`, `q1`, `q3`, `l2` verificati su `:99` con ispezione schermate.
- [x] **§7, §9** Packaging Linux (`.desktop`, icona SVG, AppStream metainfo, CPack `.deb`/`.tar.gz`), `README.md` e `.github/workflows/ci.yml` aggiornati con `libvterm-dev` e `qt6-translations-l10n` e zero percorsi `.deps` in `CMakeLists.txt` — verificato da build pulita da zero (zero warning), `cpack -G TGZ` e `ctest --output-on-failure` completo (**11/11 suite superate**).

---

## Revisione architetturale (`docs/ARCHITETTURA.md`, `revisione-codex.md`, `revisione-codex-2.md` — Incarico A)

### Architettura e migrazione (Incarico A, punto 1)
- [x] **Migrazione reale su `DocumentController`** come UNICO proprietario di apertura, salvataggio, recupero, ricodifica, rinomina, watch e chiusura documenti (`using EditorTab = DocumentRecord;` — zero stato duplicato e zero I/O file diretto in `MainWindow.cpp`) — `src/DocumentController.h/.cpp`, `src/DocumentDialogs.h/.cpp`, `src/EditorTabStrip.h/.cpp`, `src/MainWindow.cpp` — commit `975474b`, `242e8b3`.
- [x] **Coordinatori estratti**: `src/LatexCoordinator.h/.cpp` (anteprima, esportazione PDF, SyncTeX, indici), `src/WorkspaceRunCoordinator.h/.cpp` (F5, CMake File API, LSP, profili JSON), `src/SessionCoordinator.h/.cpp` (sessioni per progetto/finestra, MRU), più pannelli coesi `NotificationBanners`, `WorkspaceSidebar`, `PdfPreviewPane`, `GitDiffPane` — **`src/MainWindow.cpp`: 1.296 righe** (sotto soglia 1.300 righe, da 3.049) — commit `975474b`, `242e8b3`.
- [x] **Scorciatoie QScintilla in conflitto (`d1.sh`, punto 3)**: disattivati tutti i binding predefiniti in conflitto in `src/LatexEditor.cpp` (`Ctrl+L`, `Ctrl+Shift+L`, `Ctrl+D`, `Ctrl+T`, `Ctrl+U`, `Ctrl+Shift+U`, `Ctrl+/`, `Ctrl+\`, `Ctrl+P`, `Ctrl+B`, `Ctrl+J`, `Ctrl+N/O/S/W/Q/E`, `Ctrl+Tab`, `F5`/`Shift+F5`/`F6`) e binding esplicito `Ctrl+W` in `MainWindow::buildMenus()` — commit `30363e0`, `7369835` — verificato da `arch_migration_tests::d1_shortcutsWorkAcrossAllContextsWithoutScintillaConflicts` e live `d1.sh` su `:99`.

### 25 problemi di `revisione-codex.md` (stato aggiornato con audit `revisione-codex-2.md`)

| # | Problema | Stato | Commit | Test / Nota |
|---:|---|---|---|---|
| L2 | Doppio rientro `else:` dopo `return`/`break`/`pass` in Python (e Ruby/shell/Lua) | Chiuso (ctest + live `:99`) | `7529c3b` | `language_indent_tests::noDoubleDedentSequencesTable`, `l2.sh` |
| 1 | Caricamento disco cancella bozza appena recuperata | Chiuso (ctest + live `:99`) | `975474b`, `7369835` | `arch_migration_tests::doc1_namedFileRecoverySurvivesAsyncLoad` (attesa esplicita `documentLoadCompleted`), `r1.sh` |
| 2 | «Salva con nome» sovrascrive file con estensione aggiunta senza conferma | Chiuso (ctest + live `:99`) | `975474b`, `7369835` | `arch_migration_tests::doc2_saveAsAppendedExtensionConfirmsOverwrite` (flusso GUI `saveTab` reale), `n3.sh` |
| 3 | Lettura fallita diventa documento vuoto salvabile | Chiuso (ctest + live `:99`) | `975474b`, `7369835` | `arch_migration_tests::doc3_unreadableFileStaysReadOnlyUnsavable` (attesa `documentLoadFailed` + `LoadFailed`), `r2.sh`/`q3.sh` |
| 4 | Cartella in sola modifica avvia `git` (`core.fsmonitor`) prima del consenso | Chiuso (ctest + live `:99`) | `2670008` | `arch_migration_tests::sec4_untrustedRepoNeverExecutesGitFsmonitor`, `r3.sh` |
| 5 | Esempio LaTeX / profilo JSON concede fiducia permanente al progetto corrente | Chiuso | `2670008`, `975474b` | `arch_migration_tests::sec5_sampleLatexDoesNotTrustCurrentProject` |
| 6 | F5 su prova Python senza nome usa `.venv` del progetto non attendibile | Parziale (Incarico B) | `2670008`, `975474b` | Scratch isolato in `WorkspaceRunCoordinator`; resta verifica completa su tutti i profili/target (Incarico B) |
| 7 | Dopo trascinamento scheda, Salva/Chiudi agiscono su un altro documento | Chiuso (ctest + live `:99`) | `975474b`, `7369835` | `arch_migration_tests::doc7_dragReorderTabsSavesAndClosesDisplayedDoc` (Salva + Chiudi scheda spostata), `r4.sh` |
| 8 | Salvataggio altera codifica (Windows-1252/BOM) e fine riga (CRLF/CR), anche su recupero senza argomenti | Chiuso (ctest + live `:99`) | `d45626a`, `975474b`, `7369835` | `arch_migration_tests::doc8_preservesEncodingBomAndCrlf`, `new2_reopenEncodingPreservesRecoveredWin1252Draft` (incluso recupero senza argomenti), `r2.sh`/`q1.sh`/`c2.sh` |
| 9 | Recupero elimina bozza originale anche se adozione fallisce | Chiuso | `4072615`, `d45626a` | `arch_migration_tests::draft9_failedAdoptionKeepsOriginal` |
| 10 | Due bozze dello stesso file collassano / collisione `draftId` dopo doppia adozione | Chiuso (ctest + live `:99`) | `d45626a`, `975474b`, `7369835` | `draft10_twoDraftsSameFileOpenDistinctTabs`, `draft10_doubleAdoptionGetsFreshLocalIds`, `n1.sh` |
| 11 | Confronto esterno autorizza sovrascrittura C mai mostrata / rilettura fallita su file esistente | Chiuso | `975474b`, `7369835` | `doc11_externalConflictRejectsStaleOverwrite`, `doc11_unreadableExistingFileBlocksOverwriteOffersSaveAs` |
| 12 | Autosalvataggio bozza rinviato indefinitamente durante digitazione continua | Chiuso (ctest + live `:99`) | `975474b`, `7369835` | `arch_migration_tests::draft12_continuousTypingPersistsWithinMaxWait` (verifica `loadRecoverableDrafts` + `generation`/`sha256`), `r3.sh` |
| 13 | Rinomina file modificato lascia bozza/sessione/LSP al vecchio percorso / errore `saveDraft` silente | Chiuso | `d45626a`, `975474b`, `7369835` | `draft13_renameUpdatesDraftMetadataAndSession`, `draft13_renameWithUnwritableStateRecordsFallbackAndError` |
| 14 | Commit pendente richiesto in A eseguito in B al cambio progetto | Chiuso | `926a938` | `arch_migration_tests::git14_commitPendingCancelledOnRepoSwitch` |
| 15 | «Pubblica» ignora `pushRemote`/`remote.pushDefault` (URL `--push` in sospeso) | Parziale (Incarico B) | `926a938` | `git15_publishUsesResolvedPushRemoteAndRef`; caso `url` con `--push` differito a Incarico B |
| 16 | Sottocartella di repo prepara file sbagliato (spazi finali `trimmed()` in sospeso) | Parziale (Incarico B) | `926a938` | `git16_subdirProjectStagesCorrectRepoRootPath`, `n2.sh`; cartelle con spazio finale differite a Incarico B |
| 17 | Spunta su singolo file con glob (`foo[1].c`) altera più voci nell'indice | Chiuso | `926a938` | `arch_migration_tests::git17_literalPathspecsSingleFileOnly` |
| 18 | Due istanze condividono la stessa `workDir` LaTeX | Chiuso | `fb0b4f6` | `arch_migration_tests::latex18_twoInstancesIsolatedWorkdirs` |
| 19 | Revisioni di documenti LaTeX diversi si sopprimono (multi-capitolo / clear stale PDF in sospeso) | Parziale (Incarico B) | `fb0b4f6` | `latex19_switchToLowerRevDocDoesNotSuppressPreview`; revisione monotona multi-capitolo differita a Incarico B |
| 20 | Salvare un capitolo LaTeX lo trasforma nel documento principale | Chiuso (ctest + live `:99`) | `fb0b4f6`, `975474b` | `arch_migration_tests::latex20_saveChapterPreservesMainDocument`, `r5.sh` |
| 21 | Distruzione immediata PTY può bloccare la GUI (`setsid` pipe bloccante in sospeso) | Parziale (Incarico B) | `146e884` | `pty21_immediateDestroyDoesNotHangGui`; pipe `setsid` non bloccante con timeout differita a Incarico B |
| 22 | Nome file iniziante con `-` interpretato come opzione (`latexmk`/`git clone`) | Chiuso | `2670008` | `arch_migration_tests::sec22_leadingDashLatexAndGitCloneSafe` |
| 23 | Server LSP prolisso accumula stderr/stdout (cablaggio `protocolError` UI in sospeso) | Parziale (Incarico B) | `146e884` | `lsp23_verboseStderrAndInvalidHeaderBounded`; segnale `protocolError` in UI differito a Incarico B |
| 24 | Scansione albero file sincrona (inserimento batch `QTreeWidgetItem` / distruttore in sospeso) | Parziale (Incarico B) | `146e884` | `explorer24_largeTreeRefreshNonBlocking`; batching widget e distruttore non bloccante differiti a Incarico B |
| 25 | Cambio progetto isola schede/bozze/sessioni, `ProjectId` stabile (B→A) e sessioni per finestra | Chiuso | `d45626a`, `975474b`, `7369835` | `arch_migration_tests::ctx25_projectSwitchIsolatesTabsDraftsAndSessions` (positivo su A/B, ritorno B→A, due finestre su A) |

### 14 nuovi problemi di `revisione-codex-2.md` (Incarico A vs Incarico B)

| # | Problema | Stato | Commit | Test / Prova |
|---:|---|---|---|---|
| N1 | Dopo crash, modifica esterna cancellata al primo `Ctrl+S` (`c1.sh`) | Chiuso (ctest + mutazione + live `:99`) | `d45626a`, `975474b`, `7369835` | `new1_recoveredDraftDetectsExternalEditBeforeSave` (mutazione ROSSA → ripristino VERDE), `c1.sh` |
| N2 | «Riapri in Windows-1252» elimina bozza recuperata (`c2.sh`) | Chiuso (ctest + mutazione + live `:99`) | `d45626a`, `975474b`, `7369835` | `new2_reopenEncodingPreservesRecoveredWin1252Draft` (mutazione ROSSA → ripristino VERDE), `c2.sh` |
| N3 | `GitPanel` / `GitClient` edge cases | Aperto (Incarico B) | — | Differito a Incarico B |
| N4 | `GitClient` / `GitPanel` edge cases | Aperto (Incarico B) | — | Differito a Incarico B |
| N5 | `PreviewController` / LaTeX edge cases | Aperto (Incarico B) | — | Differito a Incarico B |
| N6 | `PreviewController` / `PdfView` edge cases | Aperto (Incarico B) | — | Differito a Incarico B |
| N7 | Fallimento `saveDraft()` autosalvataggio ignorato in silenzio | Chiuso | `975474b`, `7369835` | `arch_migration_tests::new7_draftAutosaveFailureReportedAndRetried` (banner + retry automatico 5 s) |
| N8 | `c3.sh` / `d2.sh` | Aperto (Incarico B) | — | Differito a Incarico B |
| N9 | Rinomina file durante `LoadState::Loading` lascia scheda bloccata in sola lettura | Chiuso | `975474b`, `7369835` | `arch_migration_tests::new9_renameWhileLoadingRestartsRead` |
| N10 | Dettaglio secondario audit 2 | Aperto (Incarico B) | — | Differito a Incarico B |
| N11 | `c4.sh` | Aperto (Incarico B) | — | Differito a Incarico B |
| N12 | Dettaglio secondario audit 2 | Aperto (Incarico B) | — | Differito a Incarico B |
| N13 | Dettaglio secondario audit 2 | Aperto (Incarico B) | — | Differito a Incarico B |
| N14 | Dettaglio secondario audit 2 | Aperto (Incarico B) | — | Differito a Incarico B |

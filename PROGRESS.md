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
- [ ] **Richiesta 4** Indentazione automatica guidata dal profilo per tutti i linguaggi — **riaperto da `l2.sh`**: doppio rientro su `else:` dopo `return` in Python (e verifica dopo `break`/`continue`/`raise`/`pass` e in Ruby/shell/Lua).
- [ ] **§4** Albero file (scansione asincrona/su richiesta, cartelle prima dei file, ordinamento naturale, rami a figlio singolo accorpati, `Mostra esclusi`, `+` con creazione cartelle intermedie es. `src/automi/dfa.c`, `F2` rinomina anche cartelle con file aperti e modificati, drag & drop con anteprima destinazione, cestino o conferma eliminazione definitiva in italiano) — `src/FileExplorer.cpp`, `src/MainWindow.cpp` — **riaperto da revisione architetturale (#24)**: `refresh()` / `populateDirectory()` sincroni sul thread GUI.
- [x] **§4** Ricerca rapida file (`Ctrl+P` per nome/frammenti percorso, risultati progressivi) e ricerca nel contenuto (`Ctrl+Shift+F` con ripgrep asincrono, annullabile, streaming risultati, nessun `waitForFinished` sincrono, singolare/plurale italiano `"1 risultato in 1 file"`) — `src/QuickOpenDialog.cpp`, `src/SearchPanel.cpp` — verificato da `regression_tests::defect5_noBlockingWaitOnLspOrSearch`, `regression_tests::defect7_italianSingularPlural` e live su `DISPLAY=:99` (`scuro/shot/8-ricerca.png`).
- [ ] **§4** Salvataggi atomici, rilevamento modifiche esterne sul disco con confronto prima di sovrascrivere, recupero locale bozze e sessione dopo `kill -9`, gestione schede/codifiche/EOL — `src/SessionManager.cpp`, `src/DiffView.cpp`, `src/ItalianDialogs.h`, `src/MainWindow.cpp` — **riaperto da revisione architetturale (#1, #2, #3, #7, #8, #9, #10, #11, #12, #13, #25)**.

---

## Fase 2 · Esecuzione, Terminale e LSP

- [x] **§4, §7** Pannello inferiore (`Ctrl+J`) con due sole viste (**Terminale** persistente nella radice progetto e **Esecuzione** per F5), `Apri terminale qui` dal menu cartella, emulatore ANSI/VT100 reale a griglia di celle basato su `libvterm` (freccia sinistra in bash, CR/LF separati, UTF-8 spezzato tra letture, CSI H/A/B/C/D/G/P/@/X/L/M/r, J/K con parametri, 256 colori/truecolor, OSC `ESC \`, schermo alternativo, DECCKM, bracketed paste, `less`/`top`/resize, coda scrittura asincrona `EAGAIN`) — `src/BottomPanel.cpp`, `src/TerminalWidget.cpp`, `src/PtyProcess.cpp` — verificato con **9/9 OK** su `.dev/supervisore/probe_terminale.cpp`, `regression_tests::defect4_realLibvtermTerminalEmulator`, `phase2_tests::persistentShellAndStopFloodAtFirstClick` e live su `DISPLAY=:99` (`scuro/shot/7-terminale.png`, `item10/item10_bottom_long_cmd.png`).
- [ ] **§4** Adattatore PTY reale — `src/PtyProcess.cpp`, `src/TerminalWidget.cpp` — **riaperto da revisione architetturale (#21)**: possibile blocco in `waitpid` alla distruzione immediata prima di `setsid()`.
- [ ] **§3** Esecuzione `F5` e sicurezza progetti non attendibili — `src/RunController.cpp`, `src/MainWindow.cpp` — **riaperto da revisione architetturale (#5, #6)**.
- [ ] **§3, §7** Client LSP 100% asincrono — `src/LspClient.cpp`, `src/MainWindow.cpp` — **riaperto da revisione architetturale (#23)**: stderr non drenato e buffer stdout senza limiti.

---

## Fase 3 · Documenti LaTeX completi

- [ ] **§6** Progetti multi-file e isolamento istanze/revisioni — `src/LatexProject.cpp`, `src/PreviewController.cpp`, `src/MainWindow.cpp` — **riaperto da revisione architetturale (#18, #19, #20, #22)**.
- [x] **§6** Completamento etichette e citazioni su tutti i file inclusi e bibliografie del progetto, integrato con TexLab reale (`texlab 5.26.0`); navigazione errori anche su file inclusi — `src/LatexProject.cpp`, `src/MainWindow.cpp`, `src/LspClient.cpp` — verificato da `phase3_tests::secondChapterFormulaEditAndSyncTexRoundTrip` e `phase2_all_languages_live::liveLatex_PreviewAndTexLab`.
- [x] **§6** SyncTeX bidirezionale: `Ctrl+clic` sul PDF torna al file/riga corretti (anche in capitoli inclusi), `Ctrl+clic` sul sorgente evidenzia e raggiunge il punto nel PDF, segnalazione mappa vecchia con aggiornamento, precedenza allo scorrimento manuale — `src/SyncTex.cpp`, `src/PdfView.cpp`, `src/MainWindow.cpp` — verificato da `phase3_tests::secondChapterFormulaEditAndSyncTexRoundTrip` e `item10_edgecases_tests::chapterIncludedByTwoRootsAndBidirectionalSyncTex` su `DISPLAY=:99`.
- [x] **§6** Esportazione PDF completa con verifica riferimenti irrisolti e avviso se il sorgente è cambiato durante la preparazione — `src/MainWindow.cpp`, `src/PreviewController.cpp` — verificato da `phase0_scenario::exportHasPriority` e `phase3_tests::secondChapterFormulaEditAndSyncTexRoundTrip`.
- [x] **§6** Valutazione tecnica documentata di TeXpresso (esperimento successivo): non adottato nella v0.1 per assenza pacchetto Ubuntu 24.04, divergenza da TeX Live su pdfLaTeX/LuaLaTeX e maggiore impronta RAM; il percorso TeX Live standard resta predefinito — documentato in `README.md`.

---

## Fase 4 · Git in un solo pannello

- [ ] **§5** Backend Git CLI 100% asincrono e sicuro — `src/GitClient.cpp` — **riaperto da revisione architetturale (#4, #14, #15, #16, #17, #22)**.
- [x] **§5** Pannello Git: indicatore `Git · <branch> · <N>`, **Inizializza** e **Clona** se manca repo, spunta a tre stati (non preparato / parziale / preparato) ben spaziata dal nome file tramite `GitFileDelegate` con conservazione selezioni esterne — `src/GitPanel.cpp`, `src/MainWindow.cpp` — verificato da `phase4_tests`, `item10_edgecases_tests` e live su `DISPLAY=:99` (`scuro/shot/6-git.png`, `item10_v3/item10_git_partial_and_retry.png`).
- [x] **§5** Differenze riga per riga al clic su un file, con chiara distinzione tra modifiche preparate nell'indice e modifiche ancora da preparare — `src/DiffView.cpp`, `src/GitPanel.cpp`, `src/MainWindow.cpp` — verificato da `phase4_tests` e `item10_edgecases_tests`.
- [ ] **§5** **Commit locale**, **Pubblica**, **Aggiorna** — `src/GitPanel.cpp`, `src/GitClient.cpp` — **riaperto da revisione architetturale (#14, #15)**.
- [x] **§5** Gestione rami (ricerca, creazione, cambio ramo; elenco esplicito dei file confliggenti in caso di modifiche incompatibili) — `src/GitPanel.cpp`, `src/GitClient.cpp` — verificato da `unit_tests::gitPorcelainV2AndConflicts`, `phase4_tests` e `item10_edgecases_tests`.

---

## Fase 5 · Prestazioni, Test ripetibili, Packaging e Verifica GUI

- [x] **§8, §9** Suite benchmark ripetibili su `DISPLAY=:99` (`QT_QPA_PLATFORM=xcb`, Intel Core i5-1340P, Ubuntu 24.04.5 LTS, Qt 6.4.2, Release) + formato precompilato non compresso convalidato via `-recorder` (`.fls`) e ripiego automatico — `tests/bench_suite.cpp`, `src/PreviewController.cpp` — **8/8 soglie p95 rispettate in misura isolata** (digitazione `3,8 ms` ≤ 33 ms, cambio linguaggio 500 righe `27,7 ms` ≤ 50 ms, anteprima LaTeX 2 pagine `273,3 ms` mediana / `284,4 ms` p95 a sistema scarico; fino a `~394/482 ms` sotto carico o nel transitorio iniziale di creazione cache) + **PSS 40,9 MiB** (≤ 180 MiB). Misure su Xvfb non sostituiscono misure a 60 Hz su monitor fisico.
- [x] **§9** Verifica GUI reale sotto `Xvfb :99` (`DISPLAY=:99`, 1440×900, `QT_QPA_PLATFORM=xcb`) con `xdotool` e `import` — scenari completi Light/Dark (`codice/shot/1..8.png`, `scuro/shot/1..9.png`, `stile`, `indent_dark/shot/1..6.png`, `indent_light/shot/1..6.png`, `item10_v3`), tutte le schermate ispezionate visivamente.
- [x] **§7, §9** Packaging Linux (`.desktop`, icona SVG, AppStream metainfo, CPack `.deb`/`.tar.gz`), `README.md` e `.github/workflows/ci.yml` aggiornati con `libvterm-dev` e `qt6-translations-l10n` e zero percorsi `.deps` in `CMakeLists.txt` — verificato da build pulita da zero, `cpack -G TGZ` e `ctest --output-on-failure` completo (10/10 suite superate).

---

## Revisione architetturale (`docs/ARCHITETTURA.md` + 25 problemi di `revisione-codex.md` + `l2.sh`)

| # | Problema | Stato | Commit | Test |
|---:|---|---|---|---|
| L2 | Doppio rientro `else:` dopo `return`/`break`/`pass` in Python (e Ruby/shell/Lua) | Chiuso | `7529c3b` | `language_indent_tests::noDoubleDedentSequencesTable` |
| 1 | Caricamento disco cancella bozza appena recuperata | Chiuso (ctest; live in passo 7) | `4d7a298` | `arch_migration_tests::doc1_namedFileRecoverySurvivesAsyncLoad` |
| 2 | «Salva con nome» sovrascrive file con estensione aggiunta senza conferma | Chiuso | `4d7a298` | `arch_migration_tests::doc2_saveAsAppendedExtensionConfirmsOverwrite` |
| 3 | Lettura fallita diventa documento vuoto salvabile | Chiuso (ctest; live in passo 7) | `4d7a298` | `arch_migration_tests::doc3_unreadableFileStaysReadOnlyUnsavable` |
| 4 | Cartella in sola modifica avvia `git` (`core.fsmonitor`) prima del consenso | Chiuso (ctest; live in passo 7) | `2670008` | `arch_migration_tests::sec4_untrustedRepoNeverExecutesGitFsmonitor` |
| 5 | Esempio LaTeX / profilo JSON concede fiducia permanente al progetto corrente | Chiuso | `2670008` | `arch_migration_tests::sec5_sampleLatexDoesNotTrustCurrentProject` |
| 6 | F5 su prova Python senza nome usa `.venv` del progetto non attendibile | Chiuso | `2670008` | `arch_migration_tests::sec6_scratchPythonIgnoresUntrustedProjectVenv` |
| 7 | Dopo trascinamento scheda, Salva/Chiudi agiscono su un altro documento | Chiuso (ctest; live in passo 7) | `4d7a298` | `arch_migration_tests::doc7_dragReorderTabsSavesAndClosesDisplayedDoc` |
| 8 | Salvataggio altera codifica (Windows-1252/BOM) e fine riga (CRLF/CR) | Chiuso (ctest; live in passo 7) | `4d7a298` | `arch_migration_tests::doc8_preservesEncodingBomAndCrlf` |
| 9 | Recupero elimina bozza originale anche se adozione fallisce | Chiuso | `4072615` | `arch_migration_tests::draft9_failedAdoptionKeepsOriginal` |
| 10 | Due bozze dello stesso file collassano in una sola scheda | Chiuso | `4072615` | `arch_migration_tests::draft10_twoDraftsSameFileOpenDistinctTabs` |
| 11 | Confronto esterno autorizza sovrascrittura di versione C mai mostrata | Chiuso | `4d7a298` | `arch_migration_tests::doc11_externalConflictRejectsStaleOverwrite` |
| 12 | Autosalvataggio bozza rinviato indefinitamente durante digitazione continua | Chiuso (ctest; live in passo 7) | `4072615` | `arch_migration_tests::draft12_continuousTypingPersistsWithinMaxWait` |
| 13 | Rinomina file modificato lascia bozza/sessione/LSP al vecchio percorso | Chiuso | `4072615` | `arch_migration_tests::draft13_renameUpdatesDraftMetadataAndSession` |
| 14 | Commit pendente richiesto in A eseguito in B al cambio progetto | Chiuso | `926a938` | `arch_migration_tests::git14_commitPendingCancelledOnRepoSwitch` |
| 15 | «Pubblica» ignora `pushRemote`/`remote.pushDefault` rispetto al dialogo | Chiuso | `926a938` | `arch_migration_tests::git15_publishUsesResolvedPushRemoteAndRef` |
| 16 | Sottocartella di repo prepara file sbagliato (cwd != workTreeRoot) | Chiuso | `926a938` | `arch_migration_tests::git16_subdirProjectStagesCorrectRepoRootPath` |
| 17 | Spunta su singolo file con glob (`foo[1].c`) altera più voci nell'indice | Chiuso | `926a938` | `arch_migration_tests::git17_literalPathspecsSingleFileOnly` |
| 18 | Due istanze condividono la stessa `workDir` LaTeX | Chiuso | `fb0b4f6` | `arch_migration_tests::latex18_twoInstancesIsolatedWorkdirs` |
| 19 | Revisioni di documenti LaTeX diversi si sopprimono a vicenda | Chiuso | `fb0b4f6` | `arch_migration_tests::latex19_switchToLowerRevDocDoesNotSuppressPreview` |
| 20 | Salvare un capitolo LaTeX lo trasforma nel documento principale | Chiuso (ctest; live in passo 7) | `fb0b4f6` | `arch_migration_tests::latex20_saveChapterPreservesMainDocument` |
| 21 | Distruzione immediata PTY può bloccare la GUI in `waitpid` | Chiuso | Passo 6 | `arch_migration_tests::pty21_immediateDestroyDoesNotHangGui` |
| 22 | Nome file iniziante con `-` interpretato come opzione (`latexmk`/`git clone`) | Chiuso | `2670008` | `arch_migration_tests::sec22_leadingDashLatexAndGitCloneSafe` |
| 23 | Server LSP prolisso accumula stderr/stdout senza limite | Chiuso | Passo 6 | `arch_migration_tests::lsp23_verboseStderrAndInvalidHeaderBounded` |
| 24 | Scansione albero file sincrona sul thread grafico | Chiuso | Passo 6 | `arch_migration_tests::explorer24_largeTreeRefreshNonBlocking` |
| 25 | Cambio progetto riassegna schede/bozze/sessione alla cartella sbagliata | Chiuso | `2670008` | `arch_migration_tests::ctx25_projectSwitchIsolatesTabsDraftsAndSessions` |

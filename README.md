# Lesto — IDE per codice e LaTeX

IDE desktop leggero per Linux costruito con **C++20, Qt 6 Widgets, Qt PDF e QScintilla**.
Progettato per programmare quotidianamente in qualsiasi linguaggio (C, C++, Rust, Go, Python e
profili estensibili via JSON) con **LaTeX integrato** (anteprima PDF affiancata, progetti multi-file
e SyncTeX bidirezionale), **terminale PTY persistente**, **client LSP asincrono**, **Git in un solo
pannello** e **modalità scura completa**.

> **Regola di progetto** — Se Git è lento, il compilatore è occupato o il completamento è ancora in
> avvio, il prossimo carattere compare comunque al ritmo normale.

---

## Funzionalità principali

- **Interfaccia essenziale e modalità scura completa**: nessuna pagina di benvenuto; all'avvio senza
  progetto apre subito un foglio vuoto con **Apri cartella** e i 3 progetti recenti. Tema **Chiaro /
  Scuro / Segui il sistema** ricordato tra sessioni e applicato istantaneamente senza riavvio su tutta
  l'interfaccia (editor e sintassi di ogni linguaggio, margini, schede, albero file, ricerca,
  suggerimenti, terminale, output, differenze Git, dialoghi, menu, barra di stato e cornice PDF), con
  contrasto ≥ 4,5:1 verificato (WCAG 2.1). La pagina PDF resta **bianca per impostazione predefinita**
  con opzione persistente **Inverti pagina**.
- **Uso quotidiano**: multi-scheda con `Ctrl+Tab` MRU, scheda di anteprima riutilizzabile al singolo
  clic (promossa a permanente digitando o con doppio clic), albero file con ordinamento naturale,
  cartelle accorpabili, `Mostra esclusi`, creazione percorsi annidati (`src/automi/dfa.c`), `F2`
  rinomina, drag & drop con anteprima destinazione, cestino o conferma esplicita, ricerca rapida file
  (`Ctrl+P`), ricerca nel contenuto con `ripgrep` asincrono (`Ctrl+Shift+F`), salvataggi atomici,
  confronto modifiche esterne sul disco, recupero locale bozze dopo arresto anomalo e ripristino
  sessione. **A capo automatico (`Alt+Z`)** per scheda ricordato per linguaggio, **visualizzatore PDF**
  nativo in scheda dedicata (riconoscimento da `%PDF-`, 200+ pagine, zoom, ricerca `Ctrl+F`, selezione
  testo, password, `Inverti pagina`, ricarica su disco e sessione), avviso sicuro per file binari
  («Apri comunque come testo (sola lettura)») e **anteprima Markdown GFM in tempo reale** affiancata
  senza Qt WebEngine (titoli, elenchi, attività, tabelle, citazioni, blocchi codice colorati coi lexer
  di Lesto, immagini locali, scorrimento sincronizzato, blocco rete/script/schemi non sicuri).
- **Un solo selettore per tutti i linguaggi (`Ctrl+L`), riconoscimento automatico e indentazione**:
  - **36 profili integrati** (C, C++, Rust, Go, Python, LaTeX, Java, Kotlin, C#, PHP, Lua, Perl, R,
    Swift, Dart, Scala, Haskell, Assembly, TOML, INI, Makefile, Dockerfile, PowerShell, JavaScript,
    TypeScript, Bash, Ruby, SQL, CMake, JSON, YAML, Markdown, HTML, CSS, XML, Testo semplice) più
    profili JSON personalizzati in `~/.config/Lesto/languages/*.json`.
  - **Riconoscimento automatico** (`src/LanguageDetector.*`): estensione, nomi file speciali
    (`Makefile`, `Dockerfile`, `CMakeLists.txt`, `.bashrc`, `.editorconfig`, `Cargo.toml`, ecc.),
    shebang (`#!/usr/bin/env python3`, ecc.), modeline Vim/Emacs, header `.h` trattati come C++ nei
    progetti C++, e proposta discreta dal contenuto per fogli senza nome (senza cambiare mai la scelta
    esplicita dell'utente).
  - **Evidenziazione incrementale multi-riga** (`src/CodeLexer.*`): parole chiave, tipi, stringhe
    (incluse multiriga `"""`, `` `...` ``, `r#"..."#`, `[[...]]` e f-string Python), decoratori,
    numeri, funzioni e commenti (inclusi commenti a blocco annidati Rust/Haskell/Kotlin/Swift), con
    contrasto ≥ 4,5:1 in entrambi i temi.
  - **Indentazione automatica guidata dal profilo** (`src/AutoIndent.*`): aumento dopo `{`/`(`/`[`/`:`/
    `then`/`do`/`def`/`class`/`\begin{}`/tag HTML/XML, rientro automatico su `}`/`)`/`]`/`else`/`elif`/
    `except`/`fi`/`done`/`end`/`\end{}`/`</tag>` e dopo `return`/`break`/`pass` in Python, blocco su 3
    righe con Invio fra `{` e `}`, tabulazioni per Go e Makefile, rispetto di `.editorconfig` e
    dell'indentazione del file, `Tab`/`Shift+Tab` su selezione, incolla fedele senza deformazioni,
    chiusura automatica parentesi/virgolette (disattivabile, con scavalcamento e avvolgimento
    selezione), `Ctrl+/` per commentare/scommentare e singolo annullamento per azione.
  - Ultimi 4 linguaggi in cima a `Ctrl+L`, ricerca digitando, **Nuova prova in…**, modello minimo su
    richiesta, selezione bersaglio `F5` (target CMake via File API, binari Cargo, pacchetti Go, punti
    d'ingresso e `.venv` Python, comando personalizzato), avviso chiaro per strumenti assenti con
    **Configura**.
- **Esecuzione (`F5` / `Shift+F5`), Terminale (`Ctrl+J`) e LSP**:
  - Pannello inferiore a due sole viste (**Terminale** persistente e **Esecuzione** interattiva per
    `scanf`/`input()`), `Apri terminale qui` dal menu cartella, emulatore ANSI/VT100 reale a griglia
    celle basato su `libvterm` (CSI completo, 256 colori / truecolor, schermo alternativo, DECCKM,
    bracketed paste, UTF-8 spezzato su letture parziali, coda scrittura asincrona `EAGAIN`), storico
    limitato a 10.000 righe con aggiornamenti a gruppi e avviso righe scartate, arresto dell'intero
    gruppo di processi con escalation garantita a `SIGKILL` al primo clic senza chiudere la shell,
    errori `file:riga` cliccabili.
  - Esecuzione immediata anche su fogli senza nome (copia temporanea + output privato) e rilevamento
    target CMake tramite **CMake File API (`codemodel-v2`)** (supporta `add_subdirectory` e
    `RUNTIME_OUTPUT_DIRECTORY`); se la compilazione fallisce non avvia mai il vecchio binario.
  - Client LSP JSON-RPC 2.0 100% asincrono (`clangd`, `rust-analyzer`, `gopls`, `pyright-langserver`,
    `texlab`, profili JSON) senza attese sincrone nel thread grafico, avvio su richiesta, conversione
    UTF-8/UTF-16 (testata con accenti ed emoji), scarto delle risposte tardive, fusione dei
    completamenti senza spostare la selezione e disattivazione dell'auto-build di TexLab per evitare
    doppie compilazioni.
- **LaTeX completo**:
  - Completamenti locali immediati (`\fra`, `\beg`, `\sum`, `\ref{`, `\cit`) con campi modello
    (`Tab` / `Shift+Tab` / `Esc`) e nome ambiente sincronizzato.
  - Progetti multi-file con individuazione del documento principale (`\documentclass`, `% !TEX root`,
    scelta ricordata in caso di più documenti principali), copia privata fuori dal repository con
    overlay delle bozze aperte, indicizzazione cross-file di etichette e `.bib`.
  - Anteprima rapida a revisioni numerate (120 ms + una passata) con cache asincrona del formato
    precompilato non compresso del preambolo (`pdflatex -ini -recorder` con manifest `.fls` che
    convalida tutti i file del progetto incluse schede non salvate, dipendenze `.sty`/`.cls`/`.cfg`
    annidate, file nuovi che possono fare shadowing o `\InputIfFileExists`, data per `\today`,
    versione/mtime di `pdflatex` e dei file TeX Live, esclusione automatica di `\jobname`, macro
    ambigue e pacchetti che aprono file di output nel preambolo, più ripiego automatico su `pdflatex`
    standard) e compilazione completa/esportazione PDF (`F5` / `Ctrl+E`, `latexmk -norc`,
    `-no-shell-escape`).
  - **SyncTeX bidirezionale** (`Ctrl+clic` sul PDF e sul sorgente), segnalazione mappa vecchia con
    aggiornamento e precedenza allo scorrimento manuale.
- **Git in un solo pannello (`Ctrl+Shift+G`)**: lettura locale asincrona (`git --no-optional-locks
  status --porcelain=v2 --branch -z`), Inizializza/Clona, spunta a tre stati (con conservazione dello
  staging parziale esterno), differenze riga per riga (modifiche preparate vs da preparare), **Commit
  locale**, **Pubblica** (mai `--force`, diventa **Riprova pubblicazione** se respinto conservando il
  commit locale), **Aggiorna** (solo fast-forward; se divergono conserva lo stato e spiega le opzioni)
  e gestione rami con elenco dei file in conflitto.

---

## Installazione e compilazione

Servono un compilatore C++20, CMake ≥ 3.21, Qt ≥ 6.4 (Core, Gui, Widgets, Concurrent, Pdf, Svg),
QScintilla per Qt 6 e, per le funzionalità di sistema, `git`, `ripgrep` (facoltativo ma consigliato),
compilatori/interpreti dei linguaggi usati e TeX Live con `latexmk` e `synctex`.

### 1. Dipendenze

**Ubuntu 24.04 o successive / Debian 12 o successive** (verificato su Ubuntu 24.04 e in CI):

```sh
sudo apt install cmake g++ git ripgrep clangd python3 \
     qt6-base-dev qt6-pdf-dev qt6-svg-dev qt6-translations-l10n libqscintilla2-qt6-dev libvterm-dev \
     libpcre2-dev libgl-dev libxkbcommon-dev file dpkg-dev \
     texlive-latex-base texlive-latex-recommended texlive-fonts-recommended \
     texlive-lang-italian texlive-binaries latexmk
```

> Nota su QTermWidget e `libvterm`: nei repository ufficiali di Ubuntu 24.04 è presente solo la
> versione Qt 5 di QTermWidget (`libqtermwidget5-1-dev`). Lesto integra quindi un emulatore terminale
> ANSI/VT100 reale a griglia di celle basato su `libvterm` (pacchetto ufficiale `libvterm-dev` di
> Ubuntu 24.04) e POSIX PTY (`openpty`/`setsid`).

**Fedora** (nomi dei pacchetti indicativi):

```sh
sudo dnf install cmake gcc-c++ git ripgrep clang-tools-extra python3 \
     qt6-qtbase-devel qt6-qtpdf-devel qt6-qtsvg-devel qscintilla-qt6-devel libvterm-devel pcre2-devel \
     texlive-scheme-basic texlive-collection-latexrecommended \
     texlive-collection-fontsrecommended texlive-babel-italian texlive-hyphen-italian latexmk
```

### 2. Compilazione, test e pacchetti Linux

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
(cd build && QT_QPA_PLATFORM=offscreen ctest --output-on-failure)
```

Installazione o generazione pacchetti (`.tar.gz` / `.deb`):

```sh
cmake --install build --prefix ~/.local    # installazione utente (bin, .desktop, icona, metainfo)
(cd build && cpack -G TGZ)                 # archivio Linux
(cd build && cpack -G DEB)                 # pacchetto Debian/Ubuntu
```

---

## Scorciatoie principali

| Scorciatoia | Azione |
|---|---|
| `Ctrl+N` | Nuova scheda vuota |
| `Ctrl+F` / `Ctrl+H` | Barra Trova / Sostituisci non modale nel file (`F3`/`Shift+F3`, `Esc`, `Alt+C`/`Alt+W`/`Alt+R`, regex sicure) |
| `Ctrl+G` | Vai alla riga (`riga` o `riga:colonna`) |
| `Alt+Z` | Attiva / disattiva l'a capo automatico (ricordato per linguaggio) |
| `Ctrl+P` | Ricerca rapida file per nome o frammenti di percorso |
| `Ctrl+Shift+F` | Ricerca nel contenuto del progetto (`ripgrep`) |
| `Ctrl+L` | Selettore unificato linguaggi, nuova prova, bersaglio F5 e configurazione strumenti |
| `Ctrl+Tab` / `Ctrl+Shift+Tab` | Passa tra schede recenti (MRU) conservando cursore, console e PDF |
| `Ctrl+B` | Mostra / nasconde la barra laterale (File / Ricerca / Git) |
| `Ctrl+J` | Mostra / nasconde il pannello inferiore (Terminale / Esecuzione) |
| `F5` / `Shift+F5` | Esegui programma o compila LaTeX / Ferma processo e figli |
| `Ctrl+E` | Esporta PDF della compilazione completa |
| `F6` / `Ctrl+\` | Vista singola sorgente↔anteprima (LaTeX/Markdown) / Ripristina le due metà |
| `Ctrl+clic` (LaTeX / PDF / Codice) | SyncTeX bidirezionale o vai a definizione LSP |
| `Ctrl+/` | Commenta / scommenta la riga o la selezione corrente secondo il linguaggio |
| `Ctrl+S` / `Ctrl+Shift+S` | Salva (scrittura atomica) / Salva con nome |

---

## Profili linguaggio personalizzati (JSON)

Puoi aggiungere qualsiasi linguaggio creando un file `.json` in `~/.config/Lesto/languages/` (o dalla
voce **Profilo JSON…** nella tendina `Ctrl+L`):

```json
{
  "id": "ruby",
  "label": "Ruby",
  "extensions": [".rb"],
  "highlight": "ruby",
  "keywords": ["def", "end", "class", "if", "else"],
  "run": [{"program": "ruby", "args": ["{file}"], "cwd": "{fileDir}"}],
  "languageServer": {"program": "ruby-lsp", "args": []}
}
```

Le variabili `{file}`, `{fileDir}`, `{fileBase}`, `{projectDir}`, `{outBinary}`, `{outDir}` vengono
sostituite nei singoli argomenti senza interpolazione di shell.

---

## Valutazione di TeXpresso

Come previsto dalla specifica (§6, *Esperimento successivo*), TeXpresso è stato valutato: utilizza una
variante integrata di XeTeX (Tectonic) e un proprio visualizzatore SDL/MuPDF. Nella versione 0.1 non è
stato adottato come motore predefinito perché non è pacchettizzato su Ubuntu 24.04, può divergere da
TeX Live su pacchetti pdfLaTeX/LuaLaTeX e aumenta l'occupazione di RAM. Il flusso standard basato su
TeX Live (`pdflatex`/`xelatex`/`lualatex` + `latexmk` + `QtPdf` + `SyncTeX`) rimane sempre disponibile
e garantisce piena fedeltà tipografica.

---

## Test e benchmark (Fase 5)

```sh
(cd build && QT_QPA_PLATFORM=offscreen ctest --output-on-failure)   # unit_tests, fasi 0..4, regressioni, live LSP, casi limite §1-§9
(cd build && DISPLAY=:99 QT_QPA_PLATFORM=xcb ./bench_suite)         # suite benchmark ripetibili
```

### Risultati misurati (build Release, `offscreen` e `xcb` su Xvfb 1440×900)

- **Macchina**: Intel Core i5-1340P (16 thread logici), Ubuntu 24.04.5 LTS, Qt 6.4.2, build Release.
- **Nota metodologica**: le misure su `offscreen` e `xcb` (Xvfb) rilevano il completamento del disegno nel
  backing store Qt e **non** equivalgono a una misura con presentazione fisica del fotogramma a 60 Hz sul
  portatile di riferimento.

| Operazione | Prove | `offscreen` med / p95 | `xcb` (Xvfb) med / p95 | Obiettivo p95 | Esito |
|---|---:|---:|---:|---:|---|
| Digitazione durante build | 100 | 3,2 / 4,6 ms | 3,8 / 5,4 ms | ≤ 33 ms | OK |
| Suggerimenti locali LaTeX | 200 | 0,8 / 1,5 ms | 1,2 / 1,9 ms | ≤ 50 ms | OK |
| Cambio linguaggio (500 righe) | 100 | 15,5 / 25,5 ms | 16,5 / 28,5 ms | ≤ 50 ms | OK |
| Riapertura del terminale | 100 | 2,3 / 2,4 ms | 2,9 / 3,2 ms | ≤ 50 ms | OK |
| Apertura file 100 KB | 100 | 20,1 / 26,4 ms | 19,9 / 32,8 ms | ≤ 100 ms | OK |
| Stato Git locale (5.000 file, 10 mod.) | 20 | 31,0 / 36,1 ms | 10,7 / 12,2 ms | ≤ 300 ms | OK |
| Avvio a caldo (finestra + primo carattere) | 20 | 92,6 / 106,5 ms | 151,9 / 156,7 ms | ≤ 500 ms | OK |
| Anteprima LaTeX breve (2 pagine) | 20 | 284,0 / 287,7 ms | 284,5 / 294,9 ms | ≤ 400 ms | OK |
| Albero file 2.500 voci (pausa max GUI) | 5 | 5,5 / 6,3 ms | 6,1 / 25,1 ms | ≤ 33 ms | OK |
| AutoIndent parola completa (Invio) | 100 | 0,3 / 0,3 ms | 0,3 / 0,3 ms | ≤ 5 ms | OK |
| Snapshot profili linguaggio O(1) | 200 | 0,0 / 0,0 ms | 0,0 / 0,0 ms | ≤ 1 ms | OK |
| Apertura barra Trova | 30 | 2,4 / 2,5 ms | 3,4 / 4,2 ms | ≤ 50 ms | OK |
| Primo risultato file 10 MB | 20 | 12,0 / 49,2 ms | 13,1 / 14,2 ms | ≤ 100 ms | OK |
| Digitazione con tutte le occorrenze evidenziate | 100 | 2,0 / 2,1 ms | 2,1 / 2,3 ms | ≤ 16 ms | OK |
| Prima pagina PDF 200 pagine | 15 | 24,0 / 31,2 ms | 21,8 / 37,3 ms | ≤ 200 ms | OK |
| Cambio pagina PDF già in cache | 50 | 6,4 / 7,7 ms | 3,6 / 8,2 ms | ≤ 16 ms | OK |
| Anteprima Markdown aggiornata (500 righe) | 20 | 59,3 / 62,4 ms | 61,1 / 65,7 ms | ≤ 100 ms | OK |
| Digitazione Markdown 5.000 righe con anteprima | 100 | 2,7 / 2,9 ms | 3,1 / 3,7 ms | ≤ 16 ms | OK |
| `Alt+Z` a capo automatico (10.000 righe) | 20 | 29,9 / 49,6 ms | 30,6 / 57,3 ms | ≤ 100 ms | OK |

- **Indagine e ottimizzazione anteprima LaTeX breve**: con la cache asincrona del **formato precompilato non
  compresso del preambolo con convalida `-recorder` (`.fls`)** (SHA-256 di tutti gli input del progetto
  incluse bozze non salvate, impronta anti-shadowing dei file locali, mtime/dimensione di `pdflatex` e di
  tutti gli input TeX Live, data per `\today`, esclusione di `\jobname`/pacchetti con `OUTPUT` imprevisti e
  ripiego automatico su `pdflatex` standard), in misura isolata a sistema scarico il solo `pdflatex` resta
  intorno a **141 / 146 ms** (totale **288 ms p95 `offscreen` / 295 ms p95 `xcb`**, pausa `120,5 / 121,1 ms`).
  Sotto carico o nel transitorio mentre la cache viene costruita in background su `texlive-full`, il p95 può
  comunque avvicinarsi o superare i 400 ms.
- **Memoria PSS** (`/proc/<pid>/smaps_rollup`):
  - Processo IDE con 5 sorgenti brevi aperti e PDF chiuso: **38,7 MiB PSS `offscreen` / 40,8 MiB PSS `xcb`** (obiettivo ≤ 180 MiB — OK).
  - Consumo aggregato con visualizzatore PDF, terminale e processi attivi: **177,8 MiB PSS `offscreen` / 174,8 MiB PSS `xcb`**.

---

## Licenza

GPL-3.0 (vedi `LICENSE`). QScintilla è distribuito con licenza GPLv3 o commerciale.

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
  sessione.
- **Un solo selettore per tutti i linguaggi (`Ctrl+L`)**: ultimi 4 linguaggi in cima, ricerca
  digitando, **Nuova prova in…**, modello minimo su richiesta, selezione bersaglio `F5` (target CMake,
  binari Cargo, pacchetti Go, punti d'ingresso e `.venv` Python, comando personalizzato), avviso chiaro
  per strumenti assenti con pulsante **Configura**, ed estensione tramite profili JSON in
  `~/.config/Lesto/languages/*.json`.
- **Esecuzione (`F5` / `Shift+F5`), Terminale (`Ctrl+J`) e LSP**:
  - Pannello inferiore a due sole viste (**Terminale** persistente e **Esecuzione** interattiva per
    `scanf`/`input()`), `Apri terminale qui` dal menu cartella, storico limitato a 10.000 righe con
    aggiornamenti a gruppi e avviso righe scartate, arresto dell'intero gruppo di processi al primo
    clic senza chiudere la shell, errori `file:riga` cliccabili.
  - Esecuzione immediata anche su fogli senza nome (copia temporanea + output privato); se la
    compilazione fallisce non avvia mai il vecchio binario.
  - Client LSP JSON-RPC 2.0 asincrono (`clangd`, `rust-analyzer`, `gopls`, `pyright-langserver`,
    `texlab`, profili JSON) con avvio su richiesta, conversione UTF-8/UTF-16 (testata con accenti ed
    emoji), scarto delle risposte tardive, fusione dei completamenti senza spostare la selezione e
    disattivazione dell'auto-build di TexLab per evitare doppie compilazioni.
- **LaTeX completo**:
  - Completamenti locali immediati (`\fra`, `\beg`, `\sum`, `\ref{`, `\cit`) con campi modello
    (`Tab` / `Shift+Tab` / `Esc`) e nome ambiente sincronizzato.
  - Progetti multi-file con individuazione del documento principale (`\documentclass`, `% !TEX root`,
    scelta ricordata in caso di più documenti principali), copia privata fuori dal repository con
    overlay delle bozze aperte, indicizzazione cross-file di etichette e `.bib`.
  - Anteprima rapida a revisioni numerate (120 ms + una passata) e compilazione completa/esportazione
    PDF (`F5` / `Ctrl+E`, `latexmk -norc`, `-no-shell-escape`).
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

Servono un compilatore C++20, CMake ≥ 3.21, Qt ≥ 6.4 (Core, Gui, Widgets, Concurrent, Pdf),
QScintilla per Qt 6 e, per le funzionalità di sistema, `git`, `ripgrep` (facoltativo ma consigliato),
compilatori/interpreti dei linguaggi usati e TeX Live con `latexmk` e `synctex`.

### 1. Dipendenze

**Ubuntu 24.04 o successive / Debian 12 o successive** (verificato su Ubuntu 24.04 e in CI):

```sh
sudo apt install cmake g++ git ripgrep clangd python3 \
     qt6-base-dev qt6-pdf-dev libqscintilla2-qt6-dev libgl-dev libxkbcommon-dev \
     texlive-latex-base texlive-latex-recommended texlive-fonts-recommended \
     texlive-lang-italian texlive-binaries latexmk
```

> Nota su QTermWidget: nei repository ufficiali di Ubuntu 24.04 è presente solo la versione Qt 5
> (`libqtermwidget5-1-dev`). Per garantire compilazione pulita su Ubuntu 24.04 senza dipendenze esterne,
> Lesto integra un emulatore terminale nativo basato su POSIX PTY (`openpty`/`setsid`) e parser ANSI/VT100.

**Fedora** (nomi dei pacchetti indicativi):

```sh
sudo dnf install cmake gcc-c++ git ripgrep clang-tools-extra python3 \
     qt6-qtbase-devel qt6-qtpdf-devel qscintilla-qt6-devel \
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
| `Ctrl+P` | Ricerca rapida file per nome o frammenti di percorso |
| `Ctrl+Shift+F` | Ricerca nel contenuto del progetto (`ripgrep`) |
| `Ctrl+L` | Selettore unificato linguaggi, nuova prova, bersaglio F5 e configurazione strumenti |
| `Ctrl+Tab` / `Ctrl+Shift+Tab` | Passa tra schede recenti (MRU) conservando cursore, console e PDF |
| `Ctrl+B` | Mostra / nasconde la barra laterale (File / Ricerca / Git) |
| `Ctrl+J` | Mostra / nasconde il pannello inferiore (Terminale / Esecuzione) |
| `F5` / `Shift+F5` | Esegui programma o compila LaTeX / Ferma processo e figli |
| `Ctrl+E` | Esporta PDF della compilazione completa |
| `F6` / `Ctrl+\` | Vista singola sorgente↔PDF / Ripristina le due metà |
| `Ctrl+clic` (LaTeX / PDF / Codice) | SyncTeX bidirezionale o vai a definizione LSP |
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
(cd build && QT_QPA_PLATFORM=offscreen ctest --output-on-failure)   # unit_tests + fasi 0..4
(cd build && QT_QPA_PLATFORM=offscreen ./bench_suite)               # suite benchmark ripetibili
```

### Risultati misurati (build Release, piattaforma `offscreen`)

- **Macchina**: Intel Core i5-1340P (16 thread logici), Ubuntu 24.04.5 LTS, Qt 6.4.2, piattaforma `offscreen`.
- **Nota metodologica**: le misure su `offscreen` rilevano il completamento del disegno nel backing store Qt
  e **non** equivalgono a una misura con presentazione fisica del fotogramma a 60 Hz sul portatile di riferimento.

| Operazione | Prove | Mediana | p95 | Massimo | Obiettivo p95 | Esito |
|---|---:|---:|---:|---:|---:|---|
| Digitazione durante build | 100 | 2,8 ms | 3,1 ms | 6,3 ms | ≤ 33 ms | OK |
| Suggerimenti locali LaTeX | 200 | 0,9 ms | 1,6 ms | 2,8 ms | ≤ 50 ms | OK |
| Cambio linguaggio (500 righe) | 100 | 22,0 ms | 43,3 ms | 45,3 ms | ≤ 50 ms | OK |
| Riapertura del terminale | 100 | 4,9 ms | 6,6 ms | 9,2 ms | ≤ 50 ms | OK |
| Apertura file 100 KB | 100 | 38,7 ms | 41,1 ms | 53,2 ms | ≤ 100 ms | OK |
| Stato Git locale (5.000 file, 10 mod.) | 20 | 41,9 ms | 51,9 ms | 58,2 ms | ≤ 300 ms | OK |
| Avvio a caldo (finestra + primo carattere) | 20 | 102,8 ms | 106,7 ms | 143,3 ms | ≤ 500 ms | OK |
| Anteprima LaTeX breve (2 pagine) | 20 | 544,9 ms | 552,4 ms | 558,8 ms | ≤ 400 ms | **MANCATA** |

- **Dettaglio anteprima LaTeX breve**: pausa `125,0 / 126,6 ms`, compilatore `pdflatex` di sistema `391,4 / 397,3 ms`,
  overhead complessivo di Lesto (copia privata + log + apertura e rendering PDF) `~28,5 ms`. La soglia dei 400 ms
  risulta mancata in questo ambiente principalmente per il tempo del binario `pdflatex` stesso (~397 ms al p95).
- **Memoria PSS** (`/proc/<pid>/smaps_rollup`):
  - Processo IDE con 5 sorgenti brevi aperti e PDF chiuso: **39,9 MiB PSS** (obiettivo ≤ 180 MiB — OK).
  - Consumo aggregato con visualizzatore PDF, terminale e processi attivi: **160,8 MiB PSS**.

---

## Licenza

GPL-3.0 (vedi `LICENSE`). QScintilla è distribuito con licenza GPLv3 o commerciale.

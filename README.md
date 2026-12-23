<img src="resources/app/lesto.svg" alt="Icona di Lesto" width="96" align="right">

# Lesto — IDE per codice e LaTeX

**Lesto** è un ambiente di sviluppo per Linux e macOS, leggero e rapidissimo, pensato per programmare ogni giorno
e per scrivere in LaTeX e Markdown con l'anteprima accanto al testo.

- **Codice**: 36 linguaggi riconosciuti automaticamente, colori della sintassi, indentazione automatica,
  esecuzione con `F5` nel terminale integrato, completamento e diagnostica LSP, Git in un solo pannello.
- **LaTeX**: anteprima PDF affiancata che si aggiorna quando premi **Ricompila** (`F5`) e si può stringere o
  nascondere, formule pronte da richiamare per nome, progetti con più file, SyncTeX.
- **Markdown**: anteprima in tempo reale, anche su documenti di migliaia di sezioni.
- **PDF**: visualizzatore integrato con zoom, ricerca e selezione del testo.
- **Tema chiaro e scuro**, a capo automatico attivabile con `Alt+Z`, recupero delle modifiche dopo un arresto improvviso.

Scritto in C++20 con Qt 6 e QScintilla, senza browser incorporato: si avvia in meno di 0,1 s e con
cinque file aperti occupa circa 35 MiB di memoria.

| Markdown con anteprima (tema scuro) | LaTeX con anteprima PDF (tema chiaro) |
|---|---|
| ![Lesto con un file Markdown e l'anteprima](docs/img/lesto-md.png) | ![Lesto con un file LaTeX e l'anteprima PDF](docs/img/lesto-tex.png) |

---

## Installazione rapida (Ubuntu 24.04)

Verificata da zero su Ubuntu 24.04 pulito, comando per comando. Servono circa 5 minuti.

**1. Installa le dipendenze**

```sh
sudo apt install cmake g++ git ripgrep clangd python3 \
     qt6-base-dev qt6-pdf-dev qt6-svg-dev qt6-translations-l10n libqscintilla2-qt6-dev libvterm-dev \
     libpcre2-dev libgl-dev libxkbcommon-dev file dpkg-dev \
     texlive-latex-base texlive-latex-recommended texlive-fonts-recommended \
     texlive-lang-italian texlive-binaries latexmk
```

I pacchetti `texlive-*` e `latexmk` servono solo per LaTeX; `clangd` per il completamento in C/C++.

**2. Scarica e compila**

```sh
git clone https://github.com/Gabriele8967/lesto.git
cd lesto
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
```

**3. Installa** (scegli uno dei due modi)

Come pacchetto di sistema, con voce nel menu delle applicazioni:

```sh
(cd build && cpack -G DEB)
sudo apt install ./build/lesto_*.deb
```

Oppure solo per il tuo utente, senza `sudo` (in `~/.local`):

```sh
cmake --install build --prefix ~/.local
```

**4. Avvia Lesto**

Dopo l'installazione Lesto compare tra le applicazioni con la sua icona:

- **Dal menu**: premi il tasto <kbd>Super</kbd> (quello con il logo di Windows), scrivi `Lesto` e premi
  <kbd>Invio</kbd>.
- **Nella barra laterale**: con Lesto aperto, clic destro sulla sua icona nella barra → **Aggiungi ai
  preferiti**. Da quel momento lo avvii con un clic.
- **Da un file**: nel gestore dei file, clic destro su un file (per esempio `.py`, `.tex`, `.md`) →
  **Apri con** → **Lesto**.
- **Dal terminale**:

```sh
lesto                    # foglio vuoto
lesto ~/progetti/tesi    # apre una cartella come progetto
lesto programma.py       # apre un singolo file
```

Se dopo l'installazione in `~/.local` l'icona non compare nel menu o il comando `lesto` non viene trovato,
esci e rientra nella sessione: Ubuntu aggiorna il menu e aggiunge `~/.local/bin` al `PATH` al nuovo accesso.

### Aggiornamento

```sh
cd lesto
git pull
cmake --build build -j"$(nproc)"
(cd build && cpack -G DEB) && sudo apt install ./build/lesto_*.deb   # oppure: cmake --install build --prefix ~/.local
```

### Disinstallazione

```sh
sudo apt remove lesto                         # se installato come pacchetto
xargs rm -f < build/install_manifest.txt      # se installato in ~/.local (dalla cartella lesto)
```

Impostazioni, sessioni e bozze di recupero restano nella tua cartella personale. Per eliminare ogni traccia:

```sh
rm -rf ~/.config/Lesto ~/.local/share/Lesto ~/.local/share/lesto ~/.local/state/lesto
```

### macOS (Homebrew)

Richiede gli Xcode Command Line Tools (`xcode-select --install`) e [Homebrew](https://brew.sh/).

**1. Installa le dipendenze**

```sh
brew install cmake ripgrep qtbase qtsvg qtwebengine qscintilla2 libvterm pcre2
```

`qtwebengine` è necessario perché su Homebrew include il modulo `Qt6::Pdf`. Per LaTeX, installa [MacTeX](https://tug.org/mactex/) (o `brew install --cask basictex` con `latexmk` e `babel-italian`) e assicurati che `/Library/TeX/texbin` sia nel `PATH`.

**2. Compila e installa**

```sh
git clone https://github.com/Gabriele8967/lesto.git
cd lesto
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(sysctl -n hw.ncpu)"
cmake --install build --prefix ~/.local
```

Assicurati che `~/.local/bin` sia nel `PATH` (per esempio in `~/.zshrc`), poi avvia dal terminale con `lesto`.

### Altre distribuzioni Linux

Lesto richiede **Qt 6.4 o successivo**. Debian 12, Fedora 38+ e derivate recenti dovrebbero funzionare
con i pacchetti equivalenti (vedi [Compilazione per sviluppatori](#installazione-e-compilazione)), ma
**non sono state verificate**. Ubuntu 22.04 ha Qt 6.2 e non è supportata.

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
    (`Tab` / `Shift+Tab` / `Esc`) e nome ambiente sincronizzato. I campi si annidano (`\sqrt` dentro
    `\frac`) e nel testo i comandi matematici aggiungono da soli `$ $`. Sono suggeriti anche i comandi e
    gli ambienti definiti nel preambolo (`\newcommand`, `\DeclareMathOperator`, `\newtheorem`).
  - **Formule pronte** (187, di informatica teorica): `\dfa`, `\pumpingregolari`, `\rice`, `\savitch`…
    bastano le prime lettere del nome o una parola chiave (`\pila`, `\riduzione`), poi `Tab`. `Ctrl+M`
    apre l'elenco con la ricerca; **Le mie formule…** apre `~/.config/Lesto/formule.txt`, dove
    aggiungerne altre (`nome ;; formula ;; descrizione ;; parole chiave`).
  - **Scrittura assistita**: `\begin` si chiude da solo con `Tab`, `Invio` o scritto a mano; `Invio` in un
    elenco aggiunge `\item` e su una voce vuota esce; `$` si comporta come una parentesi; `Ctrl+B` e
    `Ctrl+I` per grassetto e corsivo; il nome di un ambiente si corregge insieme in `\begin` e `\end`;
    `Ctrl+Invio` ricompila. `\input{`, `\includegraphics{` e `\usepackage{` propongono file del progetto e
    pacchetti. Un'immagine incollata diventa un file in `immagini/` e una figura.
  - **Sezioni** nella barra laterale, **Conta le parole** e **Controllo ortografico** (menu Modifica) nella
    lingua di `babel`, con suggerimenti dal tasto destro. Servono `libhunspell` e i dizionari
    (`sudo apt install libhunspell-1.7-0 hunspell-it hunspell-en-us`).
  - **PDF a richiesta**: il documento si compila all'apertura e poi solo con **Ricompila** (`F5`). Dalla
    barra di stato si può scegliere «Quando salvo» o «Mentre scrivo». Il pannello si stringe trascinando
    il bordo e si nasconde con `Ctrl+\`, con ✕ o trascinandolo fino in fondo; la scelta è ricordata.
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
  - **SyncTeX bidirezionale** (doppio clic su una parola del PDF porta alla stessa parola nel sorgente, trascinando si seleziona il testo; `Ctrl+clic` sul sorgente porta al PDF), segnalazione mappa vecchia con
    aggiornamento e precedenza allo scorrimento manuale.
- **Git in un solo pannello (`Ctrl+Shift+G`)**: lettura locale asincrona (`git --no-optional-locks
  status --porcelain=v2 --branch -z`), Inizializza/Clona, spunta a tre stati (con conservazione dello
  staging parziale esterno), differenze riga per riga (modifiche preparate vs da preparare), **Commit
  locale**, **Pubblica** (mai `--force`, diventa **Riprova pubblicazione** se respinto conservando il
  commit locale), **Aggiorna** (solo fast-forward; se divergono conserva lo stato e spiega le opzioni)
  e gestione rami con elenco dei file in conflitto.

---

## Installazione e compilazione

Sezione per chi sviluppa Lesto o usa un'altra distribuzione.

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
| `Ctrl+B` | Mostra / nasconde la barra laterale (File / Ricerca / Git / Sezioni). Mentre scrivi in LaTeX: grassetto |
| `Ctrl+I` / `Ctrl+Invio` (LaTeX) | Corsivo / Ricompila |
| `Ctrl`+rotella o pizzico sul PDF, pulsanti `−` `+` `Adatta` | Ingrandisce / rimpicciolisce la pagina attorno al puntatore; `Adatta` la riporta alla larghezza del pannello |
| `Ctrl+J` | Mostra / nasconde il pannello inferiore (Terminale / Esecuzione) |
| `F5` / `Shift+F5` | Esegui programma o compila LaTeX / Ferma processo e figli |
| `Ctrl+E` | Esporta PDF della compilazione completa |
| `Ctrl+\` | Mostra / nasconde l'anteprima accanto al testo (LaTeX/Markdown) |
| `F6` | Vista singola sorgente↔anteprima (LaTeX/Markdown) |
| `Ctrl+M` | Inserisci formula: elenco delle formule pronte con ricerca (LaTeX) |
| Doppio clic su una parola del PDF (LaTeX) | Vai alla parola nel sorgente |
| `Ctrl+clic` (LaTeX / Codice) | Vai al punto nel PDF o a definizione LSP |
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

### Risultati misurati (build Release, piattaforma `offscreen`, sistema scarico)

- **Macchina**: Intel Core i5-1340P (16 thread logici), Ubuntu 24.04.5 LTS, Qt 6.4.2, build Release.
- **Nota metodologica**: le misure rilevano il completamento del disegno nel backing store Qt e **non**
  equivalgono a una misura con presentazione fisica del fotogramma a 60 Hz su un monitor reale.
- Le soglie valgono sia per il 95° percentile sia per il caso peggiore.

| Operazione | Prove | Mediana | p95 | Massimo | Soglia | Esito |
|---|---:|---:|---:|---:|---:|---|
| Digitazione durante build | 100 | 4,6 ms | 4,9 ms | 11,9 ms | ≤ 33 ms | OK |
| Suggerimenti locali LaTeX | 200 | 0,8 ms | 1,5 ms | 1,8 ms | ≤ 50 ms | OK |
| Cambio linguaggio (500 righe) | 100 | 17,3 ms | 28,1 ms | 37,7 ms | ≤ 50 ms | OK |
| Riapertura del terminale | 100 | 2,2 ms | 2,4 ms | 5,3 ms | ≤ 50 ms | OK |
| Apertura file 100 KB | 100 | 19,8 ms | 27,4 ms | 45,4 ms | ≤ 100 ms | OK |
| Stato Git locale (5.000 file, 10 mod.) | 20 | 29,4 ms | 35,0 ms | 36,0 ms | ≤ 300 ms | OK |
| Avvio a caldo (finestra + primo carattere) | 20 | 71,7 ms | 84,7 ms | 88,5 ms | ≤ 500 ms | OK |
| Anteprima LaTeX breve (2 pagine) | 20 | 285,2 ms | 292,2 ms | 294,1 ms | ≤ 400 ms | OK |
| Albero file 2.500 voci (pausa max GUI) | 5 | 6,3 ms | 7,4 ms | 7,4 ms | ≤ 33 ms | OK |
| AutoIndent parola completa (Invio) | 100 | 0,3 ms | 0,3 ms | 0,5 ms | ≤ 5 ms | OK |
| Snapshot profili O(1) (N6) | 200 | 0,0 ms | 0,0 ms | 0,0 ms | ≤ 1 ms | OK |
| Apertura barra Trova | 30 | 2,3 ms | 2,5 ms | 3,9 ms | ≤ 50 ms | OK |
| Primo risultato file 10 MB | 20 | 4,7 ms | 6,5 ms | 51,8 ms | ≤ 100 ms | OK |
| Digitazione con tutte le occorrenze evidenziate | 100 | 1,0 ms | 1,0 ms | 1,2 ms | ≤ 16 ms | OK |
| Prima pagina PDF 200 pagine | 15 | 20,8 ms | 30,8 ms | 30,8 ms | ≤ 200 ms | OK |
| Cambio pagina PDF già in cache | 50 | 2,2 ms | 2,7 ms | 2,9 ms | ≤ 16 ms | OK |
| Anteprima Markdown aggiornata (500 righe) | 20 | 63,2 ms | 66,8 ms | 67,8 ms | ≤ 100 ms | OK |
| Digitazione Markdown 5.000 righe con anteprima | 100 | 1,9 ms | 2,2 ms | 2,3 ms | ≤ 16 ms | OK |
| Anteprima Markdown aggiornata (5.000 sezioni) | 20 | 71,2 ms | 78,7 ms | 78,9 ms | ≤ 150 ms | OK |
| Anteprima Markdown completa (5.000 sezioni) | 20 | 71,8 ms | 79,0 ms | 80,3 ms | ≤ 500 ms | OK |
| Anteprima Markdown 5.000 sezioni (pausa max GUI) | 20 | 6,7 ms | 13,3 ms | 13,6 ms | ≤ 16 ms | OK |
| Alt+Z a capo automatico (10.000 righe) | 20 | 13,6 ms | 20,1 ms | 29,2 ms | ≤ 100 ms | OK |

- **Indagine e ottimizzazione anteprima LaTeX breve**: con la cache asincrona del **formato precompilato non
  compresso del preambolo con convalida `-recorder` (`.fls`)** (SHA-256 di tutti gli input del progetto
  incluse bozze non salvate, impronta anti-shadowing dei file locali, mtime/dimensione di `pdflatex` e di
  tutti gli input TeX Live, data per `\today`, esclusione di `\jobname`/pacchetti con `OUTPUT` imprevisti e
  ripiego automatico su `pdflatex` standard), in misura isolata a sistema scarico il solo `pdflatex` resta
  intorno a **140 / 145 ms** (totale **289 ms p95 `offscreen` / 288 ms p95 `xcb`**, pausa `120,6 / 121,1 ms`).
  Sotto carico o nel transitorio mentre la cache viene costruita in background su `texlive-full`, il p95 può
  comunque avvicinarsi o superare i 400 ms.
- **Memoria PSS** (`/proc/<pid>/smaps_rollup`):
  - Processo IDE con 5 sorgenti brevi aperti e PDF chiuso: **35,0 MiB** (obiettivo ≤ 180 MiB).
  - Schermo a densità doppia (Retina), un documento LaTeX compilato 25 volte e 3 PDF da 40 pagine aperti, memoria
    privata: massimo **162 MiB**, **73 MiB** dopo dieci secondi di riposo. Le pagine disegnate si liberano quando la
    scheda non è visibile. Su macOS il valore di Monitoraggio Attività comprende anche i buffer della finestra.
  - Consumo aggregato con visualizzatore PDF, terminale e server di linguaggio attivi: **175,1 MiB**.

---

## Problemi noti

Casi limite segnalati dalla revisione indipendente del codice e non ancora corretti. Nessuno causa la
perdita di testo.

- **Bozze di recupero, dopo un arresto improvviso in una finestra di pochi millisecondi**:
  - se chiudi una scheda scegliendo «Chiudi senza salvare» mentre la sua bozza viene scritta su disco e
    Lesto termina in quell'istante, al riavvio la bozza scartata può essere proposta di nuovo;
  - se rinomini un file durante il suo primo salvataggio automatico, la scrittura della bozza fallisce e
    Lesto termina prima del nuovo tentativo, la bozza viene recuperata con il vecchio nome.
- **Anteprima Markdown**:
  - i link interni `[testo](#titolo)` possono portare a una posizione approssimata e non funzionano
    per i titoli dentro una citazione;
  - un documento composto da pochi blocchi enormi (per esempio tabelle da migliaia di righe) viene
    disegnato in un unico passaggio, con una breve pausa dell'interfaccia;
  - le immagini locali molto grandi vengono decodificate sul thread grafico.
- **Visualizzatore PDF**: a zoom molto alto l'uso di memoria cresce sensibilmente finché la pagina è visibile.
- **LSP**: le colonne delle diagnostiche possono andare perse per i file usciti dalla cache.
- **Ricerca nel progetto senza `ripgrep`**: la ricerca di righe vuote non trova risultati (con `ripgrep`
  installato, come indicato sopra, funziona).
- Le misure di velocità sono state fatte senza un monitor reale: su schermi 4K o con il portatile a
  batteria i tempi possono essere più alti.

---

## Licenza

GPL-3.0 (vedi `LICENSE`). QScintilla è distribuito con licenza GPLv3 o commerciale.

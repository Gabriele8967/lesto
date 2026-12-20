# Lesto · fase 0

Prototipo della fase 0 della specifica «Lesto — IDE per codice e LaTeX» (v0.1):
un editor LaTeX con PDF affiancato, completamenti locali e misure dei tempi.
L'obiettivo è verificare il rischio principale: **si digita al ritmo normale mentre il PDF si aggiorna**.

## Installazione

Lesto per ora si compila dai sorgenti. Servono un compilatore C++20, CMake ≥ 3.21,
Qt ≥ 6.4 (Widgets e PDF), QScintilla per Qt 6 e una distribuzione TeX con latexmk.

### 1. Dipendenze

**Ubuntu 24.04 o successive, Debian 12 o successive** — provato su Ubuntu 24.04 (anche in CI):

```sh
sudo apt install cmake g++ qt6-base-dev qt6-pdf-dev libqscintilla2-qt6-dev \
     texlive-latex-base texlive-latex-recommended texlive-fonts-recommended \
     texlive-lang-italian latexmk
```

**Fedora** — nomi dei pacchetti non ancora verificati:

```sh
sudo dnf install cmake gcc-c++ qt6-qtbase-devel qt6-qtpdf-devel qscintilla-qt6-devel \
     texlive-scheme-basic texlive-collection-latexrecommended \
     texlive-collection-fontsrecommended texlive-babel-italian texlive-hyphen-italian latexmk
```

**Arch Linux, Manjaro, EndeavourOS** — non ancora verificato (Qt PDF fa parte di `qt6-webengine`):

```sh
sudo pacman -S --needed base-devel cmake qt6-base qt6-webengine qscintilla-qt6 \
     texlive-basic texlive-latex texlive-latexrecommended texlive-fontsrecommended \
     texlive-langitalian texlive-binextra
```

**openSUSE Tumbleweed** — non ancora verificato:

```sh
sudo zypper install cmake gcc-c++ qt6-base-devel qt6-pdf-devel qscintilla-qt6-devel \
     texlive-latex texlive-latexmk texlive-collection-latexrecommended \
     texlive-collection-fontsrecommended texlive-babel-italian texlive-hyphen-italian
```

Altre distribuzioni: cerca i pacchetti di sviluppo di Qt 6 (base e PDF), QScintilla per
Qt 6 e TeX Live con latexmk. In alternativa puoi installare TeX Live dal sito ufficiale.
Se CMake non trova QScintilla, indica dove si trova con
`-DQSCINTILLA_INCLUDE_DIR=… -DQSCINTILLA_LIBRARY=…`.

### 2. Compilazione e installazione

```sh
git clone <indirizzo-del-repository> lesto && cd lesto
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
(cd build && QT_QPA_PLATFORM=offscreen ctest --output-on-failure)   # facoltativo
sudo cmake --install build          # in /usr/local: bin/lesto, voce nel menu, esempi
```

Per installarlo solo per il tuo utente, senza sudo:
`cmake --install build --prefix ~/.local`. Assicurati che `~/.local/bin` sia nel `PATH`.

Puoi anche avviarlo senza installarlo: `./build/lesto`.

Per disinstallarlo: `sudo xargs rm < build/install_manifest.txt`.

## Uso

```sh
lesto                                  # apre il documento di prova
lesto percorso/relazione.tex           # un documento qualsiasi
lesto --slow-compile 1500              # ogni compilazione dura 1,5 s in più
lesto --cpu-load 4                     # 4 processi occupano la CPU, come una build
```

| Tasto | Azione |
|---|---|
| Tab / Shift+Tab | accetta il suggerimento; campo successivo / precedente del modello |
| Esc | chiude l'elenco o esce dal modello |
| F5 | compilazione completa con latexmk (riferimenti, bibliografia) |
| Ctrl+E | esporta il PDF della compilazione completa |
| Ctrl+S | salva (scrittura atomica) |
| F6 / Ctrl+\\ | vista singola sorgente↔PDF / ripristina le due metà |
| Ctrl+rotella, Ctrl+= / Ctrl+- / Ctrl+0 | zoom del PDF / adatta alla larghezza |

Il documento di prova viene copiato in `~/.local/share/Lesto/Lesto/esempio/`, dove puoi modificarlo.
Il menu **Prova** attiva la compilazione lenta simulata. Il log delle durate è in
`~/.cache/lesto/timings.jsonl`. Si riassume con `python3 tools/summarize_timings.py`.

## Come funziona

- **Revisioni numerate**: ogni modifica incrementa la revisione. Dopo 120 ms di pausa
  parte una bozza (pdfLaTeX, una passata). C'è sempre al massimo una compilazione attiva
  e una bozza in attesa (la più recente): le revisioni intermedie non vengono compilate.
- **Copia privata** (`~/.cache/lesto/projects/<hash>/`): `src/` riproduce il progetto,
  copia solo i file cambiati e usa la bozza non salvata. Gli output vanno in `out-draft/` e
  `out-full/`. Ogni PDF riuscito viene copiato in `pdf/rev-*.pdf` insieme ai suoi dati
  SyncTeX. Nessun file ausiliario finisce nella cartella del progetto.
- **Nessuna attesa nel thread grafico**: la copia, la lettura del log e la copia del PDF
  avvengono in un lavoratore. Il compilatore è un `QProcess` asincrono. L'apertura e il
  disegno del PDF avvengono in un thread dedicato.
- **Scarto delle risposte superate**: sia il controllore sia il visualizzatore rifiutano un
  risultato più vecchio di quello già consegnato o mostrato.
- **Il PDF valido resta visibile**: un errore non tocca il visualizzatore. Lo stato diventa
  «Ultima versione valida» e il primo errore compare in basso: cliccandolo si va alla riga.
  Il focus non viene mai spostato. Se un argomento non viene chiuso, TeX non indica la riga:
  Lesto la ricava dall'inizio dell'argomento stampato nel log.
- **Visualizzatore**: mantiene la vecchia pagina finché la nuova non è disegnata. Disegna
  prima le pagine visibili, poi una per lato. Conserva pagina, posizione e zoom e tiene le
  immagini entro 96 MiB.
- **Esportazione e F5**: hanno priorità e interrompono la bozza in corso. Usano latexmk
  `-norc` con lo stesso motore dell'anteprima (pdfLaTeX, XeLaTeX con `fontspec` o
  `% !TEX program`, LuaLaTeX). Il `.bbl` prodotto viene riusato dalle bozze successive.
- **Sicurezza**: `-no-shell-escape` sempre, nessun latexmkrc del progetto. Un progetto mai
  visto si apre in sola modifica finché non si sceglie «Abilita compilazione».
- **Pausa adattiva**: se tre compilazioni di fila superano 1 s, la pausa si allunga e
  compare **Aggiorna al salvataggio**.

## Test

```sh
cd build && ctest --output-on-failure        # unitari + scenario (offscreen)
LESTO_REPORT_DIR=report ./phase0_scenario     # resoconto Markdown + schermate
```

Lo scenario usa la finestra vera, pdfLaTeX vero e tasti simulati. Verifica i completamenti
della tabella della sezione 6 e la digitazione durante una build lenta (3 s simulati).
Poi toglie una graffa, la reinserisce, consegna una risposta vecchia, esporta durante una
bozza e ripete le misure.

## Risultati (container Linux, 4 CPU, piattaforma offscreen)

| Misura | Mediana | p95 | Obiettivo p95 |
|---|---:|---:|---:|
| Tasto → disegno dell'editor, a riposo | 0,7 ms | 1,6 ms | ≤ 33 ms |
| … con anteprima continua e build lenta | 1,5 ms | 2,4 ms | ≤ 33 ms |
| … con in più 4 processi che saturano la CPU | 2,1 ms | 2,6 ms | ≤ 33 ms |
| Ultimo carattere → elenco suggerimenti | 0,6 ms | 0,8 ms | ≤ 50 ms |
| Ultimo tasto → pagina corretta visibile (2 pagine) | 297 ms | 306 ms | ≤ 400 ms |
| … di cui pdfLaTeX | 162 ms | 167 ms | — |

46 caratteri digitati durante una compilazione hanno prodotto 2 compilazioni in tutto.

## Limiti noti

- Le latenze arrivano fino alla fine del disegno nel backing store, non alla presentazione
  del fotogramma: la piattaforma offscreen non ha compositore né vsync. Sul portatile di
  riferimento vanno rimisurate con la presentazione del fotogramma o una ripresa ad alta velocità.
- Il container non è l'i5 con Iris Xe: le cifre non predicono quella macchina. Il documento
  di prova è breve. TikZ, figure grandi e bibliografie lunghe richiedono prove dedicate.
- L'anteprima è a passata singola: riferimenti nuovi restano `??` fino a F5 (Lesto lo segnala).
- Il documento principale è il file aperto: la scelta tra più documenti che includono lo
  stesso capitolo, SyncTeX nell'interfaccia, TexLab, schede, file e Git sono delle fasi
  successive. Non c'è ancora la barra laterale, quindi la regola dei 440 px non si applica.
- Il visualizzatore usa `QPdfDocument::render` in un thread proprio invece di
  `QPdfPageRenderer`, così anche l'apertura del PDF avviene fuori dal thread grafico.
- La copia temporanea non isola il compilatore dal sistema: serve un sandbox per i
  progetti non attendibili.

## Licenza

GPL-3.0 (vedi `LICENSE`). QScintilla è distribuito con licenza GPLv3 o commerciale:
un binario che lo usa va distribuito con una licenza compatibile con la GPLv3.

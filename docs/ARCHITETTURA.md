# Architettura di Lesto — Rifattorizzazione mirata

Progetto architettonico su `sviluppo` (commit `bf73304`, base specifica `Lesto.md` v0.1 e revisione `.dev/supervisore/revisione-codex.md`).
Obiettivo: eliminare perdita di dati, falle di fiducia e race asincrone riportando `MainWindow` (~2.543 righe) a sola composizione e presentazione, nel rispetto della regola di `Lesto.md` (*nessuna attesa sincrona sul thread grafico*) e senza astrazioni prive di uso concreto.

---

## 1. Verifica dei 25 problemi della revisione

La revisione è stata svolta su `a87a0fb`; il commit successivo `334edb7` (`AutoIndent`, `LanguageDetector`, 36 profili) non ha risolto nessuno dei 25 problemi. **Tutti i 25 difetti risultano confermati su `bf73304`**, inclusi i 7 già riprodotti dal vivo dal supervisore (`1, 3, 4, 7, 8, 12, 20` tramite `r1..r5.sh` e `q1..q3.sh`).

### Esito verifica dei 18 problemi da lettura del codice
| # | Esito | Evidenza su `bf73304` |
|---|---|---|
| 2 | Confermato | `MainWindow::saveTab:1357-1362`: aggiunge `defExt` dopo `QFileDialog::getSaveFileName` senza ricontrollare l'esistenza prima di `QSaveFile`. |
| 5 | Confermato | `openSampleLatexDocument:2269` e `openNewJsonProfileDialog:1738` chiamano `openFile(..., true)` → `setTrusted(true):2080` registra fiducia permanente per `m_projectDir`, carica `<m_projectDir>/.lesto/languages` e lancia `refreshCMakeTargetsAsync()`. |
| 6 | Confermato | `onRunOrCompile:1752,1785`: `inProject` è `false` su foglio senza nome (salta consenso), ma passa `req.projectDir = m_projectDir`; `RunController::buildPlan:348` chiama `detectPythonInterpreter(req.projectDir)` che esegue `<untrusted>/.venv/bin/python`. |
| 9 | Confermato | `SessionManager::saveDraft:290,308,313` ritorna `void` ignorando `open/write/commit` dei due `QSaveFile`; `adoptDraft:435` rimuove comunque la copia originale. |
| 10 | Confermato | `recoverDraftsIfAny:2007-2009`: la seconda bozza sullo stesso `filePath` trova con `findTabByPath` la scheda della prima e ne sovrascrive testo e `draftId`; `closeEvent` elimina `recovery/<instanceId>/` perdendo la prima. |
| 11 | Confermato | `compareExternalChange:1517-1522`: assegna `diskMtime = QFileInfo::lastModified()` corrente (versione C) ma `diskSnapshot = diskText` (versione B); `saveTab:1367` vede `curMtime == diskMtime` e sovrascrive C. |
| 13 | Confermato | `onPathRenamed:1548`: aggiorna `t->filePath`, watcher e titolo, ma non riscrive metadati della bozza, né sessione, né `didClose`/`didOpen` LSP. |
| 14 | Confermato | `GitPanel::setProjectDir:234` non azzera `m_pendingCommitMessage`; durante il cambio A→B lo status di A viene scartato, parte quello di B (`m_statusQueued`) e `onStatusUpdated:336` esegue `commitStaged` su B. |
| 15 | Confermato | `GitPanel::triggerPublish:389,402` mostra `st.upstream` nel dialogo e poi invoca `git push` senza remoto/refspec (`GitClient::pushExplicit:420`), che con `pushRemote`/`remote.pushDefault` invia altrove. |
| 16 | Confermato | Verificato con `git`: `status --porcelain=v2 -z` da `repo/src` emette percorsi relativi alla radice `repo/`, ma `GitClient` esegue `add/reset/diff` con `cwd = repo/src` preparando `repo/src/a.c` al posto di `repo/a.c`. |
| 17 | Confermato | Verificato con `git`: `git add -- foo[1].c` prepara sia `foo[1].c` sia `foo1.c`; `--` non disattiva i pathspec glob, serve `--literal-pathspecs`. |
| 18 | Confermato | `PreviewController::setProject:601`: `m_cacheDir` dipende solo da `SHA1(m_projectDir)`; due istanze condividono `src/`, `out-draft/`, `out-full/`, `pdf/rev-*.pdf` e `fmt/*.tmp`. |
| 19 | Confermato | `LatexEditor` numera `m_rev` da 0 per istanza; `PreviewController` tiene `m_lastQueuedRev` e `m_newestDelivered` globali senza resettarli al cambio documento (`setProject:595`, `deliver:1124`). |
| 21 | Confermato | `PtyProcess.cpp:71,80,174,182`: `~Session()` chiama `forceKillSync()` con `kill(-pgid, SIGKILL)` (ignora `ESRCH` se il figlio non ha ancora fatto `setsid()`) e `waitpid(leaderPid, &st, 0)` senza timeout **prima** di `closeResources()` (lasciando `masterFd` aperto). |
| 22 | **Confermato + rettifica** | `PreviewController.cpp:896,902` e `GitClient.cpp:359` passano `m_mainRel` e `url/destDir` senza disambiguazione. **Rettifica a «Dubbi non confermati»**: il revisore escludeva la riattivazione dello shell escape. Provato dal vivo con `latexmk 4.83`: un file chiamato `-pdflatex=touch PWN #.tex` (o `-pdflatex=pdflatex -shell-escape %O %S #.tex`) accanto a un `.tex` viene letto come opzione da `latexmk`, **sovrascrive `-no-shell-escape` ed esegue comandi arbitrari** (`PWN` creato). In `git clone`, senza `--`, un operando `--upload-pack=...` può parimenti eseguire codice. Il #22 va quindi trattato come **difetto di sicurezza**. |
| 23 | Confermato | `LspClient.cpp:76,78,236,254`: `SeparateChannels` senza leggere stderr (con `readBufferSize==0` Qt accumula stderr senza limite in RAM), `m_readBuf` illimitato senza `\r\n\r\n`, `contentLen` senza controllo `ok` né tetto. |
| 24 | Confermato | `FileExplorer.cpp:275,299,319,332`: `refresh()` + `populateDirectory()` + `std::sort` + fino a 8 livelli di compattazione + `restoreExpandedPaths()` girano sincroni sul thread GUI. |
| 25 | Confermato | `openFolder:809` cambia `m_projectDir` lasciando le schede di A; `flushDraftAutosave:1980` assegna B a tutte le bozze e `persistSession:2050` salva A+B in B; `SessionManager:204` usa un solo file di sessione per progetto senza identità finestra. |

**Dettagli aggiuntivi emersi su `bf73304`**: (a) su **#8**, `AutoIndent::computeNewline`, `LatexEditor::toggleComment` e `Tab` inseriscono `'\n'` letterale via `SCI_REPLACETARGET` aggirando `setEolMode`; (b) su **#20**, anche `setActiveTabLanguage:1262` (oltre a `saveTab:1407`) imposta direttamente `m_preview->setProject(fi.absolutePath(), fi.fileName())`; (c) `Chiudi cartella` (`MainWindow.cpp:789-801`) non azzera `m_gitPanel`, `m_trusted` e `m_preview`.

---

## 2. Proprietari dei dati, confronto col revisore e invarianti

### Proprietari unici di stato
| Componente | Stato posseduto (fonte unica di verità) | Non possiede |
|---|---|---|
| `DocumentController` | Mappa `DocumentId → DocumentRecord` e `QWidget* → DocumentId`: percorso canonico, `ownerProjectId`, stato caricamento (`Loading/Ready/LoadFailed`), `loadGen`, `editRev`, `TextEncoding`, `hasBom`, `EolStyle`, `decodeLossy`, `DiskVersion`, stato conflitto, `DraftState` (`draftId`, `originInstanceId`, `draftGen`, `firstDirtyMs`), watcher file, doppio timer autosalvataggio. | Layout schede, dialoghi Qt, stato di fiducia del progetto. |
| `ProjectContext` | `ProjectId`, `canonicalRoot`, `TrustState` legato alla sola `canonicalRoot`, `GitRepoInfo` (`workTreeRoot`, `repoGen`), `instanceId`/`windowId`, preferenze progetto (root LaTeX per capitolo, bersagli F5, vista, cartelle espanse), sessione per `(canonicalRoot, windowId)`. | Contenuto/codifica dei buffer aperti, processi figli di compilazione o LSP. |
| `SessionManager` | Persistenza atomica su `XDG_STATE_HOME/lesto`: registro istanze, bozze a generazione con SHA-256 (`saveDraft`/`adoptDraft` fallibili con `bool`), sessioni per `(canonicalRoot, windowId)` + puntatore `latest`, ultimi 3 progetti recenti. | Stato in memoria delle schede. |
| Adattatori asincroni (`PreviewController`, `GitClient`, `LspManager`, `RunController`, `FileExplorer`, `PdfView`, `SyncTexRunner`) | Coda/processo corrente, `workDir` privata per `instanceId` (LaTeX), filtro di consegna basato sui token immutabili di richiesta. | Decisioni di fiducia o conferma utente. |
| `MainWindow` | Solo composizione widget (`QTabWidget`, splitter, toolbar, banner, menu), traduzione comandi utente in chiamate ai controllori, dialoghi modali (`QFileDialog`, confronto diff, conferma fiducia/push). | `m_tabList`, `m_projectDir`, `m_trusted`, I/O file, codec, stato bozze o stato Git pendente. |

### Valutazione della proposta del revisore e differenze motivate
La scomposizione in tre blocchi proposta dal revisore (`DocumentController`, `ProjectContext`, identità immutabili sugli adattatori esistenti) è solida e viene adottata come ossatura. Le differenze motivate rispetto alla proposta:
1. **`ownerProjectId` su ogni `DocumentRecord` + `ScratchContext` (`ProjectId{0}`)**: la proposta tratta `ProjectContext` come stato della finestra; per chiudere davvero #5, #6 e #25 bisogna distinguere il progetto della finestra dal proprietario del documento. Esempio LaTeX (`BuiltinSample`), profili JSON utente e prove senza nome vivono in contesti isolati (`ProjectId{0}`): non alterano mai fiducia/sessione del progetto aperto e non leggono `.venv`/`.lesto`/comandi di progetti non attendibili.
2. **Transazione di bozza a generazione con checksum**: invece di due `QSaveFile` indipendenti (`.meta.json` e `.content`), la scrittura pubblica `<draftId>.g<N>.content` e poi committa atomicamente `<draftId>.g<N>.meta.json` contenente `sha256` e `size`; solo dopo verifica del commit si rimuovono generazioni precedenti o copie adottate (#9). La scrittura su disco avviene su un worker serializzato a 1 thread (con flush sincrono solo in `closeEvent`) per non bloccare mai la digitazione su `fsync()`.
3. **Coordinamento EOL/codec con `LatexEditor` e `AutoIndent`**: poiché `AutoIndent` e `toggleComment` inseriscono `'\n'` via `SCI_REPLACETARGET` (#8), l'editor lavora internamente in UTF-8 con EOL coerente (`eolMode` rispettato anche da `AutoIndent`/commenti, oppure normalizzato a `\n` per `LF/CRLF/CR` e riconvertito in fase di codifica da `DocumentController`; per `Mixed` si preservano i fine riga originali riga per riga).
4. **7 passi piccoli al posto di 3 blocchi**: permette di mantenere verdi tutte le 10 suite CTest ad ogni passo e di risolvere in sequenza stretta prima la perdita di dati (Passi 1–2), poi tutta la sicurezza compreso #22 (Passo 3), poi il resto (Passi 4–7).

### Invarianti esplicite
- **I1 (Identità scheda, #7)**: Salva, Chiudi, Rinomina e aggiornamento titolo risolvono `DocumentId` dal `QWidget*` della pagina (`m_tabs->widget(i)`), mai da un indice in vettore parallelo. Un salvataggio agisce solo sul documento mostrato in quella scheda.
- **I2 (Stato caricamento, #3)**: Finché `loadState != Ready`, l'editor è `readOnly` e `save()` è rifiutato; una lettura fallita produce `LoadFailed` con errore esplicito e mai un documento vuoto salvabile.
- **I3 (Precedenza bozza e non-collasso, #1, #10)**: Apertura disco e recupero bozza confluiscono in un'unica transazione; il callback di lettura disco non sovrascrive mai un documento con bozza recuperata (`hasRecoveredDraft`), ma ne popola solo `DiskVersion`. Due bozze distinte per lo stesso percorso generano due `DocumentRecord` distinti.
- **I4 (Fedeltà byte, #8)**: Un salvataggio senza cambio esplicito di formato preserva `encoding`, `hasBom` ed `eol`. Se i byte su disco non sono UTF-8 validi, il documento resta in sola lettura finché l'utente non sceglie una codifica senza perdita (es. Windows-1252) o la riapertura esplicita.
- **I5 (Conferma su percorso e byte esatti, #2, #11)**: Nessuna scrittura sovrascrive un file esistente senza conferma sul **percorso finale** (estensione inclusa) e sulla **`DiskVersion` esatta** (`size`, `mtimeNs`, `sha256`) mostrata all'utente; qualsiasi modifica concorrente su disco interrompe il commit e riapre il confronto.
- **I6 (Bozze bounded, atomiche e rinomina consistente, #9, #12, #13)**: Ogni buffer sporco è persistito entro `maxWait = 5 s` dalla prima modifica non salvata (oltre al debounce di `800 ms`). L'adozione rimuove l'originale solo se la nuova generazione è verificata. La rinomina aggiorna nello stesso passaggio percorso, watcher, bozza, sessione e LSP.
- **I7 (Fiducia canonica e isolamento, #4, #5, #6, #25)**: La fiducia è legata solo a `ProjectContext::canonicalRoot`. Prima del consenso nessun comando del repository (incluso `git`) può eseguire. Esempi, profili utente e prove senza nome non modificano né ereditano fiducia, interpreti o sessione di altri progetti.
- **I8 (Identità asincrona e isolamento istanze, #14, #18, #19, #20, #24)**: Ogni richiesta asincrona porta un token immutabile di contesto/documento/generazione; le risposte superate sono scartate senza effetti collaterali. La `workDir` LaTeX è privata per `instanceId`. Il salvataggio di un capitolo LaTeX passa sempre dal risolutore di documento principale.
- **I9 (Sicurezza argomenti e risorse, #15, #16, #17, #21, #22, #23)**: Git opera da `workTreeRoot` con `--literal-pathspecs`, `--` e destinazione di push risolta prima del dialogo; TeX riceve percorsi `./`-prefissati o assoluti; stdout/stderr LSP hanno tetti rigidi; la distruzione di una PTY non blocca mai indefinitamente la GUI.

---

## 3. Interfacce C++ concrete, durata degli oggetti, thread e flussi

### Tipi di identità e controllori
```cpp
using DocumentId = quint64; // > 0, monotono nel processo
using ProjectId  = quint64; // 0 = Scratch / file esterno; > 0 = progetto aperto

enum class TextEncoding { Utf8, Utf16LE, Utf16BE, Windows1252, Latin1 };
enum class EolStyle     { LF, CRLF, CR, Mixed };
enum class LoadState    { Unloaded, Loading, Ready, LoadFailed };
enum class TrustState   { Untrusted, TrustedSession, TrustedPersistent, IsolatedScratch, BuiltinSample };

struct DiskVersion {
    quint64 dev = 0, ino = 0;
    qint64 size = -1, mtimeNs = 0;
    QByteArray sha256;   // vuoto se file inesistente o non letto
    QByteArray rawBytes; // usato per il confronto esterno
    bool valid() const { return size >= 0 && !sha256.isEmpty(); }
    bool sameContentAndStat(const DiskVersion &o) const {
        return valid() && o.valid() && size == o.size && mtimeNs == o.mtimeNs && sha256 == o.sha256;
    }
};

struct DocumentRecord {
    DocumentId id = 0;
    ProjectId ownerProjectId = 0;
    QString canonicalPath;       // vuoto se foglio senza nome
    QString draftId;             // UUID stabile per la bozza
    QString originInstanceId;    // istanza di origine se recuperata
    QString languageId;
    QPointer<LatexEditor> editor;
    LoadState loadState = LoadState::Unloaded;
    quint64 loadGen = 0;
    quint64 editRev = 0;         // monotona sul documento
    TextEncoding encoding = TextEncoding::Utf8;
    bool hasBom = false;
    EolStyle eol = EolStyle::LF;
    bool decodeLossy = false;
    DiskVersion diskVersion;
    bool externalConflict = false;
    bool isPreview = false;
    bool hasRecoveredDraft = false;
    quint64 draftGen = 0;
    qint64 firstDirtyMs = 0;     // 0 se pulito rispetto all'ultima bozza salvata
    QString runTarget;
};

// Token immutabili per richieste asincrone
struct FileLoadToken  { DocumentId docId; quint64 loadGen; QString canonicalPath; };
struct CompileTarget  { ProjectId projectId; DocumentId rootDocId; QString projectDir; QString mainRelPath; };
struct GitRequestId   { ProjectId projectId; quint64 repoGen; QString workTreeRoot; quint64 seq; };
struct LspRequestId   { ProjectId projectId; DocumentId docId; quint64 docRev; int cursorBytePos; };
struct TreeScanToken  { ProjectId projectId; quint64 treeGen; QString dirPath; };

class DocumentController : public QObject {
    Q_OBJECT
public:
    explicit DocumentController(QString instanceId, QObject *parent = nullptr);
    ~DocumentController() override;

    DocumentId newUntitled(ProjectId owner, const QString &langId, bool insertTemplate);
    // Unica entry-point per apertura da disco + eventuali bozze recuperabili dello stesso percorso.
    DocumentId openFile(ProjectId owner, const QString &path, bool preview,
                        const QVector<RecoveredDraft> &matchingDrafts = {}, int line = 0, int col = 0);
    DocumentId openStandaloneDraft(ProjectId owner, const RecoveredDraft &draft, bool conflictCopy = false);

    DocumentRecord *record(DocumentId id);
    const DocumentRecord *record(DocumentId id) const;
    DocumentId idForWidget(const QWidget *w) const;
    DocumentId findByCanonicalPath(const QString &canonicalPath) const;
    QVector<DocumentId> documentsForProject(ProjectId projectId) const;

    // Salvataggio con controllo percorso finale e DiskVersion esatta.
    struct SaveResult { bool ok = false; bool needsConflictPrompt = false; bool needsEncodingChoice = false;
                        DiskVersion latestDisk; QString error; };
    SaveResult save(DocumentId id, const QString &explicitTargetPath = {},
                    std::optional<DiskVersion> confirmedDiskOverwrite = std::nullopt);
    bool reloadFromDisk(DocumentId id);
    bool reopenWithEncoding(DocumentId id, TextEncoding enc);
    void onPathRenamed(const QString &oldPath, const QString &newPath);
    void onPathDeleted(const QString &absPath);
    void closeDocument(DocumentId id, bool discardDraft);
    void flushDirtyDrafts(bool synchronous = false); // synchronous solo in closeEvent

signals:
    void documentCreated(DocumentId id, LatexEditor *editor);
    void documentReady(DocumentId id, int targetLine, int targetCol);
    void documentLoadFailed(DocumentId id, const QString &error);
    void documentDecodeIssue(DocumentId id, const QString &detail);
    void documentModifiedChanged(DocumentId id);
    void documentConflict(DocumentId id, const DiskVersion &diskVersion);
    void documentSaved(DocumentId id, const QString &canonicalPath);
    void documentRenamed(DocumentId id, const QString &oldPath, const QString &newPath);
    void documentClosed(DocumentId id, const QString &oldPath, ProjectId ownerProjectId);
};

struct ProjectIdentity {
    ProjectId id = 0; // 0 = Scratch / file esterno
    QString canonicalRoot;
    TrustState trust = TrustState::IsolatedScratch;
    bool isTrusted() const {
        return trust == TrustState::TrustedSession || trust == TrustState::TrustedPersistent;
    }
};

class ProjectContext : public QObject {
    Q_OBJECT
public:
    explicit ProjectContext(QString instanceId, QString windowId, QObject *parent = nullptr);

    ProjectId id() const;
    QString canonicalRoot() const;
    TrustState trustState() const;
    bool isTrusted() const; // true solo per TrustedSession / TrustedPersistent
    ProjectIdentity identity() const;
    static ProjectIdentity scratchIdentity(); // ProjectId=0, TrustState=IsolatedScratch
    static ProjectIdentity sampleIdentity(const QString &sampleDir); // ProjectId=0, BuiltinSample
    QString instanceId() const;
    QString windowId() const;

    void openProject(const QString &dirPath, bool cliTrusted);
    void closeProject();
    void grantTrust(bool persistent); // registra solo su canonicalRoot()

    QString rememberedLatexMain(const QString &chapterRel) const;
    void setRememberedLatexMain(const QString &chapterRel, const QString &mainRel);
    ProjectSessionState loadSession() const;
    void saveSession(const DocumentController &docs, int activeVisualIdx,
                     bool sidebarVisible, int viewMode, const QStringList &expandedFolders,
                     const QString &latexMainRel) const;
signals:
    void projectChanged(ProjectId newId, const QString &canonicalRoot);
    void trustChanged(ProjectId id, TrustState state);
};
```

**Estensioni sugli adattatori esistenti** (nessuna classe wrapper superflua):
- **Codec testo** (helper interno a `DocumentController`): decodifica UTF-8 stretta tramite `QStringDecoder(QStringDecoder::Utf8)` controllando `hasError()`; rilevamento BOM UTF-8/UTF-16LE/BE; supporto Windows-1252 con tabella statica di 32 voci (`0x80..0x9F`) sopra Latin-1 (zero dipendenza ICU).
- `PreviewController`: `setInstanceId(QString)` per `workDir = <cache>/lesto/work/<instanceId>/<projHash>/` (cache `.raw.fmt` condivisa solo via file temporaneo `<hash>.<pid>.<uuid>.tmp` + rename atomico); `setTarget(CompileTarget)` sostituisce `setProject`; operando TeX passato sempre come `./<mainRel>` se relativo (mai nudo, #22); `CompileResult` porta `CompileTarget` e `deliver()` confronta `(projectId, rootDocId, rev)` invece del solo `m_newestDelivered` globale.
- `GitClient`: `setContext(ProjectId, QString projectDir, bool trusted)` incrementa `repoGen`, svuota coda scritture e annulla richieste in volo; se `!trusted` non avvia mai `git`; se `trusted`, risolve una volta `workTreeRoot` (`git rev-parse --show-toplevel`) e lo usa come `cwd` (anche per letture di file non tracciati in `requestFileDiff`); tutte le operazioni passano `--literal-pathspecs` e `--` e taggano i segnali con `GitRequestId`. Aggiunge `resolvePushTarget(GitRequestId)` (interroga `branch.<cur>.pushRemote` / `remote.pushDefault` / `@{push}` + `git remote get-url <remote>`) e `pushResolved(GitRequestId, remote, localRef, remoteRef, setUpstream)` che esegue `git push [-u] -- <remote> refs/heads/<localRef>:refs/heads/<remoteRef>`.
- `LspClient` / `LspManager`: ogni richiesta porta `LspRequestId`; stderr drenato in ring buffer da 64 KiB; stdout con tetto header 16 KiB, `Content-Length` ≤ 16 MiB verificato con `toInt(&ok)`, chiusura server con diagnostica su framing invalido.
- `FileExplorer`: `refresh()` e `onItemExpanded()` avviano una scansione su worker pool a 1 thread con `TreeScanToken`; il thread GUI inserisce i risultati in blocchi da ≤ 100 righe solo se `token.treeGen == m_treeGen`.
- `PtyProcess`: pipe `FD_CLOEXEC` post-`setsid` per confermare il PGID (o invio combinato `kill(-pgid, SIGKILL)` + `kill(leaderPid, SIGKILL)` — mai `setpgid` dal padre prima di `setsid`, che fallirebbe con `EPERM`), chiusura `masterFd` **prima** dell'attesa, reap limitato (≤ 50 ms) con thread reaper distaccato di ripiego.

### Durata degli oggetti e modello di threading
| Thread / Processo | Oggetti attivi | Regole di durata e comunicazione |
|---|---|---|
| Thread GUI (Qt) | `MainWindow`, `ProjectContext`, `DocumentController`, widget (`QTabWidget`, `LatexEditor`, pannelli), coordinatori (`PreviewController`, `GitClient`, `LspManager`, `RunController`, `FileExplorer`, `PdfView`). | `MainWindow` possiede `ProjectContext` e `DocumentController` (`QObject` parent). `QTabWidget` possiede i widget `LatexEditor`; `DocumentController` li traccia via `QPointer` + `idForWidget()` e ne gestisce la distruzione ordinata in `closeDocument`. Nessun I/O bloccante o `waitFor*` in GUI. |
| Worker File I/O (`QThreadPool`, max 2) + `DraftIoWorker` (max 1) | Letture file, rilevamento codec/BOM/EOL/`LanguageDetector`, SHA-256; scritture bozze serializzate. | Lavorano solo su copie per valore (`FileLoadToken`, `RecoveredDraft`). Risultati consegnati via `QFutureWatcher` su GUI e applicati solo se `loadGen` coincide. |
| Worker LaTeX (`PreviewController::m_pool`, max 1) | `ProjectMirror::sync`, validazione `.fls`, parsing log, spostamento PDF. | `QThreadPool::waitForDone()` solo in distruzione dopo abort processo. |
| Thread PDF (`PdfView::m_thread`, dedicato) | `PdfRenderWorker` (`QPdfDocument` + rendering). | Chiuso ordinatamente in `~PdfView()`; risultati filtrati per `PdfDocKey{projectId, rootDocId, rev}` + generazione. |
| Worker `FileExplorer` (`QThreadPool`, max 1) | Scansione directory, compattazione fino a 8 livelli, `QCollator` naturale. | Risultati consegnati via `QMetaObject::invokeMethod(..., Qt::QueuedConnection)` e scartati se `treeGen` è scaduta. |
| Processi figli (`QProcess` / `PtyProcess`) | `git`, `pdflatex`/`latexmk`/`synctex`, `rg`, LSP, `cmake`, programmi `F5`, shell. | Terminati asincronamente su cambio progetto o chiusura; `PtyProcess` non blocca mai in `waitpid` sul distruttore. |

### Flussi operativi
1. **Apertura (con eventuale recupero bozza)** — `openFile(owner, path, preview, drafts)`: normalizza `canonicalPath`; se già aperto, attiva la scheda. Altrimenti crea `DocumentRecord` (`Loading`, `++loadGen`, `editor->setReadOnly(true)`). Se `drafts` contiene bozze per quel percorso, adotta la prima atomicamente (`SessionManager::adoptDraft`): se l'adozione riesce, popola subito l'editor con la bozza (`hasRecoveredDraft = true`, `setModified(true)`, `LoadState::Ready`, sbloccato) e apre ogni bozza aggiuntiva dello stesso file come scheda distinta di recupero (#10). Il worker disco esegue comunque la lettura asincrona: al ritorno (se `loadGen` coincide) salva sempre `DiskVersion`. Se `hasRecoveredDraft` è vero, **non tocca il testo dell'editor** (#1) ma confronta `DiskVersion.sha256` con `draft.baseDiskSha256` (mostrando banner di conflitto se il disco è cambiato dopo il crash). Se non c'è bozza: se `!ok` → `LoadFailed` (resta `readOnly`, #3); se `decodeLossy` → resta `readOnly` con banner di scelta codifica (#8); altrimenti carica il testo, applica `eolMode` e `IndentStyle`, passa a `Ready`, avvia `watchFile`, risolve LaTeX/LSP (solo se `owner` è attendibile).
2. **Salvataggio (`Salva` / `Salva con nome` / conflitto esterno)** — Risolve `docId = idForWidget(m_tabs->widget(visualIdx))` (#7). Rifiuta se `loadState != Ready || decodeLossy` (#3, #8). Se `saveAs` o `canonicalPath.isEmpty()`, `QFileDialog` usa `setDefaultSuffix` sul profilo e, se il percorso finale viene modificato dopo il dialogo ed esiste già, richiede conferma esplicita su quel percorso (#2). Prima di scrivere su un file esistente rilegge `DiskVersion` corrente: se diversa da `doc.diskVersion` e diversa dall'eventuale `confirmedDiskOverwrite`, interrompe e apre il confronto mostrando `latestDisk` (#11). Codifica il testo con `(encoding, hasBom, eol)` verificando l'assenza di perdita di caratteri; `unwatchFile` → `QSaveFile` atomico → aggiorna `diskVersion` dai byte scritti + `stat` → `setModified(false)` → rimuove la bozza → `watchFile`. Notifica post-salvataggio: per LaTeX chiama `configureLatexProjectForDoc(docId)` (conserva la radice scelta, #20) + `m_preview->notifySaved()`; se progetto attendibile, `LspClient::didSave` e `GitClient::scheduleRefresh()`.
3. **Recupero dopo crash** — All'avvio (`main.cpp` con file, cartella o nessun argomento), `SessionManager::loadRecoverableDrafts(instanceId, filter)` viene interrogato **prima** di aprire le schede, raggruppando le bozze per `canonicalPath` (e distinguendo quelle senza nome). `openFolder()` e `openFile()` passano le bozze corrispondenti alla stessa chiamata `DocumentController::openFile(...)` (eliminando la gara di #1). `adoptDraft()` scrive la nuova generazione `<draftId>.g<N>.{content,meta.json}`, verifica dimensione e SHA-256, e cancella la vecchia copia **solo se ritorna `true`** (#9). Durante la modifica, `m_debounceTimer` (800 ms) e `m_maxWaitTimer` (5 s dalla prima modifica non persistita) garantiscono che nessuna digitazione continua superi 5 s senza bozza (#12).
4. **Cambio progetto e contesti isolati** — Aprire l'esempio LaTeX o un profilo JSON utente apre in `ProjectId{0}` (`BuiltinSample` / `Scratch`) senza toccare il `ProjectContext` attivo (#5). Quando l'utente apre una nuova cartella B nella stessa finestra: (a) salva la sessione di A includendo **solo** i documenti con `ownerProjectId == A`; (b) chiede all'utente se salvare/chiudere i documenti modificati di A (chiudendo le schede di A, o tenendole solo se esplicitamente marcate `ownerProjectId = A` e mai associate a B, #25); (c) annulla e incrementa le generazioni di `GitClient` (azzerando `pendingCommit`, #14), `PreviewController` (#19), `LspManager`, `RunController`, `SearchPanel`, `FileExplorer`; (d) istanzia il nuovo `ProjectContext(B)` su `canonicalRoot(B)`, carica profili `.lesto/languages` solo se attendibile, ripristina sessione e bozze di B in modo unificato.
5. **Chiusura (`closeEvent`)** — Itera tutti i `DocumentRecord` modificati (via `DocumentController`) chiedendo Salva / Scarta / Annulla; se l'utente annulla interrompe la chiusura. Salva la sessione del progetto attivo (filtrata per `ownerProjectId`), esegue `flushDirtyDrafts(true)` per eventuali bozze non scartate, rimuove **solo** le bozze dei documenti salvati o esplicitamente scartati da questa finestra (#10), deregistra `instanceId`. Chiude asincronamente LSP/Git/Preview e termina le PTY con `kill(-pgid)` + `kill(leaderPid)` + chiusura `masterFd` + reap limitato (#21).

---

## 4. Modello di fiducia (incluso Git)

Principio (`Lesto.md` §7): ogni cartella aperta senza flag `--trust` parte in stato **`Untrusted` (sola modifica)**. Il consenso si applica **esclusivamente alla `canonicalRoot`** (risolvendo symlink) e non si propaga a cartelle diverse, esempi o prove isolate.

| Operazione / Sottosistema | Prima del consenso (`Untrusted`) | Dopo il consenso (`Trusted*`) |
|---|---|---|
| Lettura file, evidenziazione, `AutoIndent`, completamento locale, `.editorconfig`/shebang/modeline (solo testo) | **Consentito** (solo parsing in memoria, limiti dimensione). | Consentito. |
| Albero file (`FileExplorer`), `Ctrl+P`, `Ctrl+Shift+F` | **Consentito**: `readdir`/`lstat` su worker o `rg --no-config` con `RIPGREP_CONFIG_PATH` rimosso (non esegue file del repo). | Consentito. |
| Salvataggio, rinomina, bozze, sessione | **Consentito** (azioni esplicite dell'utente). | Consentito. |
| Prove senza nome (`Ctrl+N`, `Nuova prova in…`) | **Consentito solo in `ScratchContext`**: `projectDir = ""`, profili integrati/utente `~/.config/Lesto`, interprete di sistema o configurato dall'utente; **vietati** `.venv`, `.lesto/languages`, `CMakeLists.txt`, `Cargo.toml` del progetto (#6). | Consentito (in `ScratchContext` o progetto se salvato). |
| Esempio LaTeX integrato (`BuiltinSample`) | **Consentito in contesto isolato**: compila solo la copia in `AppDataLocation/esempio`, non abilita mai `m_projectDir` (#5). | Idem (sempre isolato). |
| **Git sul progetto** | **VIETATO qualsiasi avvio di `git`** (#4). Solo controllo passivo di esistenza di `.git` via `QFileInfo` per mostrare nel pannello *"Repository rilevato — abilita il progetto per usare Git"*. | Consentito con blindatura residua sotto. |
| `git clone` (avviato dall'utente senza progetto) | **Consentito su azione esplicita** con `git -c core.hooksPath=/dev/null -c protocol.ext.allow=never clone -- <url> <dest>`; la cartella clonata si apre **sempre `Untrusted`**. | Idem. |
| Compilazione LaTeX (`pdflatex`/`xelatex`/`lualatex`/`latexmk`), SyncTeX | **VIETATO** (`PreviewController` disabilitato, nessun `-ini`). | Consentito con `-no-shell-escape`, `-norc`, sorgente sempre `./`-prefissato o assoluto (#22). |
| Build, `F5` su file del progetto, `cmake -S`, profili `<proj>/.lesto/languages/*.json` | **VIETATO** (CMake esegue script arbitrari; `.lesto/languages` definisce comandi `run`/LSP). | Consentito (`F5` chiede comunque conferma se ancora `Untrusted`). |
| Server LSP (`clangd`, `rust-analyzer`, `gopls`, `pyright`, `texlab`) | **VIETATO** (`rust-analyzer` lancia `cargo`/proc-macro; `pyright` usa `.venv`; tutti leggono config del repo). | Consentito su richiesta. |
| Terminale (`Ctrl+J` / `Apri terminale qui`) | Avviato **solo** su richiesta esplicita utente: shell dell'utente in `cwd = canonicalRoot` senza attivare `.venv` o script del repo, con avviso discreto. | Idem. |

### Copertura specifica dei vettori di esecuzione Git
Un repository non attendibile può eseguire codice arbitrario tramite `.git/config`, `.gitattributes` e `.git/hooks` anche durante comandi apparentemente di sola lettura:
- **`core.fsmonitor`**: invocato già da `git status`, `git diff`, `git add` (riprodotto dal vivo in `r3.sh`).
- **Hook (`.git/hooks/*`, `core.hooksPath`)**: invocati da `commit`, `checkout`, `merge`, `push`, `post-checkout` (anche su `clone`).
- **Filtri (`filter.<name>.clean`, `.smudge`, `.process`)**: invocati da `status`, `diff`, `add`, `checkout` su file abbinati in `.gitattributes`.
- **Diff esterni e `textconv` (`diff.external`, `diff.<d>.command`, `diff.<d>.textconv`, `diff.guitool`)**: invocati da `git diff` al clic su un file.
- **Altri vettori di config**: `core.sshCommand`, `core.askPass`, `credential.helper`, `core.pager`, `core.editor`, `merge.<d>.driver`, `remote.<r>.uploadpack`/`receivepack`, `core.alternateRefsCommand`, `include.path` (può includere file tracciati nel repo).

**Politica adottata**: (1) **prima del consenso, zero processi `git`** sul repository (nessun tentativo fragile di blacklistare chiavi una per una); (2) **dopo il consenso**, difesa in profondità su tutte le invocazioni di Lesto: `GIT_TERMINAL_PROMPT=0`, `-c core.pager=cat`, `--literal-pathspecs`, `--` prima di percorsi/branch/url (#17, #22), `cwd = workTreeRoot` (#16), e sui diff del pannello sempre `--no-ext-diff --no-textconv` così il clic su un file non lancia mai script esterni inattesi.

---

## 5. Piano di migrazione in 7 passi piccoli

Regola di gate per **ogni singolo passo**: compila con `-Wall -Wextra`, supera `ctest --output-on-failure` (tutte le 10 suite esistenti senza regressioni) e aggiunge i test di regressione elencati. Priorità stretta: **perdita di dati (1–2) → sicurezza (3) → correttezza asincrona e stabilità (4–6) → snellimento `MainWindow` (7)**.

| Passo | Scope e moduli | Chiude | Test che lo dimostrano (in `regression_tests`) |
|---|---|---|---|
| **1 · Nucleo `DocumentController`** | Nuovi `src/DocumentController.{h,cpp}`; `LatexEditor` + `AutoIndent` rispettano `EolStyle` e `readOnly` durante `Loading/LoadFailed/decodeLossy`; `MainWindow` risolve le schede da `idForWidget(m_tabs->widget(i))` (mantenendo `tabAt(i)` compatibile coi test). | **#1, #2, #3, #7, #8, #11** | `doc1_namedFileRecoverySurvivesAsyncLoad`, `doc2_saveAsAppendedExtensionConfirmsOverwrite`, `doc3_unreadableFileStaysReadOnlyUnsavable`, `doc7_dragReorderTabsSavesAndClosesDisplayedDoc`, `doc8_preservesEncodingBomAndCrlf`, `doc11_externalConflictRejectsStaleOverwrite`. |
| **2 · Bozze atomiche, bounded e rinomina** | `SessionManager`: bozze a generazione con SHA-256 e `bool` su `saveDraft`/`adoptDraft`; `DocumentController`: doppio timer `800 ms` + `maxWait 5 s`, recupero multi-bozza su schede distinte, rinomina che aggiorna bozza + sessione + LSP. | **#9, #10, #12, #13** | `draft9_failedAdoptionKeepsOriginal`, `draft10_twoDraftsSameFileOpenDistinctTabs`, `draft12_continuousTypingPersistsWithinMaxWait`, `draft13_renameUpdatesDraftMetadataAndLsp`. |
| **3 · `ProjectContext`, fiducia e argomenti sicuri** | Nuovi `src/ProjectContext.{h,cpp}` (`canonicalRoot`, `TrustState`, `ScratchContext`); `GitClient` bloccato se `!trusted` + `clone --` sicuro; `PreviewController` prefissa `./` su `m_mainRel`; `RunController` isola le prove senza nome; sessioni per `(canonicalRoot, windowId)`. | **#4, #5, #6, #22, #25** | `sec4_untrustedRepoNeverExecutesGitFsmonitor`, `sec5_sampleAndJsonProfileDoNotTrustCurrentProject`, `sec6_scratchPythonIgnoresUntrustedProjectVenv`, `sec22_leadingDashLatexAndGitCloneSafe` (incluso `-pdflatex=... #.tex`), `ctx25_projectSwitchIsolatesTabsDraftsAndSessions`. |
| **4 · Git asincrono con identità e `workTreeRoot`** | `GitClient` + `GitPanel`: `GitRequestId`, `rev-parse --show-toplevel`, `--literal-pathspecs`, `--no-ext-diff --no-textconv`, `resolvePushTarget()` prima del dialogo + `pushResolved`, annullamento `pendingCommit` al cambio contesto. | **#14, #15, #16, #17** | `git14_commitPendingCancelledOnRepoSwitch`, `git15_publishUsesResolvedPushRemoteAndRef`, `git16_subdirProjectStagesCorrectRepoRootPath`, `git17_literalPathspecsSingleFileOnly`. |
| **5 · LaTeX con identità e `workDir` per istanza** | `PreviewController`: `workDir` per `instanceId`, pubblicazione atomica `.raw.fmt` con suffisso univoco, `CompileTarget` e consegna per `(projectId, rootDocId, rev)`; `PdfView`: `PdfDocKey`; `saveTab` e `setActiveTabLanguage` passano da `configureLatexProjectForDoc`. | **#18, #19, #20** | `latex18_twoInstancesIsolatedWorkdirs`, `latex19_switchToLowerRevDocDoesNotSuppressPreview`, `latex20_saveChapterPreservesMainDocument`. |
| **6 · Sottoprocessi e UI non bloccante** | `PtyProcess`: sync post-`setsid` / doppio `kill(-pgid, leaderPid)`, chiusura `masterFd` prima dell'attesa, reap limitato + reaper di ripiego; `LspClient`: stderr ring buffer 64 KiB, tetti framing stdout + `LspRequestId`; `FileExplorer`: scansione/compattazione/ordinamento su worker con `TreeScanToken`. | **#21, #23, #24** | `pty21_immediateDestroyDoesNotHangGui`, `lsp23_verboseStderrAndInvalidHeaderBounded`, `explorer24_largeTreeRefreshNonBlocking`. |
| **7 · Consolidamento `MainWindow`** | Rimozione definitiva di `m_tabList`, `m_projectDir`, `m_trusted`, `m_latexGlobalRev` e logica I/O residua; `Chiudi cartella` resetta `ProjectContext` e tutti i pannelli. `MainWindow` resta sola composizione, banner, dialoghi e wiring segnali→slot (~800–1.000 righe). | Debito residuo | Tutte le 10 suite CTest, `bench_suite` (conferma 8/8 soglie p95 e PSS ≤ 180 MiB) e riesecuzione live di `r1..r5.sh` e `q1..q3.sh` (tutti verdi). |

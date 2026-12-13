# QUEUE.md — dispatch orchestration 2026-12-08 ~17:25 UTC+1

Run Orca : `run_c53f90717c25`. Base : `fix/cuda-build-cxx20` (`607c9d9e`).

## Élément déclencheur (trouvé à la reprise, avant dispatch)
- `ai.exe` (PID 12136, démarré 17:22:04, binaire linké 17:18:48) tourne encore au dispatch.
- `sunone-smoke/ai_run3.err` (17:22:06) : 3 lignes `interop init` puis
  `[DDA] cudaGraphicsMapResources failed: an illegal memory access was encountered`
  ~2 s après start, SANS ligne `[TensorRT] Building engine` (= inférence active,
  moteur caché). Premier repro du bug en interaction inférence-capture malgré
  ThreadLocal + NonBlocking. HYPOTHÈSE : ces fixes ne corrigent pas la faute.

## Workers
| ID | Dispatch | Tâche | Worktree | Branche |
|---|---|---|---|---|
| W1 reviewer PR #6 | `ctx_4191bd2e7ce3` / `task_175209078884` | revue indépendante diff `main...fix/cuda-build-cxx20`, verdict + findings fichier:ligne | principal (lecture seule stricte, zéro écriture) | aucune |
| W2 dda-verify | `ctx_f987d6bb3fa5` / `task_7a3f2dec4c37` | classer cause DDA (PROUVÉE ou BLOCKED) ; fix-forward 1 ronde si prouvé | `C:/Users/humax/orca/workspaces/sunone/dda-verify` (keptOpen) | `test/dda-verify` depuis `fix/cuda-build-cxx20`, puis `fix/dda-map-fault` si fix |

Écart documenté : worktrees Orca-managés au lieu de `sunone-wt/<slug>` (mécanique Orca
`new-child` ; mêmes garanties : hors git principal, scopes disjoints). Specs :
`C:\Users\humax\AppData\Local\Temp\opencode\orca-dispatch\w{1,2}-*.md`.

## Règles rappelées aux workers
- PID 12136 : interdiction de kill sans approbation coordinateur (via `ask`).
- Pas de rebuild pendant un run (`tasklist` d'abord). Runs bornés + taskkill.
- Nouveaux logs uniquement, jamais écraser `ai_run*.log|err`.
- VsDevCmd seul pour build, PATH CUDA pour ctest. Pas de push/merge/rebase.
- 2 tours de correction max, puis BLOCKED + escalade.

## En attente
`worker_done` W1 + W2 (Orca réveille). Ensuite : vérification preuves, REPORT.md, rapport superviseur.

## 2026-12-08 ~17:35 — décisions superviseur (répercutées à W2 par mail `msg_2be7ae443110`)
- W1 verdict ACCEPTÉ : ACCEPTABLE-AVEC-REMARQUES, 0 bloquant, 9 mineurs.
- F1 ACCEPTÉE : probe sticky `cudaGetLastError` avant Map invalide (per-host-thread + clear) ;
  W2 ne doit pas s'en servir comme preuve ; alternative = erreurs sur thread inférence lui-même.
- F2 TRANCHÉE (doc CUDA 13.5 `cudaThreadExchangeStreamCaptureMode`) : Global prohibe les appels
  unsafe des AUTRES threads pendant la fenêtre ; ThreadLocal les ignore (fix correct).
  NonBlocking reste pertinent (`cudaStreamIsCapturing`). Les deux fixes restent ; seulement
  commentaire/justification à corriger si inexact, aucun revert sans preuve mesurée.
- F3 (todo.md §P0 `cudaMemcpy2DFromArrayAsync`+ping-pong [x] vs voie supprimée ; `9/9` non
  vérifiable par W1) : traité à l'intégration (REPORT + todo.md, superviseur).
- F4-F9 mineurs : une ronde max si W2 touche ces fichiers, sinon listés comme reste.
- FEU VERT W2 phase 2 : aucun run superviseur en cours ; `tasklist` de contrôle quand même ;
  moteur caché -> run décisif ≥10 min avec inférence+graphs immédiats, 0 `[DDA] .* failed` exigé ;
  binaire = `607c9d9e`, rebuild vérifié. Rappels inchangés (bornes, logs neufs, pas de merge/push, 2 tours max).

## 2026-12-08 ~17:45 — W-fix dispatché
- W2 validé par superviseur (cause = géométrie buffers preprocess). Contrainte modules/ gitignorés
  actée : workers ne compilent jamais (éditent+committent, superviseur build+ctest, vérif par exécution).
- W-fix : dispatch `ctx_18ebe9b908df` / `task_24b913b7c0f6`, worktree
  `C:/Users/humax/orca/workspaces/sunone/dda-preprocess-geom` (keptOpen),
  branche `fix/dda-preprocess-geom` depuis `fix/cuda-build-cxx20`.
  Scope strict : trt_detector.cpp (a,b,f), postprocess_golden_tests.cpp (c commentaires),
  CMakeLists.txt (d), node_config_bridge_tests.cpp (e) ; cuda_preprocess.cu + node_config_bridge.cpp
  + todo.md en lecture seule ; F9 WONTFIX, F3/F6 réservés superviseur. Vérif sans build
  (`git diff --check` = 0 + relecture croisée). Spec :
  `C:\Users\humax\AppData\Local\Temp\opencode\orca-dispatch\wfix-preprocess-geom.md`.

## 2026-12-08 ~18:00 — revue indépendante W-fix (moi, relecture) : OK, demande de merge
- Commit `15abf108` sur `fix/dda-preprocess-geom`, parent `607c9d9e`. Diff = 4 fichiers
  exactement (tous autorisés) : CMakeLists.txt, trt_detector.cpp,
  node_config_bridge_tests.cpp, postprocess_golden_tests.cpp. `git diff --check` = 0 (vide).
  cuda_preprocess.cu, node_config_bridge.cpp, todo.md : intouchés (vérifié au diff).
- a : garde + ré-alignement placés après `if (c != 3) return;`, texte exact spec.
  `gpuLetterboxTmp`/`gpuFrameBuffer` auto-dimensionnés par `resize`/`cvtColor` (trt:889,860-865),
  chemin CPU prouvé cohérent par construction (init 495-496, même shape contexte, un seul
  setInputShape en 411) — pas de modif requise, statué avec preuve.
- b : commentaire réécrit conforme doc CUDA 13.5 (Global interdit, ThreadLocal ignore) + citation.
- c : commentaires -> "naive reference" ; résiduels assumés : identifiant `testGoldenAgainstOpenCv`
  (renommer = code, hors spec "commentaires uniquement") + message d'assert l.150 (string runtime).
- d : dups `_SILENCE_CXX20_*` du bloc `ai` supprimés, global couvre tout ; commentaire corrigé.
- e : `aimbot::fsUtf8(path)` signature OK (`sunone_aimbot_2/include/fs_utf8.h`), include dir
  `"${SRC_DIR}/include"` sur la cible tests l.677 ; `.filename().string()` l.122 hors scope (ASCII interne).
- f : throw ctor exact ; seul appelant = instance globale `sunone_aimbot_2.cpp:58` -> échec création
  = terminate au static-init (reste connu, accepté : sans stream pas d'inférence de toute façon).
- Non vérifié (impossible ici, pas de modules) : compilation, ctest, runtime du garde/throw.
- DEMANDE FORMELLE DE MERGE `fix/dda-preprocess-geom` (gate : en attente feu vert superviseur,
  merge+push par l'utilisateur).

## 2026-12-08 ~18:10 — prise de relais orchestrateur + pannes d'infrastructure
- Coordinateur précédent `ctx_02e8140e3ce0` MORT ("This model is not available in your country").
- W1 re-revue `ctx_ec0e4140954d` MORT, même erreur -> `worker-stop` (confirmé `stopped`,
  terminal `released`), tâche `task_2afd878aa8f5` passée `blocked`.
- Re-dispatch re-revue indépendante du delta `607c9d9e..15abf108` : **`ctx_2182ac86cd3c` /
  `task_51a16891d93b`**, agent `opencode`, modèle `opencode/deepseek-v4.1-flash` (vérifié sur ce
  poste), worktree principal en lecture seule stricte. Spec :
  `C:\Users\humax\AppData\Local\Temp\opencode\orca-dispatch\w1-review2b.md`.
- W2 `ctx_9d6ca2f9c9ea` n'a PAS besoin de re-dispatch : il était vivant et a rendu son rapport.
- Worker tiers `ctx_b550e38adcad` (titre « Tu es REVIEWER INDÉPENDANT … ») visible dans le
  workspace mais rattaché à un autre Run (`brief` -> `forbidden: does not belong to this caller
  or Run`). Non touché, non compté dans mes preuves.

## 2026-12-08 ~18:13 — W2 rerun décisif : ÉCHEC MESURÉ (BLOCKED)
- Rapport : `C:/Users/humax/orca/workspaces/sunone/dda-verify/docs/dda-verify-report-phase2.md`
  (worktree dda-verify, hors dépôt principal). `worker_done` reçu : `msg_7afd244f059b`.
- Binaire testé vérifié indépendamment par moi : `build\cuda\Release\ai.exe`, link
  `2026-12-08 17:49:00` (> commit `15abf108` 17:45:35), SHA256
  `0828DAFE6B972B5E23913A1F5272DF10202B574A8D8A3422097E833913880C6A` — identique au hash du
  rapport. Engine `4d85f469…` SHA256 `9D78A8F1…`.
- Run6 (17:50:53→18:01:00) et run7 (18:02:46→18:12:47) : `ai_run6.err` / `ai_run7.err` = 411 o
  chacun, 3× `interop init` + **1** `cudaGraphicsMapResources failed`, **0** sticky, **0** autre
  `[DDA] .* failed`. Critère « 0 erreur sur 10 min » = **ÉCHEC**, 2 runs concordants.
- Faute localisée : `CUDA_LAUNCH_BLOCKING=1` -> `[Detector] preprocess kernel launch error: an
  illegal memory access was encountered` (ai_run6_blocking.err) ; `compute-sanitizer` sur le
  binaire fixé -> `ERROR SUMMARY: 6939 errors`, **toutes** `hwc_to_chw_norm_kernel` (ai_run6_san.log).
- Donc : le fix `15abf108` **ne corrige pas** la géométrie effective ; la garde `throw` ne lève
  pas. Cause exacte non tranchée (métadonnées 640 vs allocation/pitch 320, ou buffer secondaire).
- Verdict DDA : **FAIL / BLOCKED** — fix non vérifié. Gate PR #6 = ROUGE.

## 2026-12-08 ~18:15 — conversations annexes
- Mail de prise de relais envoyé à W2 (`msg_170cc0dfd2e1`, type `status`) : arrivé après son
  rapport, non délivré (`msg_followup_14939bccc1bf`), sans effet. Aucun run relancé.
- W2 n'a pas été relancé : son rapport était complet ; options de suite dans son §Options.

## 2026-12-08 ~18:20 — consigne superviseur : un seul reviewer
- Message superviseur `msg_3d9c664ca424` : la re-revue `607c9d9e..15abf108` est prise en charge
  par lui via **`ctx_b550e38adcad`** (agent `opencode`, modèle `opencode/deepseek-v4.1-flash`,
  lecture seule, worktree principal). Ne pas dupliquer.
- Mon re-dispatch `ctx_2182ac86cd3c` / `task_51a16891d93b` (lancé à 18:15, avant réception de la
  consigne) a été **stoppé** (`worker-stop` -> `stopped`, terminal fermé) ; son rapport partiel
  n'est PAS utilisé comme verdict. Réponse envoyée : `msg_4116e88b0b52`.
- Verdict de revue attendu = celui de `ctx_b550e38adcad` (transmis par le superviseur ou reçu
  directement). Source unique : pas de second reviewer lancé.

## 2026-12-08 ~18:30 — diagnostic corrigé superviseur + W-fix2 dispatché
- Message superviseur `msg_2bc12a991e1e` : correction du diagnostic W2 phase 2. La faute n'est
  pas « moteur 640 vs buffer 320 lignes » mais **width passé au noyau > largeur réelle de la
  ligne du buffer** (`thread (0,15,0)` block `(34,19,0)` -> x=544 y=319 ; allocation 1 310 720 o
  = 320 lignes × 4096 o = step 1024 floats ; grid.y=20 -> height=320 ; offset fautif
  319*4096+544*12 = 2 441 o après la fin). L'incohérence est entre `gpuFloatBuffer.cols/step`
  et le `w` passé au noyau, pas entre les dims du contexte et celles des buffers.
- Worktree neuf : `C:/Users/humax/orca/workspaces/sunone/dda-preprocess-geom2` (id Orca
  `c53442ba-9489-4662-865b-93cc464c47a2`), branche **`fix/dda-preprocess-geom2`** depuis
  `fix/cuda-build-cxx20` @ `15abf108`, `--setup skip` (ne compile pas : modules gitignorés).
- W-fix2 : **`ctx_448bccbf0426` / `task_ce316d41f23b`**, agent `opencode`, modèle
  `opencode/deepseek-v4.1-flash`, `--keep-open`. Spec :
  `C:\Users\humax\AppData\Local\Temp\opencode\orca-dispatch\wfix2-preprocess-geom2.md`.
  Contenu : (1) instrumentation unique par process derrière `config.verbose` (w,h, rows/cols/step
  des 3 buffers, frame, newW/newH, isContinuous) ; (2) garde structurelle `cols==w && rows==h &&
  step>=w*3*sizeof(float) && isContinuous()` puis passage de `gpuFloatBuffer.cols/rows` au noyau ;
  (3) traque de la cause du step 4096 ; zéro affaiblissement de test ; scope
  `trt_detector.cpp` (+`.h`), `cuda_preprocess.cu` seulement si assert/paramètre manquant.
- Suite : superviseur builde + ctest 9/9 dans le worktree principal, puis W2 rerun 10 min +
  sanitizer ; si sanitizer > 0 erreur -> plan B (noyau avec la géométrie du buffer + remontée de
  l'écart).

## 2026-12-08 ~18:45 — verdict de revue `ctx_b550e38adcad` : À CORRIGER (cause racine trouvée)
Source : transmission superviseur `msg_e3d6f4875676` (rapport du reviewer non lu directement par
moi ; HYPOTHÈSE aucune : les éléments ci-dessous sont cités du message, pas réinterprétés).
- Verdict reviewer : **À CORRIGER**, 2 findings bloquants/majeurs sur le preprocess.
- Cause racine (remplace la lecture « géométrie du contexte ») :
  `bgrFrame.copyTo(gpuResizedBuffer, cvStream)` dans la branche `newW==w && newH==h` —
  `cv::cuda::GpuMat::copyTo` fait `_dst.create(src.size(), src.type())`
  (opencv `gpu_mat.cu:282-291`) donc **réalloue `gpuResizedBuffer` à la taille de la source
  (320)** et annule le realign de `trt_detector.cpp:852` ; `convertTo` propage à
  `gpuFloatBuffer` et le noyau part en 640 -> OOB. La garde `852-854` est placée **avant** la
  copie, donc aveugle. Même cause sur le chemin CPU `819-823`.
- Recommandation reviewer : ne pas jeter depuis le ctor (instance globale
  `sunone_aimbot_2.cpp:58`, static-init -> `terminate`) mais depuis `initialize`/`preProcess`.
- Fix imposé à W-fix2 via `msg_c934ad9c22c2` (superviseur, non dupliqué par moi) :
  `copyTo` vers ROI explicite `gpuResizedBuffer(cv::Rect(0,0,newW,newH))` ; garde déplacée JUSTE
  AVANT le noyau (`cols==w`, `rows==h`, `step >= w*3*sizeof(float)`, `isContinuous`, `throw`
  avec valeurs) ; noyau lancé sur `gpuFloatBuffer.cols/rows` ; ctor sans throw ; même traitement
  CPU ; retrait de la dernière mention NMSBoxes l.150 du golden.
- Coordination de scope faite par moi (`msg_3934452c2324`, type `handoff`) : mon brief interdisait
  `tests/**`, j'autorise explicitement `tests/unit/postprocess_golden_tests.cpp` en
  commentaire seul (l.150) et je fixe la priorité « message superviseur > mon brief » pour éviter
  un worker bloqué ou une application partielle.
- W-fix2 (`ctx_448bccbf0426`) était déjà en cours d'édition sur la garde + instrumentation
  (lecture du code en cours, `git` propre) ; aucun re-dispatch.

## 2026-12-08 ~18:55 — W-fix2 commit `85a0b82d` : 3 points sur 7, ronde 2 ouverte
- Commit : `85a0b82d` « fix(preprocess,trt): bound hwc_to_chw geometry and log buffer layout »,
  1 fichier (`sunone_aimbot_2/detector/trt_detector.cpp`), +53/-2, base `15abf108`, branche
  `fix/dda-preprocess-geom2` (worktree `C:/Users/humax/orca/workspaces/sunone/dda-preprocess-geom2`).
  Vérifié par moi sur `git show 85a0b82d` et `git status --porcelain` (propre).
- Fait : (i) log one-shot `config.verbose` (w/h moteur, frame, newW/newH, rows/cols/step des 3
  buffers, isContinuous) ; (ii) garde après `convertTo` (`cols==w`, `rows==h`,
  `step>=w*3*sizeof(float)`, `isContinuous`) qui jette avec les valeurs mesurées ; (iii) noyau
  lancé sur `gpuFloatBuffer.cols/rows`.
- Manquant : copie vers ROI explicite (cause racine), chemin CPU 807-823, ctor sans throw,
  golden l.150. En l'état le binaire jetterait à chaque frame **sans** corriger la géométrie.
- Décision : **ne pas builder `85a0b82d`** ; ronde 2 (2/2) envoyée au même worker gardé ouvert
  (`msg_d325e747a05e`, type `handoff`, pas de re-dispatch) : 4 points restants avec code exact,
  nouveau commit au-dessus de `85a0b82d`, pas d'amend/rebase/push, `git diff --check` + `git show
  --check` exigés.
- Signalement superviseur : `msg_d396062e5804` (ne pas builder ; prochain commit signalé).
- Réserve consignée : W-fix2 conteste la lecture sanitizer (un écart de `cols` ne survivrait pas
  à la garde `15abf108` en séquentiel ; il propose binaire sanitize antérieur au realign,
  allocation d'un autre objet, mutation concurrente). La cause `copyTo` explique le realign
  annulé et la garde aveugle, mais pas à elle seule le `x>=544` observé : l'instrumentation
  one-shot du prochain run tranche.

## 2026-12-08 ~19:10 — sonde superviseur (preuve) + commit de ronde 2 `2123add1`
- Sonde superviseur sur `85a0b82d` (45 s, `verbose=1`, config restaurée, arbre propre) :
  `preprocess geometry: engine w=640 h=640 frame cols=320 rows=320 newW=640 newH=640
  gpuFloatBuffer rows=320 cols=320 step=4096 continuous=0 gpuResizedBuffer rows=320 cols=320
  step=1024 gpuLetterboxTmp rows=0 cols=0 step=0`.
- Conclusion 1 : le buffer est bien 320x320 pour un moteur 640x640 — **la lecture de W2 était
  juste** ; la lecture « width du noyau vs step » du superviseur est **retirée** par lui-même.
- Conclusion 2 : la condition de branche testait `newW/newH` au lieu de la taille de la source ;
  avec `scale=2`, `newW==w` et `newH==h` (640==640) -> branche `else` -> `copyTo` de la frame
  320x320 sans upscale -> réallocation à 320x320, realign `15abf108` annulé.
- Conclusion 3 : la « ROI explicite » seule ne suffit pas (ROI 640x640 vs source 320x320) ; il
  faut un `resize`. Conclusion 4 : la garde de `85a0b82d` a bien jeté (process arrêté) — la
  protection marche, le remplissage non.
- Commit de ronde 2 : **`2123add1`** « fix(preprocess,trt): stop copyTo from shrinking preprocess
  buffers », base `15abf108`, 2 fichiers `+94/-8`, arbre propre, `git diff --check
  15abf108..HEAD` = exit 0, `git show --check` vide. Vérifié par moi en lecture :
  - condition de branche GPU **et** CPU = `bgrFrame.cols != w || bgrFrame.rows != h` (taille de
    la source vs destination) : le cas 320->640 part dans `resize` + copie ROI (fix réel) ;
  - ROI explicite `gpuResizedBuffer(cv::Rect(0,0,newW,newH))` / `cpuResizedBuffer(...)` dans la
    branche de correspondance exacte ;
  - garde juste avant le noyau (cols, rows, step, isContinuous, throw avec valeurs) + noyau sur
    `gpuFloatBuffer.cols/rows` ; garde CPU dans `copyCpuTensorToDevice` ;
  - ctor sans throw (log + `stream=nullptr`) + `throw` depuis `initialize()` ;
  - golden l.150 -> « NMS diverged from naive reference NMS golden ».
- Traçabilité : le worker a **amendé** son commit local — `85a0b82d` n'est plus dans l'historique
  (aucun push, aucune perte hors worktree). À builder : `2123add1`.
- Risque à surveiller au premier run : la garde exige `isContinuous` alors que la sonde montre un
  pitch d'allocation (`cols=320 -> step=4096`, `continuous=0`) ; si un plan 640 est aussi paddé
  (7680 = 15×512, donc aligné), la garde jetterait au lieu de tourner. La ligne one-shot
  `preprocess geometry` du premier run (step + continuous) tranche.
- Signalement superviseur : `msg_e3f8f29c250e` (hash à builder + réserve).

## 2026-12-08 ~19:20 — règle de process : le worktree principal n'est plus ma zone d'écriture
- Consigne superviseur `msg_4c729d71f331` : `C:\Users\humax\Desktop\sunone` est la **zone de
  build** du superviseur ; mes commits QUEUE.md y ont provoqué une collision (`git checkout` vers
  le commit à builder refusé tant que `QUEUE.md` était modifié). Corrigé : plus aucune édition ni
  commit dans le worktree principal.
- Ledger déplacé : worktree dédié `C:/Users/humax/orca/workspaces/sunone/sunone-queue`
  (id Orca `bdeca3dd-cf32-454c-90f3-140a6c55a5cc`), branche **`docs/queue`** depuis
  `docs/methodologie` @ `e9aba448`, `--setup skip`. Les docs n'ont pas besoin des modules
  (gitignorés) : ce worktree suffit pour QUEUE.md/REPORT.md.
- `docs/methodologie` @ `e9aba448` reste la référence : elle contient déjà la note d'amend
  (`85a0b82d` remplacé par `2123add1`) et les 4 conclusions de la sonde (engine 640x640 /
  buffer 320x320, lecture « step » retirée, cause = condition de branche `newW/newH` au lieu de la
  taille source, garde `85a0b82d` qui a bien jeté).
- Build/test : **superviseur uniquement** dans le worktree principal (il buildait `2123add1` en
  detached au moment de la consigne). Toute demande de build passe par lui.

## 2026-12-08 ~19:35 — build + ctest verts sur `fe58d124`, W2-officiel lancé
- Superviseur : `cmake --build build\cuda --config Release` sans erreur (ai.exe + tests relinkés),
  `ctest` **100 % / 9 tests, 0 failed (9,62 s)**, sanity 120 s `verbose=false` -> stderr **330 o**
  = 3 lignes `[DDA] interop init`, aucune autre ligne, aucun `[DDA] failed`.
- Chaîne de commits de la branche `fix/dda-preprocess-geom2` : `2123add1` (fix réel : condition de
  branche source↔destination, `resize`+ROI, garde avant noyau, garde CPU, ctor sans throw, golden
  l.150), `effd6c82`, `cb60868a`, `14821ddf` (diagnostic), `c5b2343f` (fix réel : événements de
  timing enregistrés hors capture du graphe CUDA), `fe58d124` (nettoyage du scaffolding de trace).
  Tip = **`fe58d124`**.
- État vérifié par moi (lecture seule) : worktree principal HEAD détaché `fe58d124`, arbre propre,
  aucun `ai.exe` en cours, `build\cuda\Release\ai.exe` mtime `2026-12-08 18:52:59`, SHA256
  `875E2CFB2A72DD300F8AD8AEA675579A5C366CCAC2570B721253CA5D600A31EA`.
- W2-officiel : **`ctx_e527ebaa037f` / `task_565cc6771790`**, agent `opencode`, modèle
  `opencode/deepseek-v4.1-flash`, worktree `dda-verify`, `--keep-open`. Spec :
  `C:\Users\humax\AppData\Local\Temp\opencode\orca-dispatch\w2-officiel-fe58d124.md`.
  Critères : sonde verbose 20 s (géométrie + `NetInput=640x640`, `preprocess geometry` step/
  continuous), run A et run B ≥10 min en config production (`ai_run8/9.*`), sanitizer 60-90 s
  (`ai_run10_san.*`) avec `ERROR SUMMARY: 0 errors`, 0 `[DDA] .* failed`, 0 `CUDA error`, 0
  `preprocess geometry mismatch`, logs neufs, taskkill après chaque run, **aucun rebuild**.

## 2026-12-08 ~19:05 — revue finale `15abf108..fe58d124` : OK AVEC RÉSERVES
Source : rapport `C:\Users\humax\AppData\Local\Temp\opencode\review_fe58d124.md` (lu par moi),
dispatch `ctx_704b715c7d9d`, transmis par superviseur `msg_08ae6a9518c5`.
- 8 points sur 8 conformes : (Q1) letterbox sautée seulement sur égalité exacte
  (`trt_detector.cpp:853`, `:936`), 320->640 prend resize+ROI (`:855-860`, `:938-942`) ;
  (Q1/CPU) chemin CPU corrigé et gardé (`:853-869`, `:1017-1025`) ; (Q2) garde après le dernier
  `convertTo` (`:951`) et avant le lancement (`:1000-1006`), jette avec les valeurs
  (`:977-996`) ; (Q3) ctor sans throw (`:101-110`) + throw dans `initialize()` (`:386-387`)
  remonté par le catch de `inferenceThread` (`:762-765`) ; (Q4) aucun `cudaEventRecord` dans la
  capture (`:232`-`:253`), events autour de `launchCudaGraph()` (`:675-676`), 3 durées hors du
  `if` (`:707-710`) ; (Q5) 4 `cudaEventCreate` vérifiés (`:536-553`) ; (Q6) plus aucun
  `cudaGetLastError` ni log par frame (grep 0) ; (Q7) seul le libellé d'assertion change
  (`tests/unit/postprocess_golden_tests.cpp:150`) ; (Q8) télémétrie letterbox posée dans les deux
  chemins (`:845-847`, `:928-930`) et DML hors périmètre.
- 2 mineurs : **M1** `trt_detector.cpp:708-710` les `cudaEventElapsedTime` ignorent leur code
  retour depuis `fe58d124` (durées à 0 sans trace si invalidation) ; **M2**
  `tests/unit/postprocess_golden_tests.cpp:126` `testGoldenAgainstOpenCv` trompeur (référence
  hermétique depuis `15abf108`) et **aucun test** ne couvre la garde ni l'upscale 320->640.
- 2 nits : commentaire inexact `trt_detector.cpp:946-947` (et `:863-864`) — c'est l'égalité
  taille/type qui court-circuite `create()`, pas la ROI ; log des handles `:540-547` hérité de
  `14821ddf`, bénin.
- Séquence décidée par le superviseur : **rien n'est committé maintenant** (un commit
  invaliderait la preuve W2 en cours) ; après le verdict W2, une ronde finale unique W-fix2 pour
  M1 + M2 (log one-shot si `cudaEventElapsedTime` échoue, renommage du test ; **pas** de test
  unitaire de la garde, documenté comme limite), puis rebuild + ctest + sanity courte côté
  superviseur, puis clôture.
- Évidence sonde (mesurée par W2-officiel, `ai_run8v.err`, 2026-12-08 18:57) :
  `engine w=640 h=640 frame cols=320 rows=320 newW=640 newH=640 gpuFloatBuffer rows=640 cols=640
  step=7680 continuous=1 gpuResizedBuffer rows=640 cols=640 step=2048 gpuLetterboxTmp rows=640
  cols=640 step=2048` -> la garde passe, la géométrie est bien `(640,640)` et l'upscale 320->640
  est réel.

## 2026-12-08 ~19:22 — W2-officiel : **DDA RÉSOLU** (mesuré) + ronde finale M1/M2/nit lancée
- Binaire `fe58d124`, SHA256 `875E2CFB…A31EA` (match), source `C:\Users\humax\Desktop\sunone`
  jamais modifiée (re-hash en fin de campagne identique).
- Run A : 630 s, `ai_run8.err` **330 o** = 3× `interop init`, 0 `[DDA] .* failed`, 0
  `cudaGraphicsMapResources failed`, 0 `CUDA error|named symbol|illegal memory access`, 0
  `preprocess geometry mismatch`.
- Run B : 630 s, `ai_run9.err` **330 o**, mêmes comptages à 0.
- Sanitizer : memcheck 75 s, `ai_run10_san.log` -> **`ERROR SUMMARY: 0 errors`**,
  `ai_run10_san.err` 330 o.
- Sonde verbose (`ai_run8v`) : `NetInput=640x640`, 3 buffers `(640,640)`, `step=7680`,
  `continuous=1`, `trt_gpu_submitted=2`, `cuda_map_failed=0`. (Référence pré-fix : 411 o,
  1 échec par run — run6/run7.)
- **Vérifié par moi** : comptages `Select-String` sur les 3 `.err` (tous à 0, `interop init`=3),
  `ERROR SUMMARY: 0 errors` dans `ai_run10_san.log` (319 o), aucun `ai.exe` résiduel, worktree
  principal propre en HEAD détaché `fe58d124`. Rapport :
  `C:/Users/humax/orca/workspaces/sunone/dda-verify/docs/dda-verify-report-phase3.md`.
- Ronde finale (M1 + M2 + nit commentaire, second nit hors commit) : **nouveau worker
  `ctx_f19bdbbd0e32` / `task_353f1d8dae79`** dans le worktree `dda-preprocess-geom2`
  (`fix/dda-preprocess-geom2` @ `fe58d124`), agent `opencode`, modèle
  `opencode/deepseek-v4.1-flash`, `--keep-open`. Raison du nouveau worker : `ctx_448bccbf0426`
  n'accepte plus de travail de ma part (son dernier travail est `ctx_3b4c0a848f50`, hors de ma
  hiérarchie de helpers). Spec :
  `C:\Users\humax\AppData\Local\Temp\opencode\orca-dispatch\wfix3-final.md`.
- M1 = contrôler les 3 `cudaEventElapsedTime`, log one-shot sans throw ni log par frame ;
  M2 = renommer `testGoldenAgainstOpenCv` -> `testGoldenAgainstNaiveReference` (zéro changement
  de logique) + documenter l'absence de test unitaire de la garde et de l'upscale 320->640 ;
  nit = reformuler `trt_detector.cpp:946-947` et `:863-864` (égalité taille/type qui
  court-circuite `create()`, pas la ROI).

## 2026-12-08 ~19:26 — ronde finale rendue : `a7163743`
- Commit : `a7163743` « fix(trt): check timing queries and correct copyTo comments », sur
  `fix/dda-preprocess-geom2` au-dessus de `fe58d124`, 2 fichiers `+17/-10`
  (`trt_detector.cpp`, `tests/unit/postprocess_golden_tests.cpp`), arbre propre,
  `git diff --check fe58d124..a7163743` = exit 0.
- Vérifié par moi (`git show a7163743`) :
  - **M1** : les 3 `cudaEventElapsedTime` sont capturés dans des `cudaError_t`, log unique via
    `static std::atomic<bool> timingFailureLogged` portant les 3 `cudaGetErrorString`, **sans
    throw**, durées inchangées. Non gaté sur `config.verbose` (choix du worker, `HYPOTHÈSE`
    assumée : trace même en production ; en fonctionnement normal aucune ligne ajoutée).
  - **M2** : `testGoldenAgainstOpenCv` -> `testGoldenAgainstNaiveReference` (définition + appel
    l.126/l.208), `Select-String` sur l'ancien nom = 0 occurrence, logique/assertions/fixtures
    intactes ; limite « aucun test unitaire de la garde ni de l'upscale 320->640 » documentée.
  - **Nit** : les 2 commentaires disent désormais que la destination a déjà la taille et le type
    de la source, donc `create()` est un no-op et la ROI seule ne protégerait rien.
  - Second nit (log des handles `:540-547`) non touché, porté dans *Reste et limites*.
- Signalé au superviseur : `msg_c625ac9610ed` (hash + réserve sur le log M1 non gaté). Ensuite :
  son build + ctest + sanity courte, puis REPORT final.

# QUEUE.md - dispatch orchestration T4 (humanizer)

Ajout en fin de journal, 2026-12-08 ~20:05. Session
`orca_session_id:91588d0d-05d6-4afd-8710-819eaabd52ec`, dispatch
`ctx_76b4311da03a` / `task_6cad59da3db1`. Run Orca : `run_c53f90717c25`.

## Etat a la reprise (mesure, pas memoire)

- Worktree principal `C:/Users/humax/Desktop/sunone` : branche `docs/methodologie`.
  **Attention** : la branche a bouge pendant la reprise, `87c24028` -> `76b101ec`
  (« docs(todo): backlog 2026 consolide depuis 5 veilles »), commit de
  `ForgotMaxime` a 19:52:45. Arbre propre, `main` local = `1b80db71`.
  Je n'ai rien ecrase : mon worktree docs part de `76b101ec`.
- Deux worktrees T4 existaient deja, vides (aucun commit, arbre propre, base
  `1b80db71`) : `t4a-texture19` (`tools/t4a-texture19`) et `t4a-humanizer-trace`
  (`test/t4a-humanizer-trace`). Reutilises au lieu d'en creer d'autres.
- `ai.exe` : aucun processus au dispatch (`tasklist`).

## Reference ABCurves (lue avant dispatch)

- `abcurves/texture.py` : les 19 features sont concretes et copiables (MIT).
  Distance = W1 sur 199 quantiles par feature ; le vecteur d'echelle n'est pas publie.
- `DETECTION.md` + `results/detection/renderer_oracle_b80.json` : ruler 0.150
  (split-half humain), 0.263 (Renderer vs humain), 0.639 (personne differente),
  sur un panneau prive de 10 sessions -> ordres de grandeur a reproduire.
- Corpus humain reel CC BY 4.0 public : `web/data/motion.json.gz` (50 motions,
  `humanReports` int16 1 kHz). Utilise comme controle negatif humain.
- Renderer C99 : `runtime/c/` + `models/renderer_global_h80.bin` (44 484 o, MIT).
  Cout publie : 15,5 us/tick, preparation profil 2 576 us (Ryzen 9800X3D).

## Workers

| ID | Dispatch / task | Tache | Worktree | Branche |
|---|---|---|---|---|
| W1 T4a | `ctx_579cd159cb45` / `task_39845bd15b54` | baseline Texture19 du humanizer + corpus humain + cout CPU | `C:/Users/humax/orca/workspaces/sunone/t4a-texture19` | `tools/t4a-texture19` |

Specs : `C:/Users/humax/AppData/Local/Temp/opencode/orca-dispatch/w-t4a.md`.

## Regles rappelees aux workers

- 1 tache = 1 worktree = 1 branche, scopes disjoints, commits locaux.
- Pas de push / merge / rebase / `main`. Aucune ecriture dans
  `sunone_aimbot_2/**`, `tests/**`, `CMakeLists.txt`.
- Build : VsDevCmd uniquement. Le worktree principal est la zone de build de
  l'orchestrateur ; les workers buildent chez eux.
- `mesure > observe > non execute`. Un chiffre non mesure s'ecrit `non mesure`.
- 2 tours de correction max, puis BLOCKED + cause + options.

## 2026-12-08 ~20:20 - veille superviseur (msg_154ce1f51d08) integree

- Texture19 confirme : on utilise `abcurves/texture.py` tel quel (deja dans la spec W1),
  pas une reimplementation depuis la prose.
- **Seuil 0,26 non transposable** : vecteur d'echelle non publie, panneau 10 sessions
  sans IC. Quantite comparable retenue : `distance / plancher humain`
  (ABCurves : 0,263/0,150 = 1,75). Reponse envoyee : `msg_1e105cfa8c10`.
- Corpus humain public sans identite de participant -> distance inter-sources = proxy
  de "personne differente", pas une mesure inter-individus. Ecrit dans METHOD.md.
- **T4b elargi** : 5 correctifs S d'abord (mesurables par la meme metrique), puis spike
  Renderer. Lots sequentiels, un seul worktree produit a la fois :
  lot 1 = delta-sigma hysteretique + variantes de profil (`w-t4b-lot1.md`) ;
  lot 2 = bruit dependant de la vitesse, balistique 0-2 corrections, courbure
  direction-dependante (`w-t4b-lot2.md`, a ecrire apres lot 1).
- T4c inchange : decision Planner, idees transposables avec cout estime.
- Cautions superviseur reprises : zero_rate et taux de polls sautes par DPI = non
  mesures tant qu'on n'a pas nos propres captures Raw Input ; SigmaDrift + detecteur
  17 features = meme auteur, red-team seulement ; aucune affirmation anti-cheat.
- Prevision de lecture (a verifier, pas un acquis) : `mouse.cpp:454-457` arrondit par
  sous-pas et `continue` quand les deux axes arrondissent a 0 -> aucun rapport nul
  n'est emis, donc zero_rate produit = 0 par construction. A confirmer par la mesure,
  pas par lecture seule.

## 2026-12-08 ~20:40 - controle negatif obligatoire (superviseur, msg_34c5eca1674d)

- Seuil retenu : `distance / plancher split-half <= 1,75`, distances absolues et 19
  features publiees quand meme.
- Addendum envoye a W1 (`msg_11ec8d4a0983`) : 6 signaux, meme metrique et meme decoupe.
  a humain split-half ; b humanizer ON ; c lineaire naif comparable ; d bruit uniforme
  normalise ; **e humain mis de cote (calibration, ratio attendu ~1,0)** ;
  **f humain permute (structure temporelle detruite)**.
- Precision ajoutee par moi et acceptee comme critere : l'ordre a<b<c<d ne distingue
  pas "instrument casse" de "humanizer moins humain qu'un lineaire". e et f tranchent.
  Si e ~1,0 et f entre e et b, un b>c est un **resultat produit** ; on s'arrete quand
  meme et on remonte, sans toucher a la metrique.
- Reponse superviseur : `msg_25487e112351`. Les 6 signaux passent sous `queue-drain`
  ET `spread` pour prouver que le classement ne depend pas du transport suppose.
- Interdit rappele au worker : modifier metrique/corpus/decoupe pour obtenir l'ordre.

## 2026-12-08 ~20:55 - pre-enregistrement + fragilite (superviseur, msg_15f55f129aba)

- Addendum 2 a W1 (`msg_b8b09feb6d7e`) : `PREREGISTRATION.md` (6 signaux, classement,
  seuils, regle d'arret) avec sha256 et date **avant** le premier run ; tout run
  anterieur declare comme "pre-enregistrement tardif", jamais retro-date.
- Controle que j'exerce moi-meme : mtime des CSV de streams vs mtime du
  pre-enregistrement + ordre des commits. Le sha256 seul ne prouve pas l'anteriorite.
- Detail par feature obligatoire (W1 par feature + part dans la distance) et test de
  fragilite : recalcul en retirant la feature la plus contributive, puis les deux.
  Si l'ordre ou le PASS change, c'est une **limite de portee** ecrite, pas un silence.
- Reponse superviseur : `msg_78c1a27bf46b`.
- Toujours rien en produit avant le gate.

## 2026-12-08 ~21:05 - consequence d'un pre-enregistrement tardif (msg_e4761aa6d977)

- Gate T4a reste valable pour decider de continuer, mais ne peut plus exclure un
  reglage post-hoc.
- Donc : le verdict PASS/FAIL et le ratio reposent sur une **passe complete posterieure**
  a `PREREGISTRATION.md` (CSV + analyse identifies par chemin et mtime). Les passes
  anterieures restent dans le rapport, etiquetees "avant pre-enregistrement".
- Aucune decision d'integration produit (lot 1 / lot 2) sur des donnees anterieures au
  pre-enregistrement : reconfirmation sur donnees fraiches avant toute fusion.
  Ecrit comme **limite du rapport**, pas comme echec.
- Consigne envoyee a W1 (`msg_d2c04349b31d`), reponse superviseur `msg_52aa8d28d610`.
- Le superviseur n'intervient plus jusqu'au rapport T4a.

## 2026-12-08 ~21:20 - T4a v1 rendu, verifie, gate NON satisfait (round 2)

Chiffres v1 (commit `695e292f`), **reproduits par moi** : re-run de `analyze.py`
sur les CSV commites -> exit 0, fitts 3.1853 / wind 3.2750 / off 3.4958 /
all 3.3590 / plancher split-half 0.2857 (queue-drain) : identiques au rapport.
Controles faits :
- `texture19.py` byte-identique a l'upstream hors en-tete de 7 lignes
  (sha256 source `298dee37...`, verifie en re-decodant l'upstream) ;
- sha256 du corpus gz = `b8042fb5...` (mon propre telechargement, identique) ;
- harness : appelle bien `MouseThread::graphWindMotion(nodeKey, movement, node)` et
  enregistre les steps retournes + le chemin lisse, pas de texture ajoutee.
Ratios au plancher (seuil gate 1,75) : off 12,24 ; wind 11,46 ; all 11,76 ;
fitts 11,15. Sous expansion `spread` : wind 2,98 ; fitts 2,79.
Cout : 3,1 us/appel (wind), 3,7 us (all), 2,2 us (off) -> le humanizer n'est pas
le probleme de cout.
Fragilite deja visible : `bp_30_80` W1 = 16,5 IQR (IQR echelle 0,0305) et
`sign_flip_rate` 10,8 (IQR 0,0111) portent ~45 % de la distance agregee.

**Gate NON satisfait** : pas de pre-enregistrement, pas de controle negatif a/c/d/e/f.
Round 2 dispatche : `ctx_68a8556a6558` / `task_2bbb3c70b3e3` (meme worktree, meme
branche), spec `w-t4a-round2.md`.

Lecon d'outillage (pas une faute du worker) : deux consignes envoyees en cours de
route (`msg_11ec8d4a0983`, `msg_b8b09feb6d7e`) n'ont jamais ete lues ; un worker
structure en fin de tour ne consomme plus sa boite. Toute consigne ajoutee apres
`worker_done` doit passer par un follow-up (`--type handoff`), pas par un message
mid-flight. A appliquer pour les lots suivants.

## 2026-12-08 ~21:40 - T4a round 2 : STOP enregistre, instrument v2 lance

Round 2 (`ctx_68a8556a6558` / `task_2bbb3c70b3e3`, commits `7d21cd5f` + `7377dca3`).
Controles que j'ai faits :
- `PREREGISTRATION.md` sha256 `02807dfa...` conforme ; mtime 20:20:50 < mtime pass 4
  20:21:14 -> la passe decisive est bien posterieure (pas d'antidatage) ;
- `prior_passes_before_preregistration` = [1,2,3] declare, rien supprime ;
- ratios reproduits : off 12,27, wind 11,46, fitts 11,35, plancher 0,2857.

Resultat mesure (pass 4, queue-drain) : a 0,286 < e 0,823 < f 1,178 < **c lineaire
2,357** < b fitts 3,243 < d uniforme 4,739. Sous `spread` : c 1,110 > wind 0,834, et
d 0,697 bat wind. Donc **le classement b vs c s'inverse selon le modele d'expansion**
-> le transport 1 kHz est une hypothese non mesuree, il ne peut pas trancher.
Calibration e/plancher = 2,88, hors bande [0,75;1,25] : bande mal posee (estimateur
1-contre-31 vs split 16-contre-16). Ma faute de spec, pas celle du worker.
Fragilite : bp_30_80 (25,2 %) + sign_flip_rate (16,5 %) = 41,7 % ; drop-top2 inverse
l'ordre et casse e<f. Echelle std : pire (bp_30_80 std 0,0248 < IQR 0,0305), donc
pas un correctif.

**Instrument v2 dispatche** : `ctx_396336616092` / `task_88d76b44d320`, spec
`w-t4a-round3.md`, une seule iteration, pre-enregistree avant calcul :
- niveau A decisif = **cadence 60 Hz sans expansion inventee** : humain decime par
  somme entiere en trames 16,667 ms, humanizer tel quel ; agregat = **mediane** des 19
  W1 (la moyenne est dominee par 2 features a denominateur explosif) ;
- niveau B = 1 kHz, deux expansions, sensibilite seulement, non decisif ;
- calibration e = 11 events humains non primaires vs 32 primaires, bande [0,9;2,5]
  justifiee a priori par la taille des ensembles ;
- regle d'arret definitive : b<c ou b>=d au niveau A -> STOP sans round 4.
Aucune passe C++ nouvelle attendue (reutilisation des streams 1-4).

## 2026-12-08 ~21:55 - T4a instrument v2 : FAIL calibration, T4a clos

Round 3 (`ctx_396336616092` / `task_88d76b44d320`, commits `530c671b` + `6214ac0a`).
Verifie par moi : prereg v2 sha256 `141c5b23...` conforme, mtime 20:27:57 <
results_v2 20:32:20 ; re-run de `analyze_v2.py` (exit 0) -> chiffres identiques
(a 0.2529 / wind 0.4906 / fitts 0.5135 / c 0.4996 / d 0.5505 / e 0.4728 / f 0.0609).

Resultat 60 Hz (mediane, niveau decisif) : la seule comparaison robuste est
**humanizer ~= rampe lineaire naive**. b<c ne tient que par 1,8 % et seulement en
prenant min(wind, fitts) ; `sign_flip_rate` (36,3 %) porte la marge et la retirer
inverse l'ordre. d (uniforme) est a 2,18x le plancher, du meme ordre.
e = 1,87x plancher, dans la bande [0,9;2,5]. **f = 0,0609 < e** : le melange de
trames humaines ne change pas les marges -> mon controle f etait mal concu a 60 Hz
(panneau invariant a l'ordre). Verdict pre-enregistre : **FAIL**, aucune conclusion
produit, pas de round 4 (regle d'une seule iteration).

Ce qui EST etabli et utilisable :
- humanizer = 1,94-2,0x le plancher a la cadence produit, ~= lineaire naive ;
- a 1 kHz : 11,4x (queue-drain) / 2,9x (spread) selon un transport non mesure ->
  non decisif ; l'ordre b vs c s'y inverse aussi (medianes : queue-drain b 1,673 <
  c 1,726 ; spread b 0,629 < c 1,027 mais d 0,524 bat b) ;
- a 60 Hz, 6 des 19 features sont inapplicables (4 bandes + hf + iri) : le panneau
  Texture19 n'est valide qu'a 1 kHz. C'est la limite structurelle de la metrique.
- fait de code independant de l'instrument : `mouse.cpp:456-457` n'emet **jamais** de
  rapport nul (zero_rate produit = 0 par construction, humain ~0,36).

T4a est clos sur ce constat. T4b spike Renderer dispatche :
`ctx_10e5bec468d2` / `task_0b57de60cc15`, worktree `t4b-renderer`
(`tools/t4b-renderer`, base `6214ac0a`), spec `w-t4b.md`. Seule difference avec la
spec d'origine : le Renderer emet nativement a 1 kHz, donc la comparaison
Renderer vs humain ne demande aucune expansion ; le cout (K1) est le critere dur,
la texture reste etiquetee avec reserve.

Correction de mon entree du ~21:55 : j'avais ecrit "6 des 19 features inapplicables
(4 bandes + hf + iri)". Faux. A 60 Hz, seules 4 features sont structurellement
inapplicables (`bp_80_200` et `bp_200_500` identiquement nulles, Nyquist = 30 Hz ;
`bp_30_80` et `hf_power` reduites a la raie de Nyquist). `iri` est valide a l'echelle
des trames. La bande 10-30 Hz reste valide. Le reste de l'entree tient.

## 2026-12-09 - INCIDENT USBPcap, T4 clos, tour B dispatche

**Incident système, decision durable** : l'installation d'USBPcap a desactive les
peripheriques de la machine de travail, y compris apres plusieurs reboots.
L'utilisateur a du passer par l'environnement de recuperation et restaurer un point de
restauration. Etat residuel verifie par le superviseur : `UpperFilters` vide, service
`USBPcap` absent, `USBPcap.sys` absent, dossier inerte `C:\Program Files\USBPcap`.
**On n'y touche plus** : ni desinstallation, ni nettoyage.

Regle durable : **USBPcap est interdit dans ce projet**. Ne pas le proposer, ne pas le
reinstaller, ne pas le presenter comme option viable. Pour un corpus natif, seules
voies autorisees : journal cote firmware sur un pont controle (Teensy/MAKCU), ou
reference externe. Ecrit dans `REPORT-t4.md` §6, et `REPORT-t4e.md` / `REPORT-t4f.md`
portent un bandeau CADUQUE.

**T4 clos** sur : baseline mesure (humanizer a 1,8 % d'une rampe lineaire a 60 Hz,
1,94x le plancher), Renderer -68,1 % mais non integrable faute de profil natif,
Planner ecarte, capture native abandonnee pour risque systeme mesure.

**Tour B dispatche** (`ctx_787751b18a0f` / `task_836b4b422e4f`, worktree `b-tests`,
branche `test/b-credibility` depuis `main`) : JUnit + labels dans le testPreset `ci`,
preset `ci-asan` (DML, sans CUDA), LABELS des tests. Zero risque systeme, build/test
seulement.

Mesure faite par l'orchestrateur avant dispatch, sur `build/cuda` (branche docs) :
`ctest --test-dir build/cuda -C Release --repeat until-fail:20 -R
"postprocess_golden|config_migrate|vision_outputs|node_graph"` -> **exit 0,
100 % tests passed, 0 tests failed out of 4, 62,77 s**. Aucun `ai.exe` en cours.

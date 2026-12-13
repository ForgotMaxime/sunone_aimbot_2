# REPORT final — campagne DDA / PR #6 (2026-12-08)

Orchestrateur : session Orca `orca_session_id:faed439f-e3ca-4f72-9e37-a9c86bd3f50f`
(run `run_c53f90717c25`). Ledger détaillé : `docs/orchestration/QUEUE.md`.
Preuves d'origine : `docs/orchestration/evidence/` (rapports W2 phase 1/2/3, revue finale,
rapport W-fix2).

## 1. Resultat

**DDA : RÉSOLU (mesuré).** Le critère « `ai.exe` ≥ 10 min avec inférence active, 0 ligne
`[DDA] .* failed` » passe sur le binaire final `fe58d124` : 2 runs concordants de 630 s,
stderr = 330 octets (3 lignes `[DDA] interop init`), et `compute-sanitizer --tool memcheck`
rend `ERROR SUMMARY: 0 errors`. Référence pré-fix pour comparaison : 411 octets et 1
`cudaGraphicsMapResources failed` par run (run6/run7).

**Cause racine (chaîne complète, dans l'ordre de découverte)**
1. Le noyau `hwc_to_chw_norm` était lancé en 640x640 sur un plan source 320x320
   (`cuda_preprocess.cu:16`, `srcHwc + y*srcStepFloats + x*3`), d'où une lecture hors bornes ->
   `cudaErrorIllegalAddress` sticky -> remontée au `cudaGraphicsMapResources` du thread de
   capture (symptôme `[DDA] ... failed`, 1× à ~2 s).
2. Le premier correctif `15abf108` (ré-alignement des buffers sur `(w,h)` du contexte + garde)
   était **inefficace** : la garde était placée **avant** les copies qui changent la géométrie.
3. Cause exacte, prouvée par sonde instrumentée : la condition de branche testait `newW`/`newH`
   au lieu de la taille de la source. Avec `scale = 640/320 = 2`, `newW == w` et `newH == h`
   (640 == 640) : la branche « copie directe » était prise, et
   `bgrFrame.copyTo(gpuResizedBuffer)` appelle `create(src.size(), src.type())` -> buffer
   **réalloué à 320x320**, `convertTo` propage à `gpuFloatBuffer`, noyau lancé en 640 ->
   dépassement. Même défaut sur le chemin CPU.
4. Sonde de confirmation (`ai_run8v.err`) après correctif : `engine 640x640 / frame 320x320 /
   newW=newH=640`, `gpuFloatBuffer rows=640 cols=640 step=7680 continuous=1`,
   `gpuResizedBuffer step=2048`, `NetInput=640x640`, `trt_gpu_submitted=2`, `cuda_map_failed=0`.

**Revue indépendante**
- Revue initiale de la PR (`main...fix/cuda-build-cxx20`, dispatch `ctx_4191bd2e7ce3`) :
  **ACCEPTABLE-AVEC-REMARQUES**, 0 bloquant, 9 mineurs, 0 assertion affaiblie.
- Revue du delta final `15abf108..fe58d124` (dispatch `ctx_704b715c7d9d`) : **OK AVEC RÉSERVES**,
  8 points sur 8 conformes (dont Q1/Q1-CPU la correction letterbox et le chemin CPU, Q2 la garde
  après `convertTo` et avant le lancement, Q3 le ctor sans throw, Q4 l'absence de
  `cudaEventRecord` dans la capture, Q5 les 4 `cudaEventCreate` vérifiés, Q6 aucun
  `cudaGetLastError` résiduel, Q7 tests non affaiblis, Q8 télémétrie letterbox et DML hors
  périmètre).
- Verdict intermédiaire « À CORRIGER » sur `15abf108` (cause racine trouvée par la revue) ->
  **corrigé** par `2123add1`, puis réserves soldées par `a7163743` (M1, M2, 1 nit).

**État des points W1 (revue de la PR)** : les 9 mineurs sont soldés ou explicitement assumés —
F1 (probe sticky) retiré des preuves, F2 (commentaire de capture) réécrit conformément à la doc
CUDA, F3/F6 réservés superviseur puis traités au ledger, F4/F5/F7/F8 appliqués, F9 WONTFIX acté.
Le nit résiduel du log des handles d'events est assumé (voir §4).

## 2. Changements

Commits de la branche de fix (tous locaux puis poussés par le superviseur, jamais par moi) :

| Commit | Nature |
|---|---|
| `2123add1` | **fix réel** : condition de branche source↔destination, `resize` + copie ROI, garde de géométrie avant le noyau, même traitement CPU, ctor sans throw (throw déplacé dans `initialize()`), golden l.150 |
| `effd6c82` | diagnostic : séparer les erreurs CUDA périmées du lancement du noyau |
| `cb60868a` | diagnostic : tracer la première étape CUDA qui laisse une erreur |
| `14821ddf` | diagnostic : vérifier les events de timing et tracer la fin de `detect()` |
| `c5b2343f` | **fix réel** : `cudaEventRecord` sorti de la fenêtre de capture du graphe CUDA |
| `fe58d124` | nettoyage : retrait du scaffolding de trace |
| `a7163743` | **fix final** : M1 (contrôle des 3 `cudaEventElapsedTime`, log one-shot sans throw) + M2 (renommage `testGoldenAgainstOpenCv` -> `testGoldenAgainstNaiveReference`, logique intacte) + nit (commentaires `copyTo` reformulés) |
| `1b80db71` | **merge PR #6** dans `main` (décision utilisateur via superviseur) |

Fichiers et lignes du delta final (`15abf108..a7163743`, 2 fichiers) :
- `sunone_aimbot_2/detector/trt_detector.cpp` : branche letterbox comparée à la taille source
  (`:853`, `:936` sur `fe58d124`), `resize` + ROI (`:855-860`, `:938-942`), copie ROI dans la
  branche d'égalité exacte (`:864-866`, `:948-950`), garde de géométrie (`:977-996`) juste avant
  le lancement (`:1000-1006`), garde CPU dans `copyCpuTensorToDevice` (`:1017-1025`), ctor sans
  throw (`:101-110`) + throw dans `initialize()` (`:386-387`) remonté par le catch de
  `inferenceThread` (`:762-765`), events hors capture (`:675-676`) et contrôle de leurs retours
  (`:708-716` sur `a7163743`), commentaires `copyTo` corrigés.
- `tests/unit/postprocess_golden_tests.cpp` : libellé d'assertion (`:150`) et renommage du test
  (`:126` définition, `:208` appel), aucune assertion ni valeur modifiée.

Branches / worktrees : `fix/cuda-build-cxx20` = `a7163743` (branche de la PR, poussée) ;
`fix/dda-preprocess-geom2` = `a7163743` (worktree `dda-preprocess-geom2`) ;
`docs/queue` = ledger + ce REPORT (worktree `sunone-queue`, **non intégré** dans
`docs/methodologie`).

Dispatches du run `run_c53f90717c25` : `ctx_4191bd2e7ce3` (revue PR), `ctx_f987d6bb3fa5`
(W2 phase 1), `ctx_18ebe9b908df` (W-fix), `ctx_db268f1f3d4c`/`ctx_9d6ca2f9c9ea` (W2 phase 2),
`ctx_ec0e4140954d` (revue, MORTE « model not available in your country ») puis
`ctx_2182ac86cd3c` (re-dispatch stoppé sur consigne superviseur), `ctx_448bccbf0426` (W-fix2),
`ctx_e527ebaa037f` (W2 officiel), `ctx_f19bdbbd0e32` (ronde finale). Revue finale et re-revue
`ctx_b550e38adcad` : côté superviseur, hors de ma hiérarchie de helpers.

## 3. Verification

Commandes et résultats (sources : superviseur pour le build, W2 pour les runs, revérifiés par
moi sur les fichiers de log).

| Preuve | Commande / source | Résultat |
|---|---|---|
| Build | `cmake --build build\cuda --config Release` (VsDevCmd) sur `fe58d124` | `ai.exe` + tests relinkés, **aucune erreur** |
| Tests | `ctest --test-dir build/cuda -C Release` | **100 % tests passed, 0 failed out of 9** (9,62 s) |
| Binaire officiel | `Get-FileHash ai.exe -SHA256` | `875E2CFB2A72DD300F8AD8AEA675579A5C366CCAC2570B721253CA5D600A31EA`, mtime 18:52:59, identique avant/après campagne |
| Run A | `ai.exe` config production, 630 s, `ai_run8.err` | **330 o** = 3× `interop init`, 0 `[DDA] .* failed`, 0 `MapResources failed`, 0 `CUDA error`, 0 mismatch |
| Run B | idem, 630 s, `ai_run9.err` | **330 o**, comptages identiques à 0 |
| Sanitizer | `compute-sanitizer --tool memcheck --print-limit 30 ai.exe`, 75 s, `ai_run10_san.log` | **`ERROR SUMMARY: 0 errors`** ; `ai_run10_san.err` 330 o |
| Géométrie/inférence | sonde verbose 20 s, `ai_run8v.*` | `NetInput=640x640`, 3 buffers `(640,640)`, `step=7680`, `continuous=1`, `trt_gpu_submitted=2`, `cuda_map_failed=0` |
| Référence pré-fix | runs 6/7 sur `15abf108` | `411 o`, 1 `cudaGraphicsMapResources failed` par run -> critère **échoué** |
| Sanity prod courte | superviseur, 120 s `verbose=false` | stderr 330 o = 3× `interop init`, aucune autre ligne |
| Hygiène | `git diff --check` (chaque commit), `Select-String` ancien nom de test | vides / 0 occurrence ; arbre propre à chaque étape |
| État final | `git log -1` worktree principal | `main` sur `1b80db71` (merge PR #6), arbre propre |

Interprétation : 2 runs concordants + sanitizer 0 + sonde de géométrie = **mesuré** au sens
d'AGENTS.md. Les runs A/B sont en `verbose=false` ; l'inférence effective est prouvée par la
sonde sur le **même hash** de binaire (`HYPOTHÈSE` assumée de transposition, identique config
hormis `verbose`).

## 4. Reste et limites

**Recommandation merge PR #6 : SUIVIE.** J'ai recommandé le merge (gate DDA verte, ctest 9/9,
revue OK avec réserves soldées) ; le superviseur et l'utilisateur ont mergé PR #6 en
**`1b80db71`**. Merge et push restent, comme prévu, une décision utilisateur.

Limites assumées et non prouvées :
- **Aucun test unitaire** ne couvre la garde de géométrie du preprocess ni l'upscale 320->640 :
  `ctest` ne porte que sur le postprocess. Décision explicite de ne pas en ajouter dans cette
  campagne ; la garde n'est couverte que par les runs et le sanitizer.
- **Log des handles d'events** (`trt_detector.cpp:540-547`, hérité de `14821ddf`) conservé hors
  périmètre de la ronde finale : bénin (verbose, une fois par `initialize`), non corrigé.
- **3 commits de diagnostic conservés** dans l'historique (`effd6c82`, `cb60868a`, `14821ddf`)
  pour la traçabilité, avec leur nettoyage `fe58d124` ; l'historique n'a pas été réécrit.
- **Humanizer toujours gated OFF** : rien n'a été testé en jeu ; aucun claim d'efficacité.
- **YOLOv12 A/B** (v12n vs v11n vs v10n) non fait ; **bench e2e chiffré** (P50/P95/P99) non fait.
- **Presets / `vcpkg.json`** non validés au configure (`CMakePresets.json` + `vcpkg.json` non
  exercés dans cette campagne).
- Le log M1 n'est pas gaté sur `config.verbose` : en cas d'invalidation d'event, une ligne
  `[Detector] timing query failed: ...` apparaîtra en production (une seule fois par process).
  C'est voulu (trace d'anomalie), mais cela change l'invariant « stderr = 330 o » en présence
  d'une vraie défaillance.
- Le `detect()` sur un détecteur non initialisé rend `{}` silencieusement (revue Q3, réserve) :
  comportement inchangé, non traité.
- Preuve externe `docs/evidence/20261208-dda-interop/VERIFICATION.md` adoptée telle quelle,
  jamais réécrite.

**Suite** : T4 humanizer (activer les gates et mesurer en jeu, ou différer explicitement) et
T5 bench e2e (CSV avant/après), plus la mise à jour de `todo.md` à l'intégration.

# W2-officiel — Phase 3 : vérification officielle DDA sur le binaire `fe58d124`

Date : 2026-12-08, ~18:55–19:21. Repo principal `C:\Users\humax\Desktop\sunone` **lecture seule stricte**
(aucun build, commit, ni écriture). Aucun `ai.exe` d'autrui présent avant chaque run.
Travail fait uniquement dans des copies neuves sous `C:\Users\humax\Desktop\sunone-smoke`.

## Binaire contrôlé

- `build\cuda\Release\ai.exe` : taille **3 309 568 o**, mtime **2026-12-08 18:52:59**.
- SHA256 recalculé : `875E2CFB2A72DD300F8AD8AEA675579A5C366CCAC2570B721253CA5D600A31EA`
  -> **identique** à l'attendu. Hash revérifié en fin de campagne sur la source : inchangé, mtime inchangé
  (preuve de non-modification de la source).
- Config de production copiée telle quelle : `detection_resolution = 320`, `verbose = false`,
  `backend = TRT`, `capture_use_cuda = true`. L'engine est `640x640` -> c'est exactement le scénario
  du bug (frame 320x320, engine 640x640).

## Fichiers modifiés

AUCUN hors copies `sunone-smoke` + ce rapport.
Nouveaux artefacts (aucun log existant supprimé/écrasé) :
- copies : `sunone-smoke\dda_run8v\`, `sunone-smoke\dda_run8\`, `sunone-smoke\dda_run9\` (robocopy /E) ;
- logs neufs : `ai_run8v.log(6259 o)/.err(726 o)`, `ai_run8.log(207 o)/.err(330 o)`,
  `ai_run9.log(207 o)/.err(330 o)`, `ai_run10_san.log(319 o)/.err(330 o)`.
- Ce rapport : `C:\Users\humax\orca\workspaces\sunone\dda-verify\docs\dda-verify-report-phase3.md`.
Les logs antérieurs (`ai_run7.err` 411 o, `final_sanity.err` 330 o, `fix2123_san.log` 34950 o, etc.)
sont intacts.

## Commandes -> résultats

1. `Get-FileHash ...\Release\ai.exe -SHA256` -> `875E2CFB...A31EA` (match), mtime 18:52:59 (match). Exit 0.
2. `tasklist /FI "IMAGENAME eq ai.exe"` avant chaque run -> vide (0 process). Exit 0.
3. **Sonde verbose** : `robocopy Release dda_run8v /E` -> exit **1** (copie OK, hash copie = attendu) ;
   `verbose = false` -> `true` **dans dda_run8v seulement** ; `ai.exe` ~20 s (PID 13844, WS 2637 Mo)
   puis `taskkill /IM ai.exe /F` -> succès.
4. **Run A** : `robocopy Release dda_run8 /E` -> exit 1 ; config intacte (`verbose = false`) ;
   `ai.exe` lancé 18:58:02, PID 15192, **630 s** vivant (WS 2637,9 Mo) ; `taskkill /F` -> exit 0.
5. **Run B** : `robocopy Release dda_run9 /E` -> exit 1 ; config `verbose = false` ; hash copie = attendu ;
   `ai.exe` lancé 19:08:45, PID 28752, **630 s** vivant (WS 2637,5 Mo) ; `taskkill /F` -> exit 0.
6. **Sanitizer** : `compute-sanitizer --tool memcheck --print-limit 30 ai.exe` dans `dda_run8`,
   lancé 19:19:34, **75 s**, puis `taskkill /IM ai.exe /F` et `taskkill /IM compute-sanitizer.exe /F`
   (ce dernier déjà terminé à ce moment : « introuvable »). Aucun process résiduel après.
7. Re-hash source `ai.exe` en fin de campagne -> `875E2CFB...A31EA`, mtime 18:52:59 : source intacte.

## Preuve de géométrie (sonde `ai_run8v`, verbose — évidence, pas critère)

Fichier `sunone-smoke\ai_run8v.log`, ligne 23, byte~700 :
`[Detector] Initialized. ModelStatic=true, NetInput=640x640 (scale=0.5)`

Fichier `sunone-smoke\ai_run8v.err`, ligne 5, byte~487 (source 320x320, engine 640x640) :
`[Detector] preprocess geometry: engine w=640 h=640 frame cols=320 rows=320 newW=640 newH=640 gpuFloatBuffer rows=640 cols=640 step=7680 continuous=1 gpuResizedBuffer rows=640 cols=640 step=2048 gpuLetterboxTmp rows=640 cols=640 step=2048`

Lecture : les **trois** buffers de preprocess sont en `(640,640)` ; `step=7680 = 640*3*4` est cohérent
avec un `CV_32FC3` 640x640 (plus de `step=4096` du bug phase 2) ; `continuous=1` ; `newW/newH=640`.
`grep 'preprocess geometry mismatch'` = **0** ; `CUDA inference stream is unavailable` = **0**.

Inférence réellement atteinte et soumise au GPU (même log) : `trt_gpu_submitted=2`, `gpu_ok=2`,
`gpu_accumulated=2`, `cuda_map_failed=0`, `cuda_array_failed=0`, `cuda_copy_failed=0`
(ex. ligne 24, byte~772). Le pipeline 320->640 tourne donc sans faute sur la voie GPU.

## Comptages exigés (3 runs)

| Run | fichier .err | `[DDA] .* failed` | `cudaGraphicsMapResources failed` | `CUDA error` | `named symbol` | `illegal memory access` | `preprocess geometry mismatch` | `[DDA] interop init` |
|---|---|---|---|---|---|---|---|---|
| Run A | `ai_run8.err` **330 o** | 0 | 0 | 0 | 0 | 0 | 0 | **3** |
| Run B | `ai_run9.err` **330 o** | 0 | 0 | 0 | 0 | 0 | 0 | **3** |
| Sanitizer | `ai_run10_san.err` **330 o** | 0 | 0 | 0 | 0 | 0 | 0 | **3** |

- `ERROR SUMMARY` (sanitizer) : `========= ERROR SUMMARY: 0 errors`
  (`ai_run10_san.log` ligne 13, dernier bloc ; 1 ligne `ERROR SUMMARY`).
- `ai_run8.err` / `ai_run9.err` : exactement 3 lignes `[DDA] interop init ... region=320x320`,
  aucun autre contenu.
- `ai_run8.log` = `ai_run9.log` = 207 o (bannière de démarrage : Makcu, « Aimbot is started! »,
  bindings) ; aucun message d'erreur.

## Non fait

- Aucun build, `cmake`, `ctest`, ni `*.bat` (interdit par la tâche ; le build superviseur fait foi).
- Pas de run à `detection_resolution = 640` (hors périmètre ; changer la résolution déclenche un
  rebuild d'engine).

## Incertitudes

- HYPOTHÈSE : les runs A/B sont en `verbose = false`, donc pas de ligne géométrie dans leurs logs ;
  l'absence d'erreur + 10 min vivant + 2,6 Go ne prouvent pas à eux seuls que l'inférence a tourné.
  Elle est prouvée par la sonde verbose, **même binaire (hash identique) et même config sauf `verbose`**,
  qui atteint l'inférence GPU en < 20 s ; le comportement est jugé transposable à A/B.
- HYPOTHÈSE : sous memcheck (75 s), la fenêtre couvre le démarrage + au moins une partie du runtime,
  mais aucun compteur d'inférence n'est journalisé en `verbose = false`. Le critère mesuré reste
  `ERROR SUMMARY: 0 errors`, avec le target arrêté par `taskkill` (« Target application returned an
  error », même schéma que le run de référence `ai_run4_san640b` accepté).
- Le desktop capturé est statique : `gpu_ok` faible (frames identiques -> `gpu_timeout`), ce qui
  n'affecte pas la validité des critères d'erreur.

## Verdict-DDA

**DDA RESOLU** — 2 runs longs **concordants (mesuré)** + sanitizer, sur le binaire `fe58d124`
(hash vérifié) :

1. **Critère durée + erreurs** : Run A 630 s, Run B 630 s, tous deux **0** `[DDA] .* failed`,
   **0** `cudaGraphicsMapResources failed`, **0** `CUDA error` / `named symbol` / `illegal memory access`,
   **0** `preprocess geometry mismatch`, `.err` = 330 o = 3× `interop init` (attendu).
   (référence pré-fix : 411 o, 1 échec par run — run6/run7.)
2. **Critère sanitizer** : `compute-sanitizer --tool memcheck` 75 s -> `ERROR SUMMARY: 0 errors`.
3. **Critère géométrie/inférence** : sonde verbose -> `[Detector] Initialized ... NetInput=640x640`
   et buffers `(640,640)` (`gpuFloatBuffer`/`gpuResizedBuffer`/`gpuLetterboxTmp`), `step=7680`,
   `continuous=1`, `trt_gpu_submitted=2`, `cuda_map_failed=0`.

Aucune ligne contradictoire à citer : aucune occurrence d'erreur dans les 4 logs de critère.

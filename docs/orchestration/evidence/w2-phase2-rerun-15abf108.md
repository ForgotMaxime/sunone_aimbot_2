# W2 — Phase 2bis : rerun décisif sur le binaire fixé `15abf108`

Date : 2026-12-08 ~18:00-18:13. Repo principal en lecture seule ; logs NEUFS dans `sunone-smoke`.
Binaire validé : `build\cuda\Release\ai.exe`, link **2026-12-08 17:49:00** (postérieur à `15abf108`
@ 17:45:35), SHA256 `0828DAFE6B972B5E23913A1F5272DF10202B574A8D8A3422097E833913880C6A`.
Fix bien présent dans le binaire : chaîne `Preprocess buffer geometry does not match engine input`
présente, ancienne chaîne `would also capture foreign streams` absente ; `trt_detector.cpp.obj`
rebâti 17:48:54. Aucun `ai.exe` d'autrui ; runs bornés + `taskkill`.

## Fichiers modifiés
AUCUN (aucune source modifiée). Nouveaux artefacts uniquement :
`ai_run6.log/.err`, `ai_run7.log/.err`, `ai_run6_verbose.*`, `ai_run6_blocking.*`, `ai_run6_san.*`,
copies `sunone-smoke\dda_run6\`, `sunone-smoke\dda_run7\`.

## Commandes / résultats
- `tasklist /FI "IMAGENAME eq ai.exe"` -> aucun avant chaque run.
- `robocopy build\cuda\Release dda_run6|dda_run7` -> exit 1 (copie OK).
- Run6 (`dda_run6`, 17:50:53 -> 18:01:00, ~10 min 07) -> `ai_run6.err` **411 o** :
  3x `interop init`, **1** `cudaGraphicsMapResources failed`, **0** sticky, 0 autre `[DDA] .* failed`.
- Run7 (`dda_run7`, 18:02:46 -> 18:12:47, ~10 min 01) -> `ai_run7.err` **411 o**, **1** Map failed,
  **0** sticky. Identique au bit près à run6 (et à run3/run4 pré-fix).
- `CUDA_LAUNCH_BLOCKING=1` (12 s) -> `[Detector] preprocess kernel launch error:
  an illegal memory access was encountered` PUIS le Map échoue -> la faute est le lancement de
  `hwc_to_chw_norm`, pas le Map.
- `compute-sanitizer --tool memcheck` sur le binaire fixé -> `ERROR SUMMARY: 6939 errors`, toutes
  `Invalid __global__ read ... hwc_to_chw_norm_kernel` ; même signature qu'avant : buffer source
  ~320 lignes / pitch 4096 o (1 310 720 o) lu par un noyau ~640x640 (bx=34/35, by=19, y=319).
- Verbose binaire fixé -> `ModelStatic=true, NetInput=640x640 (scale=0.5)`,
  `Allocated 4915200 bytes for input images`, `cuda_map_failed=1`.

## Non fait
- Aucun build/ctest local (interdit/ impossible : modules absents du worktree ; le build superviseur fait foi).
- Contrôle `detection_resolution=640` non refait (déclenche un rebuild d'engine, inférence non atteinte en 30 s).
- Fix non appliqué (BLOCKED).

## Incertitudes
- HYPOTHÈSE : la garde `preProcess` ne lève pas (le noyau est lancé) donc `gpuFloatBuffer.rows/cols`
  valent bien `(h,w)=640`, mais l'allocation/pitch effectifs restent ceux d'un `CV_32FC3` 320x320
  (step 4096) ; le `create(h,w)` de `15abf108` n'a donc pas corrigé la géométrie réelle.
  Cause exacte (create inopérant ? buffer secondaire 320x320 ? métadonnées incohérentes ?) non tranchée.

## Verdict-DDA
**BLOCKED — FIX `15abf108` NON VÉRIFIÉ.** 2 runs concordants (run6, run7) sur le binaire fixé
échouent avec le même `[DDA] cudaGraphicsMapResources failed` (411 o), et la faute device reste
`hwc_to_chw_norm_kernel` (OOB read). Le fix ne corrige pas la géométrie effective.

## Options (1 tour)
1. Build instrumenté : logger au 1er `preProcess(GpuMat)` `w,h`, `gpuFloatBuffer.{rows,cols,step}`,
   `gpuResizedBuffer.{rows,cols,step}`, `frame.cols/rows` + si la branche `create` s'exécute ; 10 s suffisent.
2. Fix structurel : lancer `launch_hwc_to_chw_norm` avec `gpuFloatBuffer.cols/rows` (géométrie réelle
   du buffer) après remplissage, + `CV_Assert(gpuFloatBuffer.step >= cols*12)`, pour rendre tout
   dépassement impossible par construction.
3. Vérifier qui alloue le `CV_32FC3` 320x320 (exactement `create(320,320)`) : buffer/path secondaire,
   ou create inopérant car rows/cols déjà 640 mais allocation 320.

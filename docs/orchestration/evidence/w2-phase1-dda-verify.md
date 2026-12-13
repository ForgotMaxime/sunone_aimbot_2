# W2 — Verdict DDA (ciaGraphicsMapResources / illegal memory access)

Date : 2026-12-08. Repo : `C:\Users\humax\Desktop\sunone` (lecture seule).
Workspace : `C:\Users\humax\orca\workspaces\sunone\dda-verify`, branche `ForgotMaxime/dda-verify`
(HEAD `607c9d9e`, identique à `fix/cuda-build-cxx20`).

## Fichiers modifiés
- Code : **AUCUN** (aucune modification de source, aucun commit).
- Artefacts créés hors dépôt (nouveaux, aucune preuve écrasée) :
  - `C:\Users\humax\Desktop\sunone-smoke\ai_run4.log` / `ai_run4.err`
  - `ai_run4_verbose.log` / `.err`
  - `ai_run4_san.log` / `.err` (compute-sanitizer, run 320)
  - `ai_run4_san2.log` / `.err` (compute-sanitizer, 600 erreurs)
  - `ai_run4_san640*.log` / `.err` (contrôle 640 : NON valide, cf. Incertitudes)
  - `gpu_probe.cpp` / `gpu_probe.exe` (sonde OpenCV GpuMat, lecture seule du dépôt)
  - copies de travail `sunone-smoke\dda_run4\` (binaire + DLL + models)

## Commandes
- `tasklist /FI "IMAGENAME eq ai.exe"` -> PID 12136 présent à 17:25:04, **sorti proprement** avant 17:26
  (aucun évènement Application Error/1000 pour ai.exe). Jamais tué par moi.
- `smoke_dda.exe 320 320 60` -> `SMOKE done ok=1/60 cudaFails=0`, exit 0 (frame 0 Captured, puis Timeout).
- `race_capture.exe threadlocal nonblocking` -> `mapOk=25 mapErr=0 firstErr=0`
  ; `global nonblocking` -> code 900 ; `threadlocal blocking` -> code 906. Exit 0.
- Run4 (`dda_run4\ai.exe`, 10 min, moteur 4d85f 640 déjà caché) -> exit 0 après `taskkill`,
  stderr = 411 octets identiques à run3 : 3x `interop init` + 1x
  `[DDA] cudaGraphicsMapResources failed: an illegal memory access was encountered`,
  0 ligne `sticky`, puis plus rien (capture GPU désactivée, fallback CPU).
- `compute-sanitizer --tool memcheck ai.exe` -> 17 643 erreurs, toutes :
  `Invalid __global__ read of size 4 ... at hwc_to_chw_norm_kernel ... out of bounds`
  (2e passe `--print-limit 600` : 25 803 erreurs, même noyau). Exit non-zéro du binaire sous sanitizer.
- Run verbose (`verbose=true`) -> `Allocated 4915200 bytes for input images`,
  `Allocated 168000 bytes for output output0`, `ModelStatic=true, NetInput=640x640 (scale=0.5)`,
  `cuda_map_failed=1`.
- `gpu_probe.exe` (même OpenCV 4.13) -> `640x640 FC3 step=7680 total=4915200` ;
  `320x320 FC3 step=4096 total=1310720` ; `640x640 UC3 step=2048 total=1310720`.
- `ctest --test-dir build/cuda` -> **non exécuté** (aucune source modifiée ; pas de build tree dans mon
  worktree ; lancer ctest écrirait dans le worktree principal, interdit en écriture).

## Verdict-DDA
**Cause PROUVÉE :** l'erreur DDA est un **symptôme**, pas un bug d'interop D3D11/CUDA.

- Faute device réelle : lecture hors bornes dans `hwc_to_chw_norm_kernel`
  (`sunone_aimbot_2/detector/cuda_preprocess.cu:11`, indexation ligne 16), lancé depuis
  `sunone_aimbot_2/detector/trt_detector.cpp:890-896`.
- Géométrie mesurée : le noyau est lancé en **640x640** (dims moteur TRT) alors que le buffer source
  flottant est un **320x320 `CV_32FC3`** (pitch 4096 o, taille 1 310 720 o — signature exacte du
  sanitizer et de la sonde OpenCV). Le noyau lit donc au-delà de l'allocation (threads y=319..,
  x>=~342).
- Propagation : l'erreur `illegal address` est **collante au contexte CUDA**. Le thread d'inférence
  l'avale (`[TRT]` silencieux via NodeVision::reportError) ; le premier appel CUDA du thread de
  capture est `cudaGraphicsMapResources` (`capture/duplication_api_capture.cpp:632`) qui la remonte
  -> message `[DDA]` trompeur. Le probe `cudaGetLastError()` pré-Map (ligne 625) est aveugle car
  l'erreur est per-thread, d'où l'absence de ligne `sticky`.

Hypothèses tranchées :
- (a) résidu de capture Global : **RÉFUTÉE**. `grep` : seul `cudaStreamCaptureModeThreadLocal`
  subsiste (`trt_detector.cpp:217`) ; probe `race_capture` : ThreadLocal+NonBlocking 25/25 OK,
  Global=900, Blocking=906.
- (b) faute collante d'un noyau : **CONFIRMÉE**, noyau identifié = `hwc_to_chw_norm_kernel`.
- (c) mismatch profil/engine : **CONFIRMÉE** comme origine (engine 640 vs buffer prétraitement 320).

Preuves concordantes : smoke DDA seul 0 `Cuda*Failed` ; 2 runs app identiques (run3 17:22 + run4 10 min) ;
sanitizer ne trouve **aucune autre** faute device ; probe OpenCV confirme la géométrie.

## Statut fix
- **Non appliqué / non vérifié.** Aucune branche `fix/dda-map-fault`, aucun commit, aucun rebuild,
  aucun ctest, aucun run de validation post-fix.
- Fix recommandé (une ronde) : dans `preProcess(const cv::cuda::GpuMat&)` (`trt_detector.cpp:822`),
  aligner la taille des buffers sur **les mêmes** `(w,h)` que le lancement du noyau :
  `gpuResizedBuffer.create(h,w,CV_8UC3); gpuFloatBuffer.create(h,w,CV_32FC3);` juste après la lecture
  de `context->getTensorShape`, + garde `CV_Assert(gpuFloatBuffer.rows==h && gpuFloatBuffer.cols==w)`
  avant `launch_hwc_to_chw_norm`. Idem chemin CPU (`cpuResizedBuffer`/`cpuFloatBuffer`).
  Puis rebuild VsDevCmd, ctest 9/9, rerun >=10 min, attendu 0 `MapResources failed`.

## Non fait
- Fix + rebuild + ctest 9/9 + rerun post-fix : non exécutés (worktree non configuré, modules
  `opencv`/`TensorRT` absents du worktree, et origine exacte du buffer 320 à re-vérifier).
- Run5 (2e run identique) : non exécuté ; run3 (préexistant) + run4 (le mien) sont déjà 2 runs
  concordants au bit près (411 o).
- Aucune tentative de kill de PID 12136 (sorti seul).

## Incertitudes (HYPOTHÈSE)
- **Anomalie de provenance** : le source HEAD (`trt_detector.cpp:487-488`) crée les buffers avec
  `create(h,w)` où `h=w=640` (engine), et le désassemblage de `trt_detector.cpp.obj` confirme
  `GpuMat::create(rows=r13d, cols=r12d, type)` puis `convertTo` vers `gpuFloatBuffer` ; or l'exécution
  montre un buffer 320x320. L'identité binaire<->source HEAD n'est donc **pas prouvée sémantiquement**
  malgré des mtimes cohérents (sources <= 17:18:48). À re-vérifier sur un rebuild propre (sccache ?
  objet/chemin incohérent). HYPOTHÈSE : le binaire linké contient une variante dimensionnant le
  prétraitement sur la résolution d'inférence (320) au lieu des dims moteur (640).
- Contrôle `detection_resolution=640` : NON valide — il déclenche un **rebuild d'engine** (cache key
  différente) ; l'inférence n'a pas démarré en 30 s, donc `ERROR SUMMARY: 0` ne prouve rien.
- La correction exacte dépend de l'origine ci-dessus ; d'où pas de fix à l'aveugle.

## Provenance (message superviseur F1/F2, 2026-12-08)
- Main worktree HEAD = `89588229140b791e640c9a7eb04a35da3a07e17f` (docs superviseur), `607c9d9e` est ancêtre.
- Blobs HEAD == worktree == contenu `607c9d9e` pour les 5 fichiers DDA/TRT :
  - `trt_detector.cpp` 2f8bd92a18adb560ba13e683f9f51056a5575bce (mtime 17:17:37)
  - `cuda_preprocess.cu` 3962f975a5b5af7dcc1db2f965e692376511a13f (mtime 11/11 00:28:03)
  - `postProcess.cpp` 0e4fea4a8d9e00d560bac747a5d6cf461a8bcde9 (mtime 17:13:42)
  - `duplication_api_capture.cpp` c2987f3d14b5f29716843bd0e39de1ca802863ab (mtime 11/11 13:35:47)
  - `nvinf.cpp` 78b75ec24b284575af3638eee70c3402eaccf3cb (mtime 11/11 13:24:07)
- `ai.exe` SHA256 3FA855EF2F10ABBA4A237734B6F5F68C5DA87A9E0076A386E8CDDD6636FE9C38, link 2026-12-08 17:18:48 (> mtime source max 17:17:37).
- Engine 4d85f SHA256 9D78A8F1F3C90D275D053667262002988348ED759D16CABBE657DF6F82CAB86C.
- Constat : identité *textuelle* établie, mais la géométrie runtime (buffer 320x320) contredit le source `create(h,w)`=640
  -> rebuild propre sans sccache requis pour trancher (objet `trt_detector.cpp.obj` linké 17:18:47).

## F1 / F2 (décisions superviseur)
- F1 : le probe `cudaGetLastError()` pré-Map est INVALIDE comme preuve (per-thread + clear). Le verdict ne s'appuie
  PAS dessus : la preuve est compute-sanitizer (thread d'inférence), qui désigne `hwc_to_chw_norm_kernel`. L'absence de
  ligne `sticky` n'est utilisée que pour dire "pas d'erreur visible côté thread capture", jamais comme innocence.
- F2 : aucun revert. `a83bacf2` (ThreadLocal) et NonBlocking conservés. Le commentaire `trt_detector.cpp:213-216`
  ("Global ... would also capture foreign streams") est inexact : Global *interdit* les appels unsafe des autres
  threads (probe `race_capture global nonblocking` -> code 900 = opération non permise), il ne les capture pas.
  Correction de commentaire proposée, non appliquée pour préserver l'identité binaire<->source (à faire au rebuild).

W-fix2 — ronde `fix/dda-preprocess-geom2` (édition + commit, SANS build)

Fichiers modifiés
- sunone_aimbot_2/detector/trt_detector.cpp — seul fichier touché (53 insertions, 2 suppressions).
  * +`#include <sstream>` (l.25) pour composer le message d'exception.
  * +flag one-shot `static std::atomic<bool> preprocessGeometryLogged{false}` (l.42-44),
    à côté du `static bool error_logged` existant (même convention fichier).
  * instrumentation derrière `config.verbose`, une seule fois par process, placée APRÈS
    `convertTo` (donc sur l'état réellement vu par le noyau), l.905-924 : engine `w/h`,
    `frame.cols/rows`, `newW/newH`, `gpuFloatBuffer.rows/cols/step/isContinuous()`,
    `gpuResizedBuffer.rows/cols/step`, `gpuLetterboxTmp.rows/cols/step`, sur `std::cerr`
    (convention des diagnostics `[Detector]` du fichier, cf. l.965).
  * garde (a) l.926-949 : après letterbox + `convertTo`, exige
    `cols == w && rows == h && step >= (size_t)w*3*sizeof(float) && isContinuous()`,
    sinon `throw std::runtime_error` contenant toutes les valeurs mesurées.
  * passage (b) l.951-958 : le noyau reçoit `gpuFloatBuffer.cols/rows` et non plus `w/h`.
- Aucune modification de `cuda_preprocess.cu` (justification en « Non fait »).
- Aucun test, CMake, doc, `todo.md`, `tests/**`, `modules/**` touché (`git status` propre).

Commandes (VÉRIFICATION SANS BUILD — build non exécuté)
- `git rev-parse --short fix/cuda-build-cxx20` -> 15abf108 (exit 0)
- `git rev-parse --abbrev-ref HEAD` -> fix/dda-preprocess-geom2 (exit 0)
- `git rev-parse --short HEAD` -> 15abf108 avant édition, 85a0b82d après commit (exit 0)
- `git status --porcelain` -> vide avant et après commit (exit 0)
- `git diff --stat` -> `1 file changed, 53 insertions(+), 2 deletions(-)` (exit 0)
- `git diff --check` -> aucune sortie, exit 0
- `git show --check HEAD` -> aucune sortie, exit 0
- Relecture croisée par `Select-String` des loci touchés (grep ci-dessous, extraits) :
  `gpuFloatBuffer.create` l.496 et l.857 ; `Preprocess buffer geometry` l.858 ;
  `requiredStep` l.929/931/940 ; `launch_hwc_to_chw_norm` l.952 ; `gpuFloatBuffer.cols,`
  l.956 ; seul call-site du noyau = trt_detector.cpp:952 (aucun autre dans le dépôt).
- Aucun `cmake`/`ctest`/`*.bat`/`ai.exe` lancé : `build non exécuté`, `PASS` jamais écrit.

Non fait
- Pas de build ni d'exécution (contrainte d'environnement : `modules/opencv` et
  `modules/TensorRT-*` gitignorés, absents du worktree — vérifié : `Test-Path
  sunone_aimbot_2/modules/opencv` -> False).
- Pas de garde défensive dans `cuda_preprocess.cu`. Le noyau a un unique call-site
  (trt_detector.cpp:952) et l'appelant garantit désormais `step >= cols*12` et passe
  `cols/rows` ; un clamp silencieux dans le noyau n'ajouterait aucune borne et
  masquerait un futur bug d'appelant (échec silencieux au lieu d'exception explicite).
  Le dépassement est rendu impossible par construction côté appelant, pas par un no-op
  caché côté device.
- Pas de test ajouté/modifié/affaibli : aucun test ne couvre `preProcess(GpuMat)` (chemin CUDA).

Incertitudes / HYPOTHÈSE
- HYPOTHÈSE (fortement étayée, source OpenCV non lisible ici) : `cv::cuda::GpuMat::create`
  alloue un buffer « pitché » (`cudaMallocPitch`/alignement), donc `step` peut dépasser
  `cols*3*sizeof(float)`. `sunone_aimbot_2/modules/opencv` est gitignoré et absent du
  worktree, je n'ai pas pu lire `cuda_gpu_mat.cpp`. Preuve indirecte issue du log :
  1 310 720 = 320 × 4096 alors que 320 × (320×12=3840) vaudrait 1 228 800 ; 4096 = 3840
  arrondi à 512 o ⇒ pitch. Corollaire assumé : sur un moteur de largeur 320, la garde
  `isContinuous()` JETTE (step 4096 ≠ 3840) ; c'est la strictness demandée par la
  consigne, et `(b)` rend ce cas mémoire-sûr, donc `isContinuous()` est une exigence de
  diagnostic, pas une condition de sécurité mémoire. À trancher par le superviseur si le
  run suivant montre un rejet systématique.
- HYPOTHÈSE non tranchée : avec la garde 15abf108 (l.856-858) en place, un même appel ne
  peut pas passer `cols == w` puis lancer le noyau avec une autre largeur (l.905/952
  passaient la même variable `w`, et un `create(320, 544)` allouerait ≥ 320×6528 o). Or le
  log donne grid.x=35 (donc `width ≥ 545`) et une allocation de 320 lignes × 1024 floats.
  Trois lectures possibles, aucune prouvée : (i) le binaire sanitizé ne contenait pas le
  realign de 15abf108 ; (ii) l'allocation citée n'est pas `gpuFloatBuffer` (autre objet
  de même forme) ; (iii) mutation concurrente du même `TrtDetector` — aucune trace d'un
  tel chemin : `detect` (l.611) → `inferGraphFrame` (l.619) → `preProcess` (l.826) est
  appelé sur le seul `inferenceThread` (l.676), un détecteur par `nodeKey` (l.705).
  L'instrumentation ajoutée (rows/cols/step imprimés) tranchera au prochain run.
- Risque : `isContinuous()` + `step >= w*12` rejettent tout buffer pitché ; le symptôme
  pour l'utilisateur devient une exception `preprocess geometry mismatch: ...` capturée
  par `inferenceThread` (l.687 try) et remontée par `NodeVision::reportError`, au lieu
  d'un accès illégal. C'est un progrès de diagnostic, PAS une preuve de correction du
  bug `cudaGraphicsMapResources`.
- Les valeurs `cols` exactes du buffer fautif (320 ? 340 ? 341 ?) ne sont pas imprimées
  dans le log sanitizer ; seule la contrainte `cols ≤ 341` (step 4096) est démontrable.
  Le calcul d'offset est reproduit : 319×1024 + 544×3 = 328 288 floats = 1 313 152 o,
  + 8 o (p[2]) = 1 313 160 o ; dépassement = 2 440 o (la consigne dit 2 441, écart de 1 o
  d'arrondi, sans conséquence).
- `git rev-parse --short fix/cuda-build-cxx20` = 15abf108 = base de la branche : base
  inchangée, pas de fetch, pas de push, aucun autre worktree touché.

Divergences géométrie (liste exhaustive fichier:ligne + ce que chaque locus peut produire)
1. trt_detector.cpp:839-844 — `w,h` viennent de `context->getTensorShape(inputName)`
   (moteur dynamique : la shape courante, pas forcément celle de l'init).
2. trt_detector.cpp:495-496 — buffers créés à l'init depuis `inputDims` : géométrie figée
   à l'initialisation, donc périmable si la shape du contexte change après coup (seul
   autre `setInputShape` : l.411, dans la même `initialize`, avant ces lignes).
3. trt_detector.cpp:856-858 — realign/guard 15abf108 : ne compare QUE `rows/cols`, pas
   `step`, pas `isContinuous()`. Un GpuMat aux bonnes dims mais au step pitché passe.
4. trt_detector.cpp:864,868 — `cvtColor` (BGRA/GRAY→BGR) alloue `gpuFrameBuffer`, dont le
   step est un pitch propre ; n'entre pas dans le noyau (source seulement).
5. trt_detector.cpp:890 — `gpuResizedBuffer.setTo` remplit selon les rows/cols du buffer
   lui-même, pas selon `w/h`.
6. trt_detector.cpp:893 — `cv::cuda::resize` dimensionne `gpuLetterboxTmp` en
   `(newH,newW)` : step pitché possible, indépendant de `w*3`.
7. trt_detector.cpp:894-897 — ROI letterbox : clamp à `(0,0,w,h)` puis source
   `Rect(0,0,roi.w,roi.h)` de `gpuLetterboxTmp` ; géométrie bornée (`roi.w ≤ newW`,
   `roi.h ≤ newH`) mais `lround(padX/padY)` peut décaler le contenu d'1 px.
8. trt_detector.cpp:903 — `convertTo` crée la cible depuis les dims de `gpuResizedBuffer`,
   PAS depuis `w/h` : c'est le point où `gpuFloatBuffer` hérite d'une géométrie
   potentiellement différente de celle passée au noyau.
9. trt_detector.cpp:929-949 — nouvelle garde : seul locus qui peut désormais jeter.
10. trt_detector.cpp:952-958 — paramètres du noyau : `width/height` étaient `w/h`
    non vérifiés (avant ce commit) ; maintenant `cols/rows` vérifiés l.930.
11. cuda_preprocess.cu:31-32 — `grid` dérivé de `width/height` : définit l'ensemble des
    `(x,y)` exécutés.
12. cuda_preprocess.cu:34 — `stepFloats = srcStepBytes/4` : si l'appelant passait
    `step < width*12`, les lignes se chevauchent (pas d'OOB en soi, mais lecture hors
    ligne logique).
13. cuda_preprocess.cu:16 — `srcHwc + y*srcStepFloats + x*3` : lecture. Bornée si
    `x ≤ cols-1`, `y ≤ rows-1`, `step ≥ cols*12`, `height ≤ rows`.
14. cuda_preprocess.cu:18-20 — écritures `dstChw[k*hw + idx]`, `hw = height*width` :
    bornées si `3*height*width ≤ taille du binding moteur` (= `c*h*w`, `c==3` exigé
    l.846-847).

Point de contrôle — pourquoi `gpuFloatBuffer.cols/step` peut ne pas correspondre aux dims
du contexte, alors que l'init (l.495-496) et la garde (l.856-858) utilisent les mêmes
dims : (a) `step` diffère légitimement par le pitch d'allocation (HYPOTHÈSE ci-dessus,
mesure 4096 vs 3840/4080) ; (b) `cols` ne peut PAS différer de `w` dans un appel
séquentiel — la contradiction log/15abf108 est donc hors du chemin de code actuel
(HYPOTHÈSE (i)/(ii)/(iii) ci-dessus), et non un trou que la lecture du code actuel permet
de désigner. Ce que je peux affirmer par lecture : `gpuResizedBuffer` est bien `(h,w)`
au `setTo` (l.852-858 puis 890), la ROI letterbox est clampée (l.892-897), et le seul
endroit où un `gpuFloatBuffer` peut prendre un `cols/step` différent de `w` est
l.903 (cible créée depuis la source) combiné à un `step` pitché à l'allocation — c'est
précisément ce que la nouvelle garde rend impossible à lancer.

Point de contrôle — borne par construction du noyau : avec `width = cols`, `height = rows`,
`stepFloats = step/4` et `step ≥ cols*12`, l'indice maximal lu est
`(rows-1)*stepFloats + (cols-1)*3 + 2 ≤ rows*stepFloats - 1`, soit strictement
`< rows*step/4` floats = taille de l'allocation (pitch comprise). Les écritures
`dst` sont bornées par `3*rows*cols = c*h*w` (taille du binding, `c==3`). Test numérique
sur les valeurs du log (cols=320, rows=320, step=4096) : la garde rejette AVANT le noyau
(`step=4096 ≥ 3840` mais `isContinuous()` faux), et si l'on ne gardait que la borne
d'indice, `x ≤ 319` donnerait 319×1024+319×3+2 = 327 679 < 327 680 floats ⇒ à la limite
exacte, jamais au-delà.

Commit
- branche `fix/dda-preprocess-geom2`, commit local `85a0b82d` (parent 15abf108),
  message : `fix(preprocess,trt): bound hwc_to_chw geometry and log buffer layout`.
  Un seul commit, non pushé, `git status` propre.

Verdict-auto
- `git diff --check` = 0 (sortie vide) : oui (avant commit) et `git show --check HEAD` = 0.
- relecture croisée faite : oui (grep des loci ci-dessus, un seul call-site noyau confirmé).

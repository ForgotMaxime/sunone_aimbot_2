# Rapport — sccache et OpenCV allégé (2026-12-14, TASK 3 + 4)

Branche `perf/cuda-arch-and-latency-gate`. Aucun push, aucun merge, aucun
admin, aucun service, aucun driver. Rien n'a été installé hors du profil
utilisateur.

## TASK 3 — sccache 0.21.0 (sans admin)

### Installation vérifiée

| Étape | Résultat |
|---|---|
| Release | `v0.21.0`, `sccache-v0.21.0-x86_64-pc-windows-msvc.zip`, 10 670 148 o |
| sha256 publié | `1a2b19e68170ce500784a9d252c2a63eeca37fe5649bccb6a6bc681072241a34` |
| sha256 calculé | identique (majuscule/minuscule près) |
| Emplacement | `%LOCALAPPDATA%\Programs\sccache\sccache.exe` |
| `--version` | `sccache 0.21.0` |
| PATH machine | **non modifié** (le preset pointe le chemin complet) |

### Câblage

`CMakeLists.txt` : `find_program(AIMBOT_SCCACHE_PROGRAM … HINTS
"$ENV{LOCALAPPDATA}/Programs/sccache")` alimente
`CMAKE_C/CXX/CUDA_COMPILER_LAUNCHER`. Nouveau preset `cuda-release-cached`
(`build/cuda-sccache`) : `AIMBOT_USE_SCCACHE=ON`,
`CMAKE_MSVC_DEBUG_INFORMATION_FORMAT=Embedded`, `BUILD_TESTING=ON`. Le preset
par défaut reste `cuda-release` : le comportement par défaut ne change pas.

### Temps de build (même arbre `build/timing`, effacé avant chaque run)

| Sans launcher | 122,2 s | 170,5 s | 154,2 s | médiane 154,2 s |
|---|---|---|---|---|
| sccache, cache froid | 143,8 s | — | — | 112 misses, 0 hit |
| sccache, cache chaud | — | 3,1 s | 3,2 s | 112 hits, 99,1 % |

Stats cumulées après 3 builds : 339 compilations exécutées, 224 hits (66,7 % —
le froid pèse), `Cache size 24 MiB`, `Average compiler 0,38-0,44 s`.
nvcc est bien caché : `Cache hits (CUDA) 1`, `(CUDA (Device code)) 1`,
`(PTX) 1`, `(CUBIN) 1` par build chaud. `Non-cacheable compilations 1` par
build (une étape, constante).

**Le chiffre à citer est le ratio froid → chaud : 143,8 s → 3,1 s (99,1 % de
hits, nvcc/CUBIN/PTX inclus, binaire identique au désassemblage).** Les temps
absolus (122-170 s sans launcher, 143,8 s à froid avec) sont au niveau du bruit
et ont été pris à parallélisme non plafonné : ils ne se comparent pas à un
build `-j 6` et ne servent pas d'argument. Le ratio, lui, est robuste.

### Identité du binaire et PDB

- `ai.exe` = 3 316 224 octets dans les 6 builds.
- SHA256 de la **désassemblée** (`dumpbin /disasm:nobytes`) identique dans les 6
  builds : `E5C4F5E4A104F3B775AA0AC7777995B95538A497E90CF159DEDF5192E9C04ACD`
  (le hash du fichier PE, lui, bouge à cause de l'horodatage PE — c'est
  pourquoi la comparaison porte sur le code).
- `ctest` 9/9 (exit 0) sur l'arbre construit par sccache.
- PDB : avec `Embedded` il n'y a **aucun `.pdb` séparé** ; les objets et l'exe
  portent leurs infos de debug, donc « PDB manquant » ne peut pas arriver.
  C'est exactement le prérequis demandé pour que le cache MSVC fonctionne.

### Ce qui a raté avant d'aboutir (dit, pas caché)

Deux premiers essais ont été invalidés par un bug de mon harnais PowerShell
(`-DAIMBOT_USE_SCCACHE=$flag` en jeton nu : la variable n'est pas expansée,
CMake recevait la chaîne littérale `$flag`, donc sccache restait actif). Les
chiffres ci-dessus viennent du harnais corrigé (concaténation explicite,
`rd /s /q` entre chaque run, cache effacé avant la phase sccache). Les nombres
des essais ratés sont jetés.

## TASK 4 — OpenCV allégé, install séparée

### Modules réellement utilisés (grep sur `sunone_aimbot_2`)

`cv::cuda::{cvtColor, resize}` + `GpuMat/Stream` (cudaimgproc, cudawarping,
core), `cv::{resize, cvtColor, split, subtract, compare, countNonZero,
findNonZero, normalize, boundingRect, rectangle, circle, line, dilate,
getStructuringElement, applyColorMap}` (core/imgproc), `imread/imwrite/imdecode`
(imgcodecs), `cv::VideoCapture` + `CAP_*` dans `capture/virtual_camera.cpp`
(videoio). **Zéro `cv::dnn`**, zéro `imshow/namedWindow` (highgui), zéro
`cv::cuda::` arithmétique. CMake a ajouté `highgui` et `cudev` comme
dépendances : `BUILD_LIST=highgui,cudev,core,imgproc,imgcodecs,videoio,cudaarithm,cudaimgproc,cudawarping`.

### Build (prefix neuf, l'install vivante n'a pas été touchée)

```
tools/build_opencv_cuda.ps1 -DisableCuDNN -SkipDownload -CudaArchBin 8.6
  -BuildList "core,imgproc,imgcodecs,videoio,cudaarithm,cudaimgproc,cudawarping"
  -OpenCvBuildDir build/ocv-cuda-slim -InstallPrefix build/ocv-cuda-slim/install
```

| Mesure | Valeur |
|---|---|
| configure + build + install | 277 s (configure ~33 s, build ~244 s, 826 étapes) |
| `opencv_world4130.dll` avant | 245 663 232 o |
| `opencv_world4130.dll` après | **113 814 016 o** (−131 849 216 o, −53,7 %) |
| `WITH_CUDNN` / `OPENCV_DNN_CUDA` | `OFF` / `OFF` |
| `CUDA_ARCH_BIN` | `8.6` |
| Ancienne install | inchangée (245 663 232 o, mtime 11/11 01:07:35) |

La durée du build OpenCV d'origine n'est pas disponible : son arbre de build
avait été nettoyé avant la campagne. Je ne peux donc pas comparer les durées,
seulement donner celle du build allégé.

### A/B côté application

Premier essai : échec au lien/compile de `trt_detector.cpp`
(`opencv2/dnn.hpp` introuvable — include mort, `cv::dnn` n'a **aucun** usage).
Correction minimale : suppression de la ligne 13 de
`sunone_aimbot_2/detector/trt_detector.cpp`. L'arbre par défaut a été
reconstruit après ce retrait (16,7 s, exit 0) et `ctest` 9/9.

| Arbre | configure | build | ctest |
|---|---|---|---|
| `build/cuda-slim` (`-DAIMBOT_OPENCV_CUDA_ROOT=build/ocv-cuda-slim/install`) | 9,5 s, exit 0 | 67,6 s, exit 0 | 9/9, exit 0 |

### Non-régression fonctionnelle

1. **Sonde OpenCV, 500 itérations** (`build/probe/opencv_probe.cpp`, compilée
   deux fois, une par install) : `imread`, `resize` CPU, `cvtColor` CPU,
   `split`, et le trajet GPU `upload → cv::cuda::resize → cv::cuda::cvtColor →
   download`. CRC32 identique à chaque frame contrôlée et agrégat identique :
   **`9db0233b`** dans les deux cas. Les opérations que l'app utilise donnent
   les mêmes octets.
2. **500 frames avec le détecteur** (`--bench-e2e --bench-runs 500`) : 3 paires
   alternées `slim`/`old`. `total p99` : slim 5,354 / 3,989 / 5,330 ms contre
   old 3,980 / 3,866 / 3,818 ms ; `p50` slim 2,886 / 2,530 / 2,663 contre old
   2,591 / 2,541 / 2,505. **Aucun gain de latence** ; le slim est même un peu
   au-dessus en p99 dans 2 paires sur 3, à l'intérieur du bruit de cet hôte.
3. `last_detections = 0` dans les deux cas : la frame du banc est synthétique
   et ne produit aucune boîte. **Les boîtes ne sont donc pas comparées** — voir
   « Non fait ».

## TASK 5 — slim reproductible par le script

`tools/build_opencv_cuda.ps1` porte maintenant le profil slim, plus un artefact
local :

| Paramètre | Défaut | Effet |
|---|---|---|
| (aucun) | slim | `WITH_CUDNN=OFF`, `OPENCV_DNN_CUDA=OFF`, `BUILD_LIST=core,imgproc,imgcodecs,videoio,cudaarithm,cudaimgproc,cudawarping` (CMake ajoute `highgui`, `cudev`) |
| `-FullOpenCv` | — | tous les modules, cuDNN activé (comportement précédent) |
| `-FullOpenCv -DisableCuDNN` | — | tous les modules sans cuDNN (utile ici : le SDK cuDNN n'est pas installé) |
| `-MaxCpuCount` | **6** | plafonne Ninja ; 16 threads laissaient ~3 Go libres, `-j 6` reste au-dessus de 8 Go |
| `-BuildList` | liste slim | liste explicite si besoin |

`tools/build_cuda.ps1` (donc `build_cuda.bat`) expose `-OpenCvFull` pour revenir
au profil complet sans appeler le script à la main.

Preuve par `-DryRun` (aucune compilation) :

```
Profile: slim (cuDNN off, DNN-CUDA off, BUILD_LIST='core,imgproc,imgcodecs,videoio,cudaarithm,cudaimgproc,cudawarping')
cmake ... -DBUILD_LIST=highgui,cudev,core,imgproc,imgcodecs,videoio,cudaarithm,cudaimgproc,cudawarping ... -DWITH_CUDNN=OFF -DOPENCV_DNN_CUDA=OFF
cmake --build ... --parallel 6
```

et pour `-FullOpenCv -DisableCuDNN` : `Profile: FULL OpenCV (cuDNN off, every
module)`, aucun `-DBUILD_LIST`, `-DWITH_CUDNN=OFF -DOPENCV_DNN_CUDA=OFF`.

Vérification réelle (un seul build, `-j 6`, aucune autre compilation) :

| Mesure | Valeur |
|---|---|
| Commande | `tools/build_opencv_cuda.ps1 -CudaArchBin 8.6 -SkipDownload` + chemins de sortie `build/ocv-default-check` |
| Profil loggé | `Profile: slim (cuDNN off, DNN-CUDA off, BUILD_LIST='core,imgproc,imgcodecs,videoio,cudaarithm,cudaimgproc,cudawarping')` |
| Cache CMake | `BUILD_LIST=highgui,cudev,core,imgproc,imgcodecs,videoio,cudaarithm,cudaimgproc,cudawarping`, `WITH_CUDNN=OFF`, `OPENCV_DNN_CUDA=OFF` |
| Parallélisme | `--parallel 6` |
| Durée | **370 s** (configure 35 s + build 335 s) |
| RAM libre | 15,07 Go avant, **6,32 Go** pendant |
| DLL produite | **113 814 016 o** (identique au build de campagne) |

Le défaut du script produit donc bien le slim, à la bonne taille, avec le
plafond mémoire. Le profil `-FullOpenCv` n'a été validé qu'en `-DryRun` : le SDK
cuDNN n'est pas installé sur cette machine, et `-FullOpenCv` seul échoue
proprement avec « cuDNN header was not found… Use -CudnnRoot or -DisableCuDNN ».

## Régime de build et charge machine (consigne du 2026-12-14)

Consigne reçue en cours de tâche : un seul build à la fois, OpenCV plafonné à
`-j 6`, pas de porte de latence pendant un build. Voici l'état réel des runs
déjà effectués, sans réécriture.

| Run | Parallélisme | Durée | RAM libre mesurée |
|---|---|---|---|
| OpenCV slim (1er, `build/ocv-cuda-slim`) | `--parallel` **non plafonné** (16 threads logiques) | 277 s (configure 33 s + build 244 s) | **non instrumentée à l'époque** |
| OpenCV slim (refait, `build/ocv-cuda-slim-j6`) | **`--parallel 6`** | **357 s** (configure 33 s + build 324 s) | 8,61 Go avant, **8,08 Go** pendant, 15,17 Go après |
| sccache A/B, 6 builds propres | `--parallel` non plafonné | voir section TASK 3 | non instrumentée à l'époque |
| Porte de latence (toutes passes) | aucun build en cours | — | non instrumentée à l'époque |

- Le premier build OpenCV a bien utilisé `--parallel` sans plafond (ligne du
  log : `Build parallel args: --parallel`), donc **277 s n'est pas un chiffre
  conforme à la nouvelle consigne** ; le rebuild à `-j 6` donne **357 s**, soit
  +80 s (+33 %), et c'est ce chiffre-là qui est opposable. La DLL produite est
  identique en taille : 113 814 016 o dans les deux installs.
- Aucun de mes builds n'a été exécuté en parallèle d'un autre build, d'un
  bench ou d'un ctest : les plages horaires ne se recouvrent pas (sccache
  00:50-01:05, OpenCV 01:30-01:35 puis 01:47-01:53, porte de latence avant
  00:45). En revanche je n'ai **pas** échantillonné la RAM libre pendant les
  premiers runs : cette mesure manque, et l'observation de 3,2 Go libres faite
  par le superviseur pendant un build non plafonné confirme le risque.
- Pour la suite : OpenCV toujours via `-MaxCpuCount 6`, un seul chantier
  compilant à la fois, aucune mesure de latence pendant une compilation.

## Fichiers modifiés

| Fichier | Nature |
|---|---|
| `CMakeLists.txt` | `find_program` sccache avec `HINTS` utilisateur |
| `CMakePresets.json` | preset `cuda-release-cached` (+ build preset) |
| `docs/build.md` | section sccache avec chiffres mesurés |
| `sunone_aimbot_2/detector/trt_detector.cpp` | suppression de l'include `opencv2/dnn.hpp` (mort) |

## Non fait / incertitudes

- **Boîtes non comparées** faute d'image de test produisant des détections.
  Substituts : sonde 500 itérations (octets identiques) + `postprocess_golden`
  et `vision_outputs` dans ctest 9/9.
- Durée du build OpenCV d'origine inconnue (arbre nettoyé) : pas de comparaison
  de temps de build OpenCV.
- Le gain de taille (−53,7 %) porte sur la DLL ; la taille de l'install
  complète et le temps de démarrage ne sont pas mesurés.
- P99 de la paire 500 frames : bruit d'hôte (une VM tierce tournait) ; aucune
  conclusion de perf n'est tirée.
- sccache tourne comme processus utilisateur (`sccache --stop-server` pour
  l'arrêter) ; cache 24 MiB dans `%LOCALAPPDATA%\Mozilla\sccache`.
- Rollback OpenCV : reconfigurer sans `-DAIMBOT_OPENCV_CUDA_ROOT` (défaut =
  install vivante, intacte). Rollback sccache : ne pas utiliser le preset
  `cuda-release-cached`.

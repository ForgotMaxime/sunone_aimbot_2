# Audit d'obsolescence — 2026-12-14

But : lister ce qui est daté dans le dépôt, avec preuve locale, et **définir la preuve
exigée avant tout changement**. Aucun composant n'est remplacé sur la foi d'une
nouveauté : il faut un A/B mesuré sur cette machine.

Statut : inventaire **fait** (ci-dessous). Les colonnes « dernière stable » et
« alternatives » sont alimentées par la veille en cours (5 axes), chaque entrée
exigeant une source.

## 1. Inventaire vérifié (preuve locale)

| Composant | Version en place | Preuve |
|---|---|---|
| CMake minimum | **3.24** | `CMakeLists.txt:1` |
| CMake installé | 4.4.x | sortie de configure |
| Standard C++ | **C++20** | `CMakeLists.txt:17-18` |
| CUDA Toolkit | 13.1 | `nvcc` 13.1.80 (configure) |
| TensorRT | 10.14.1.48 | `sunone_aimbot_2/modules/TensorRT-10.14.1.48/` |
| OpenCV | **4.13.0** (build CUDA custom) | `modules/opencv/.../opencv2/core/version.hpp:8-11` |
| ImGui | **1.92.8** (`IMGUI_VERSION_NUM 19280`) | `modules/imgui-1.92.8/imgui.h:32-33` |
| ImGui textures dynamiques | **disponible** (`IMGUI_HAS_TEXTURES`) | `imgui.h:35` |
| `CMAKE_CUDA_ARCHITECTURES` | **non défini** | grep `CMakeLists.txt` : 0 occurrence |
| sccache | option présente, **OFF par défaut**, jamais exercée | `CMakeLists.txt:32,42-51` |
| ASan | `AIMBOT_ASAN` (tests), mesure 6,7× | `CMakeLists.txt:33-37,790` |
| Modèle détecteur | YOLOv11n ONNX 320 px | `models/fortnite11n.onnx` |
| Tests | 9 cibles ctest, stress 20× mesuré | PR #7 |

## 2. Dette structurelle constatée (preuve locale)

| Élément | Constat | Impact |
|---|---|---|
| **`sunone_aimbot_2.sln` + `sunone_aimbot_2.vcxproj`** | deux systèmes de build coexistent (CMake = la voie documentée) | confusion, dérive de configuration, faux positifs « ça compile chez moi » |
| **`packages.config`** | NuGet épinglé : DirectML 1.15.4, OnnxRuntime.DirectML 1.22.0, CppWinRT 2.0.240405.15, nlohmann.json 3.11.3 ; le dossier `packages/` est **absent** | le backend DML ne se configure pas hors ligne ; versions possiblement datées |
| **`Package.appxmanifest`** | présent, sans `Identity` détectée | résidu UWP probable |
| **DLL binaires dans l'arbre** | `ghub_mouse.dll`, `rzctl.dll` | binaires non reproductibles, sans provenance documentée |
| **`CMAKE_CUDA_ARCHITECTURES` absent** | nvcc compile les archs par défaut | temps de build et taille binaire non maîtrisés |
| **`deque<cv::Mat>` + mutex** pour les frames | le ring SPSC existe en header mais n'est pas câblé | latence de file et copies |
| **`std::map` + mutex** dans le graphe de nœuds (~150 types) | lookup par nœud à chaque évaluation | contention potentielle |
| **`modules/` vendorés** (OpenCV sources, 4 399 fichiers) | traversés à chaque configure | temps de configure/build |

## 3. Règle de preuve (appliquée sans exception)

Pour **chaque** changement proposé, le rapport doit contenir :

1. **La mesure avant** : la commande exacte, 2 runs concordants, P50/P95.
2. **La mesure après** : mêmes conditions, même machine, même charge.
3. **Le delta** et son intervalle (2 runs minimum ; 3 si la dispersion dépasse 5 %).
4. **Le coût** : temps de build, taille binaire, dépendances ajoutées, risque de régression.
5. **Le rollback** : comment revenir en une commande.

Sans les points 1-3, un changement est refusé, même s'il est « la norme 2026 ».

## 4. Familles de changements et ce qui les prouve

| Famille | Ce qui prouverait le gain |
|---|---|
| Upgrade CUDA / TensorRT | temps de build (chrono, 2 runs) + P50/P95 inference `--bench-e2e` + mAP identique ou meilleur |
| Upgrade OpenCV | temps de configure/build + P50/P95 des étages preprocess + identité des sorties (golden) |
| Upgrade ImGui | frame time overlay (Tracy ou mesure interne), 2 runs, et non-régression visuelle |
| Modèle de détection | **mAP-small sur dataset jeu** (jamais COCO seul) + P50/P95 inference sur 3060 |
| Capture (format/interop) | `frame_age` P50/P95 (déjà instrumenté) + coût CPU/GPU par frame |
| Concurrence (ring, pools) | P99 de latence et jitter, 2 runs, sous charge simulée |
| Build (archs, sccache, presets) | temps de build 2 runs + taille binaire + reproductibilité |
| Suppression (sln, appxmanifest, DLL) | build CMake toujours vert + 9/9 ctest, aucune référence résiduelle (grep) |

## 5. Ce qui est exclu d'office

- Tout driver, filtre ou service noyau (incident USBPcap 2026-12-08).
- Toute dépendance qui exige un runtime Python/PyTorch en production (décision T4c).
- Tout composant qui échoue au test de preuve du §3.

## 6. Prochaine étape

Attendre les 5 veilles, remplir les colonnes « dernière stable » / « alternatives » avec
sources, puis ne garder que les candidats dont le protocole de preuve est réaliste **ici**
(RTX 3060, 9 cibles ctest, pas de dataset jeu labellisé pour l'instant).

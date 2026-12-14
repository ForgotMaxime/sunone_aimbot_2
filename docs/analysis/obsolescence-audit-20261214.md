# Audit d'obsolescence et de modernisation — 2026-12-14

Synthèse de 5 veilles (stack GPU, vision/UI, détection, capture/input, archi C++)
confrontées au dépôt réel. **Aucun composant n'est remplacé sans A/B mesuré ici.**

Légende : **P** = prouvé ailleurs (source), **H** = hypothèse chez nous (non mesurée),
**F** = fait vérifié localement.

## 0. Le défaut le plus grave, trouvé et vérifié (F)

```
CMAKE_CUDA_ARCHITECTURES = 75
cuobjdump --list-elf build\cuda\Release\ai.exe → ai.1.sm_75.cubin   (seul ELF)
OpenCV (modules/opencv)                      → CUDA_ARCH_BIN = 8.6
GPU réel                                     → RTX 3060, CC 8.6
```

Le kernel maison (`cuda_preprocess.cu`) est compilé pour **Turing**. Sur la 3060 il est
**JIT-compilé depuis le PTX au chargement**, au lieu d'exécuter du SASS natif 8.6.
Correctif trivial (`-DCMAKE_CUDA_ARCHITECTURES=86`, ou `75;86` si on veut la
portabilité). Vérification : `cuobjdump --list-elf` doit afficher `sm_86`.

## 1. Inventaire (F = vérifié localement)

| Composant | En place | Dernière stable | Verdict |
|---|---|---|---|
| CUDA Toolkit | 13.1.80 | 13.5 U1 | mineure ABI-compatible ; 13.1 **exposé** au bug de divergence imbriquée corrigé en 13.2 U2 |
| TensorRT | 10.14.1.48 | 10.16.1 / 11.5 | 10.16 = réduction de risque ; 11.x = **migration** (weak typing supprimé) |
| OpenCV | 4.13.0 | 4.14.0 / 5.1.0 | 4.14 sans casse ; 5.x = casse API + modules en contrib |
| ImGui | 1.92.8 | 1.93.1 | gain cosmétique seulement ; `IMGUI_HAS_TEXTURES` **déjà présent** (F) |
| MSVC | 14.44 | 14.52 | `expected`/`mdspan`/`print` **déjà** en 14.44 |
| CMake | 4.4.4 | 4.5.1 | marginal |
| Ninja | 1.12.1 | 1.13.2 | marginal |
| Windows SDK | 26100 | 28000 | aucun besoin |
| sccache | **absent** (F) | 0.21.0 | option `AIMBOT_USE_SCCACHE=ON` **décorative** |
| Driver NVIDIA | 621.24 | R620+ | ne pas toucher sans rollback |

## 2. Dette structurelle (F)

| Élément | Preuve | Effet |
|---|---|---|
| `sunone_aimbot_2.sln` + `.vcxproj` | présents | deux systèmes de build, dérive |
| `packages.config` | DirectML 1.15.4, ORT.DirectML 1.22.0, CppWinRT 2.0.240405.15, nlohmann.json 3.11.3 — `packages/` **absent** | backend DML non configurable hors ligne |
| `Package.appxmanifest` | sans `Identity` | résidu UWP |
| DLL binaires | `ghub_mouse.dll`, `rzctl.dll` | provenance non documentée |
| `catch2` dans `vcpkg.json` | **0 utilisation** (`CATCH_`/`TEST_CASE` = 0) | dépendance morte |
| OpenCV vendoré | **7 708 fichiers** source, 731 installés, DLL **245,7 Mo** | traverse chaque configure ; `WITH_CUDNN` + `OPENCV_DNN_CUDA` compilés et **jamais appelés** |
| `deque<cv::Mat>` + mutex | **corrigé le 2026-12-14 après mesure** : `capture.cpp:349` était du **code mort** (`getBatchFromQueue`, 0 appelant, supprimé) ; le chemin réel publiait un en-tête sans copier un octet et la deque était déjà bornée à 1 ; en DDA+CUDA le bloc de publication n'est jamais atteint (`publish_locks=0`, `ring_published=0`, `needCpuCopyFromGpu` figé à `false`) | la ligne d'origine (« `clone()` par frame, ~300 Ko/frame, verrou chaud ») **était fausse** ; copies mesurées 0/0, profondeur 1/1, verrou 0 des deux côtés. `LatestFrameRing` reste disponible derrière `AIMBOT_LATEST_FRAME_RING`, **OFF par défaut** |
| `std::map` + mutex | graphe de nœuds (~150 types) | contention potentielle |

## 3. Ce que la veille interdit d'instruire

- **FP8** sur 3060 : SM86 n'a pas de FP8 matériel (SM89+). Le flag `kFP8` (`nvinf.cpp:283-284`) est au mieux inutile.
- **`EfficientNMS_TRT`** : déprécié depuis TRT 10.12 → `INMSLayer`. Et le NMS natif TRT 11 **casse les CUDA graphs** (+0,46 ms). On garde le NMS CPU + hook.
- **Modules C++20/23 maintenant** : sccache les bypasse, header units non supportés par CMake, IntelliSense expérimental.
- **`std::execution`** : aucune stdlib ne le livre ; SG14 le juge inadapté au low-latency.
- **Coroutines dans le hot path** : 13,6× plus lent sur MSVC, 2 allocations/frame.
- **`moodycamel` en 1p1c** : plus lent qu'un mutex non contendu.
- **OpenCV 5.x**, **event bus/DI/plugins**, **build distribué à 59 TU**, **migration Catch2/GTest**, **migration Conan complète**, **remplacement de `cv::cuda::resize`/`cvtColor` par NPP** (NPP ne sait pas abandonner l'alpha en 3 canaux).
- **TSan/UBSan** : n'existent pas sous MSVC — ne jamais promettre de détection de data races sur Windows.
- **Tout driver/filtre/service noyau** (incident USBPcap).

## 4. Les 6 instruires, classées par (valeur × confiance) / coût

| # | Changement | Gain attendu | Preuve obligatoire | Coût |
|---|---|---|---|---|
| 1 | **`CMAKE_CUDA_ARCHITECTURES=86`** | SASS natif au lieu de JIT PTX ; first-load et p50/p99 | `cuobjdump --list-elf` = `sm_86` + `--bench-e2e` 3 runs + golden NMS | **S** |
| 2 | **Installer sccache 0.21 et le vérifier** | temps de build (hit rate externe 58-99 %) | 3 builds propres chronométrés, `--show-stats`, binaire identique | **S** |
| 3 | **Maigrir OpenCV** (`WITH_CUDNN=OFF`, `OPENCV_DNN_CUDA=OFF`, `BUILD_LIST` réduit) | DLL < 245,7 Mo, build plus court, moins de surface | octets DLL + durée de build + ctest 9/9 + 500 frames golden | **M** |
| 4 | **Porte de latence locale** | sans elle aucun autre gain n'est prouvable | script percentile/bootstrap, P99, CoV < 3 %, marge 5 % + 2 ms | **S** |
| 5 | **Câbler `LatestFrameRing`, supprimer `clone()`** — **corrigé le 2026-12-14** : le `clone()` était du code mort et le chemin publié ne copiait rien ; ring livré **OFF par défaut** (copies 0/0, profondeur 1/1, `publish_locks=0`), gain par frame **nul** sur la configuration livrée | 0 mesuré (l'estimation −0,1 à −1 ms P99 et −300 Ko/frame reposait sur une lecture fausse du code) | sonde structurelle + `frame_ring_tests` + 60 s app `cuda_map_failed=0` ; une mesure de latence exigerait un chemin de capture CPU | **M** |
| 6 | **CUDA 13.5 U1** | correctness (bug divergence depuis 12.8) | golden + compute-sanitizer + p50/p99 non dégradés | **M** |

Deuxième vague : TRT 10.16.1 (réduction de risque), OpenCV 4.14 (sans casse), ImGui 1.93.1 (si diff visuel statique propre), C++23 ciblé (`expected`/`print`, **aucun gain runtime promis**).

## 5. Côté modèle (veille détection)

- Changer de famille ne gagne **pas** sur petit objet (max +1,4 pt AP_small) ; toutes les familles ont convergé à AP_S/AP_L ≈ 0,51-0,52.
- Leviers réels : **résolution**, **assignation (STAL/NWD)**, **tête P2**, **copy-paste** (+1,2 pt AP_small), **pré-entraînement synthétique** (+0,26 mAP en domaine jeu).
- En domaine jeu, les **augmentations standard dégradent** et les poids COCO sont **moins bons** qu'un pré-entraînement synthétique maison.
- Métrique : AP par **bucket en pixels natifs** (<8, 8-16, 16-32, >32) + **rappel à conf 0,4**. Le COCO « small » ne veut rien dire après letterbox 320.
- À ne pas instruire : YOLO27 (poids non publiés), YOLOv14 (bench synthétique maison), YOLOE (open-vocab inférieur), « NMS-free donc plus rapide ».

## 6. Côté capture (veille)

- `DuplicateOutput1` avec liste de formats explicite : supprime une conversion plein écran, stabilise le format. Le moins risqué du lot.
  **Corrigé le 2026-12-14 après mesure** (3 sessions de 60 s + sonde, branche `perf/duplication-format`) : sur cette machine le bureau est déjà en `B8G8R8A8_UNORM` 8 bits SDR (`ModeDesc.Format=87`, `color_space=0`, `bits_per_color=8`, `hdr10=no`, texture acquise `B8G8R8A8_UNORM`), donc DuplicateOutput1 n'aurait **aucune conversion à supprimer** ; et l'appel échoue de toute façon en `DXGI_ERROR_UNSUPPORTED` (0x887A0004) même avec la seule liste `{B8G8R8A8_UNORM}`, alors que `DuplicateOutput` réussit. Gain nul ici : non instruit.
- Interop : la doc CUDA 2026 recommande mémoire externe + `D3D11_FENCE` au lieu de `Map/Unmap` stream 0. Gain = stalls CPU sous charge.
- Vrai zéro-copy vers TRT : `ID3D11Buffer` (pas texture) mappé comme device pointer ; texture ne donne qu'une `cudaArray` et TRT exige du linéaire.
- 24H2 : DDA dépendrait du MPO (faux updates), corrigé KB5046617 — à surveiller.

# TODO — Sunone Aimbot 2

État au 2026-12-14 (5 PRs de modernisation prouvée mergées : #9 → #13).
`[x]` mesuré · `[~]` partiel · `[ ]` à faire · `[-]` rejeté par la mesure.

## Tours

| Tour | Objet | Statut |
|---|---|---|
| T1 | Build CUDA vert | clos |
| T2 | Bug DDA | clos (2×630 s, sanitizer 0) |
| T3 | Merge PR #6 | clos |
| T4 | Humanizer mesuré | clos — **5 correctifs identifiés, non implémentés** (instrument invalide) |
| B | Crédibilité des tests | clos (PR #7) |
| C | Latence réelle | clos (PR #8) |
| M | Modernisation prouvée | clos (PRs #9 → #13) |
| M2 | Dataset + qualité du modèle | **bloqué : il faut des données de jeu** |
| T6 | Test unitaire de la garde de géométrie | ouvert (petit) |

## Modernisation — ce qui est fait et prouvé

- [x] **Architecture CUDA `sm_86`** — correction ; `cuobjdump` = `sm_86` seul ; **gain nul**, écrit dans le code
- [x] **sccache** — 3,1 s à chaud, 99,1 % hits, binaire identique
- [x] **OpenCV slim** — 245,7 → 113,8 Mo, `-FullOpenCv` conservé, `-j 6` par défaut
- [x] **Porte de latence** — `ENVIRONMENT_NOT_IDLE` (exit 4), `NOISY` (exit 3), baseline 2,791 ms
- [x] **`SendInput` mesuré** — p50 ~48 µs, étiqueté « appel user-mode seulement »
- [x] **Harnais AP par bucket natif + rappel@0.4** — validé sur fixture calculée à la main
- [x] **Audit corrigé** — le « clone par frame » était du code mort : erreur gardée visible

## Modernisation — rejeté par la mesure (ne pas rouvrir sans donnée nouvelle)

- [-] **Câbler le ring en défaut** — inerte en DDA+CUDA (`publish_locks=0`), copies 0/0 ; gardé derrière un flag OFF
- [-] **`DuplicateOutput1`** — bureau déjà BGRA8 SDR, et l'API renvoie `DXGI_ERROR_UNSUPPORTED` sur cet adaptateur
- [-] **FP8** — SM86 n'a pas de FP8 matériel
- [-] **`EfficientNMS_TRT`** — déprécié depuis TRT 10.12 ; le NMS natif TRT 11 casse les CUDA graphs
- [-] **Modules C++20**, **`std::execution`**, **coroutines dans le hot path**, **`moodycamel` en 1p1c** — sur-ingénierie mesurée ou non livrable
- [-] **OpenCV 5.x** — casse API, modules en contrib, aucun gain prouvé

## Le vrai levier restant : le modèle

### [ ] M2a — Dataset de jeu (bloquant tout le reste)
- [ ] Enregistrer quelques minutes de gameplay via le node `CollectDataset` (pré-labellisation `auto_label_min_conf`)
- [ ] Constituer 3 buckets exploables (`<8`, `8-16`, `16-32` px natifs) avec au moins ~50 boîtes par bucket
- [ ] Split **par match**, jamais par frame (sinon fuite temporelle)

### [ ] M2b — Mesures à produire sur ce dataset
- [ ] Baseline YOLOv11n 320 px : AP50-95 par bucket + **rappel@0,4** (`tools/eval/detect_eval.py`)
- [ ] Comparer aux candidats **dans le même artefact TRT** que celui qui produit la latence
- [ ] Critère d'acceptation : **+2 pt AP50-95 sur le bucket 8-16 px** ET P99 e2e ≤ 5 ms ET pas de régression de rappel > 1 pt

### [ ] M2c — Leviers chiffrés par la veille (à instruire seulement si M2b les justifie)
- [ ] Tête **P2** (stride 4) — gain non chiffré, pari architectural
- [ ] **NWD** dans l'assignation (+1 à +3 pt AP_S sur domaine réaliste, pas +6)
- [ ] **Copy-paste** des petits objets (+1,2 pt AP_S mesuré)
- [ ] **`close_mosaic`** en fin d'entraînement
- [ ] **Pré-entraînement synthétique** (+0,26 mAP en domaine jeu ; les augmentations standard *dégradent* en domaine jeu)
- [ ] YOLO26n (STAL) — AP_S vendor non répliqué, licence AGPL-3.0 : à évaluer, pas à adopter par défaut

## Deuxième vague d'upgrades (aucun gain promis, non instruits)

- [ ] TensorRT 10.16.1 (réduction de risque ; DLL `lib` → `bin`)
- [ ] CUDA 13.5 U1 (correction du bug de divergence depuis 12.8) — **install système, décision utilisateur**
- [ ] OpenCV 4.14.0 (correctifs, sans casse)
- [ ] C++23 ciblé (`std::expected`, `std::print`) — **aucun gain runtime promis**
- [ ] ImGui 1.93.1 (cosmétique, 86 appels de dessin à vérifier visuellement)

## Inventaire partiel (pas des tours)

- [~] YOLOv12/v13 : la veille conclut que changer de famille ne gagne pas sur petit objet — ne pas instruire
- [~] Tracker ByteTrack C++ : +4 HOTA / +8 IDF1 pour 0,9 ms — candidat, aucune donnée de jeu pour le mesurer
- [ ] Presets JSON + `schema_version` validés au `cmake --preset`
- [ ] Palette `Ctrl+K`, fonts dynamiques, multi-langue, onboarding
- [ ] Pool work-stealing / modules / event-bus — **explicitement déconseillés** par la veille à cette échelle

# Rapport — ring latest-only (2026-12-14, branche `perf/frame-ring`)

## Fichiers modifiés

| Fichier | Nature |
|---|---|
| `sunone_aimbot_2/capture/capture.h` | `LatestFrameRing` réécrit : publication d'un en-tête `cv::Mat` superficiel, protocole d'occupation CAS (`Free → Writing → Ready → Reading → Free`), compteurs `published/dropped`, `size()` en atomiques |
| `sunone_aimbot_2/capture/capture.cpp` | publication derrière `AIMBOT_LATEST_FRAME_RING`, compteurs structurels, âge present→capture dans `[CaptureDiag]` |
| `sunone_aimbot_2/overlay/draw_stats.cpp` | stats de capture lues dans le ring (sans verrou) quand le flag est ON |
| `CMakeLists.txt` | option `AIMBOT_LATEST_FRAME_RING` (défaut ON) + cible `frame_ring_tests` |
| `tests/unit/frame_ring_tests.cpp` | nouveau : 6 cas dont un producteur/consommateur réel |
| `docs/guides/frame-ring.md`, `docs/guides.md` | politique latest-only, rollback, chiffres mesurés |

Commit : `f6e2a347`. Aucun push, aucun merge.

## Commandes (codes de sortie)

| Commande | exit | extrait |
|---|---|---|
| `cmake -S . -B build\cuda -DAIMBOT_LATEST_FRAME_RING=ON` | 0 | `AIMBOT_LATEST_FRAME_RING:BOOL=ON` |
| `cmake --build build\cuda --config Release --parallel 8` | 0 | builds incrémentaux 11,2 / 21,3 / 57,6 s |
| `ctest --test-dir build/cuda -C Release` | 0 | **10/10** (9 existants + `frame_ring_regressions` 0,85 s) |
| `tools/perf/latency_gate.ps1 -AllowBusy` | 0 | `VERDICT: PASS - total_p99 4,930 ms <= ceiling 8,766 ms (CoV 7,2 %)` |
| `ai.exe` 60 s, ring ON | — | `gpu_ok=2190 cuda_map_failed=0 frame_age_us=9186` |
| `ai.exe` 60 s, ring OFF | — | `gpu_ok=2415 cuda_map_failed=0 frame_age_us=11388` |

Machine pendant la porte : charge CPU 32 %, 7,6 Go de RAM libres, aucun build.

## Preuve 1 — copies par frame : **0 avant, 0 après** (le chiffre de l'audit n'existe pas)

- Le `clone()` cité (`capture.cpp:349`) est dans `getBatchFromQueue`, qui n'a
  **aucun appelant** dans le dépôt : code mort, jamais exécuté.
- Le chemin réel faisait `latestFrame = sourceCpu` (copie d'en-tête) : zéro octet
  copié, zéro clone.
- Le ring publie aussi un en-tête: `ring_published=0` en configuration DDA+CUDA,
  et le test vérifie `out.data == frame.data` (même tampon, pas de copie).

Conclusion : le compteur de copies est identique (0) avant et après. L'audit
supposait 1 clone/frame ; cette supposition est fausse sur ce code.

## Preuve 2 — profondeur de file : bornée à 1 des deux côtés

- Legacy : `pop_front()` puis `push_back()` dans le même verrou, donc taille
  ≤ 1 par construction (`legacy_queue_depth_max` initialisé à 0, jamais > 1).
- Ring : `depth()` vaut 0 ou 1 par définition ; le test concurrent l'affirme
  sous charge (`ring.depth() <= 1` à chaque lecture, producteur qui tourne 600 ms).

Aucune file ne peut grandir : la différence structurelle n'est pas la
profondeur, c'est le verrou.

## Preuve 3 — latence : non concluante, et structurellement muette ici

`total_p99 = 4,930 ms` (CoV 7,2 %, 3 × 1000 frames), sous le plafond 8,766 ms.
Mais le banc `--bench-e2e` **ne traverse pas `captureThread`** : il crée sa propre
sonde DXGI. Et en DDA+CUDA le bloc de publication n'est jamais atteint
(`publish_locks=0`, `ring_published=0` dans les deux builds). Un delta de
latence serait donc impossible par construction ; je ne le présente pas comme
un gain.

## Preuve 4 — non-régression

- `ctest` 10/10 (dont le nouveau test).
- Deux runs applicatifs de 60 s, ring ON puis OFF, même configuration :
  `cuda_map_failed=0`, `cuda_array_failed=0`, `gpu_cpu_copies=0`,
  `gpu_ok` 2190 (ON) vs 2415 (OFF) — même ordre, pas de régression visible.
- `frame_age_us` 9,2 ms (ON) / 11,4 ms (OFF) : ~1 période à 60 fps.
- Le premier test du ring a **échoué** en `0xC0000374` (corruption de tas) :
  un seqlock ne peut pas protéger une copie d'en-tête `cv::Mat`, un lecteur qui
  réessaie a déjà incrémenté le refcount d'un en-tête en cours d'écriture.
  Réécrit en protocole d'occupation CAS ; le test passe. C'est le résultat le
  plus utile de la campagne.

## Ce que la politique latest-only change / ne change pas

- Change : une frame non consommée est écrasée (comptée dans `ring_dropped`),
  le consommateur ne voit jamais d'arriéré, la profondeur reste ≤ 1.
- Ne change pas : contenu des pixels, cadence/format de capture, interop
  D3D11↔CUDA, noyau de prétraitement, chemin détecteur. Un lecteur qui garde un
  en-tête garde ses pixels (refcount du `Mat`).

## Corrections appliquées après revue (2026-12-14)

1. **Flag OFF par défaut.** `AIMBOT_LATEST_FRAME_RING` est OFF : ON changeraît
   le comportement des chemins de capture CPU (winrt/udp/caméra) sans bénéfice
   mesuré, et le chemin livré ne l'exerce pas. Le guide dit désormais : « ON
   exige une mesure sur un chemin de capture CPU ».
2. **Code mort supprimé.** `getBatchFromQueue` (l'unique `clone()` de
   `capture.cpp`) n'avait **0 appelant** (grep avant suppression : 1 occurrence,
   la définition). Supprimé, build OK, `ctest` **10/10**.
3. **Tests du ring conservés** : ils valident la structure (zéro copie,
   profondeur ≤ 1, drops, producteur/consommateur) si un chemin CPU est activé
   un jour.
4. **Audit corrigé, erreur visible** : `docs/analysis/obsolescence-audit-20261214.md`
   garde la ligne d'origine marquée « corrigée le 2026-12-14 après mesure : le
   clone était du code mort », avec les chiffres (copies 0/0, profondeur 1/1,
   `publish_locks=0`).

### Leçon

Une structure de données « plus moderne » sur un chemin jamais atteint ne
produit aucun gain, et un audit doit vérifier les **appelants** avant de compter
les copies. Le `clone()` de `capture.cpp:349` a induit l'audit en erreur pendant
toute la campagne : il était dans une fonction morte.

## Non fait

- **A/B sur un chemin où la publication tourne réellement** : en DDA+CUDA,
  `sourceCpu` reste vide (`needCpuCopyFromGpu` est figé à `false`). Le forcer
  toucherait l'interop D3D11/CUDA, interdit par la consigne. Aucune méthode de
  capture CPU (winrt/udp/caméra virtuelle) n'était disponible pour un run.
- Comparaison de boîtes : pas d'image de test avec détections.
- Le delta de latence du ring n'est donc **pas mesuré**, seulement borné
  (impossible par construction dans cette configuration).

## Incertitudes

- Le ring est prouvé pour **1 producteur / 1 consommateur** ; deux lecteurs
  casseraient la propriété `Ready → Reading` (non testé, non supporté).
- Garder le flag ON par défaut est un choix de coût nul mais de bénéfice non
  mesuré dans la configuration livrée : il ne se voit que sur les méthodes de
  capture CPU.
- La porte de latence passe contre une baseline conservatrice (6,766 ms) : un
  PASS ne prouve pas l'absence de régression fine.
- `clear()` appelé pendant une lecture concurrente : le CAS saute le slot en
  cours de lecture, la frame suivante est republiée ; non testé sous stress.

# Rapport — CUDA arch 86 + porte de latence locale (2026-12-14)

Campagne « modernisation prouvée », branche `perf/cuda-arch-and-latency-gate`
depuis `main`. Aucun push, aucun merge.

## 1. Fichiers modifiés

| Fichier | Nature |
|---|---|
| `CMakeLists.txt` | +13 lignes : `AIMBOT_CUDA_ARCHITECTURES` (défaut `86`) dérive `CMAKE_CUDA_ARCHITECTURES` |
| `tools/perf/latency_gate.ps1` | nouveau : porte de latence locale P99 |
| `tools/perf/baseline.json` | nouveau : baseline versionnée de la porte |
| `docs/guides/latency-gate.md` | nouveau : mode d'emploi, règles, limites |

Le défaut est dans le projet, pas dans une option passée à la main :

```cmake
set(AIMBOT_CUDA_ARCHITECTURES "86" CACHE STRING
    "CUDA architectures compiled for ai.exe (SASS, e.g. 86 or 75;86)")
set(CMAKE_CUDA_ARCHITECTURES "${AIMBOT_CUDA_ARCHITECTURES}" CACHE STRING
    "CUDA architectures, derived from AIMBOT_CUDA_ARCHITECTURES" FORCE)
```

Le `FORCE` est volontaire : il empêche une cache existante (elle contenait `75`)
de mentir sur l'architecture réellement compilée. Il n'y a qu'un seul bouton,
`AIMBOT_CUDA_ARCHITECTURES`.

## 2. Commandes, codes de sortie, extraits

| Commande | exit | extrait |
|---|---|---|
| `cmake -S . -B build/cuda` | 0 | `build/cuda/CMakeCache.txt: AIMBOT_CUDA_ARCHITECTURES:STRING=86`, `CMAKE_CUDA_ARCHITECTURES:STRING=86` |
| `cmake --build build/cuda --config Release --target ai --parallel` | 0 | `62,7 s`, 2 étapes (TU + link). `cuda_preprocess.cu.obj` contient `ptxas … -arch sm_86` |
| `cuobjdump --list-elf build\cuda\Release\ai.exe` | 0 | `ELF file 1: ai.1.sm_86.cubin` (seul ELF) |
| idem sur la copie `ai_sm75_baseline.exe` | 0 | `ELF file 1: ai_sm75_baseline.1.sm_75.cubin` (référence A) |
| `ctest --test-dir build/cuda -C Release` | 0 | `100% tests passed, 0 tests failed out of 9` |
| `tools/perf/latency_gate.ps1` | 0 | `VERDICT: PASS - total_p99 5,770 ms <= ceiling 8,766 ms (CoV 2,6%)` |

Build interrompu une fois par un redémarrage de l'outil : trois `cl.exe` orphelins
verrouillaient `node_graph.cpp.obj` (`C1083 Permission denied`). Processus tués,
rebuild propre (exit 0). Ce n'est pas un défaut du code.

## 3. Mesures A/B (même machine, binaires alternés)

Série finale, auto-portante : chaque binaire écrit son propre CSV
(`benchmark_results/ab-A.csv` = `ai_sm75_baseline.exe`, `ab-B.csv` = `ai.exe`),
6 paires alternées, `--bench-runs 300 --bench-warmup 50`, médiane de 6 runs.

| Étage | A sm_75 | B sm_86 | écart | CoV A / B |
|---|---|---|---|---|
| total p50 | 3,877 ms | 3,806 ms | −1,8 % | 6,9 / 6,5 % |
| total p95 | 5,108 ms | 5,252 ms | +2,8 % | 13,3 / 9,5 % |
| total p99 | 5,994 ms | 5,973 ms | −0,3 % | 16,6 / 15,7 % |
| preprocess p50 | 2,469 ms | 2,382 ms | −3,5 % | 9,9 / 8,7 % |
| preprocess p99 | 4,142 ms | 4,274 ms | +3,2 % | 15,6 / 19,5 % |
| inference p50 (témoin) | 1,300 ms | 1,303 ms | +0,2 % | 1,6 / 1,6 % |
| inference p99 (témoin) | 1,906 ms | 1,907 ms | 0,0 % | 9,7 / 4,7 % |
| load_s (moteur en cache) | 0,066 s | 0,063 s | −4,5 % | 21 / 4,4 % |

**Conclusion mesurée : aucun gain de latence par frame n'est établi.** L'étage
qui contient notre kernel (`preprocess`) bouge de −3,5 % en p50 et +3,2 % en
p99, changements de signe opposé à l'intérieur de son propre bruit (CoV 9-20 %).
Le témoin `inference` (TensorRT, ne touche pas le kernel) mesure 0,2 % d'écart
avec 1,6 % de CoV : la méthode sait voir 2 %, elle ne voit rien ici.

Une série antérieure (20+ runs alternés, binaires non identifiés dans le CSV,
fichier pollué par une relance) donnait 10 à 20 % d'avantage à `sm_86` ; elle
n'est pas retenue et la série propre ci-dessus la réfute. C'est exactement
pourquoi la série finale sépare les CSV par binaire.

Ce que la mesure ne contredit pas : le SASS est quasi identique.
`cuobjdump -sass` sur les deux binaires : 40 instructions (sm_75) contre 48
(sm_86), différence = `NOP` de padding et forme d'adressage `LDG` — même noyau
memory-bound. Un JIT de PTX 75 vers 86 produit essentiellement le même code.

Premier chargement (moteur TensorRT déjà en cache) : 0,066 s (A) contre 0,063 s
(B), CoV 21 % / 4,4 % — pas de différence mesurable. Avec
`CUDA_CACHE_DISABLE=1` (JIT refait à chaque lancement pour A) : A 0,079 s /
B 0,084 s. Le coût du JIT est sous le plancher de bruit de ce banc, donc non
chiffrable ici ; ce qui est certain, c'est que A dépendait d'un JIT et B non.

Coût de la portabilité `75;86` (mesuré sur `cuda_preprocess.cu` seul, nvcc 13.1,
3 passes) : 1,8-2,1 s contre 2,4-2,9 s (+0,6 s, ~+30 %) et objet 44 312 →
48 916 octets (+4,6 Ko). Ce coût est négligeable, mais le défaut reste `86`
seul : la machine cible est une 3060, et un binaire `sm_86`-only est le seul
qui garantisse « le SASS livré est celui qui tourne ». Passer à `75;86` est une
ligne (`-DAIMBOT_CUDA_ARCHITECTURES="75;86"`).

## 4. Porte de latence

`tools/perf/latency_gate.ps1` lance `--bench-e2e`, lit le CSV qu'il vient
d'écrire, calcule P50/P95/P99 par étage, compare au P99 de
`tools/perf/baseline.json` (plafond = `max(baseline×1,05 ; baseline+2 ms)`) et
affiche le CoV. Codes : 0 PASS, 1 FAIL, 2 erreur, 3 NOISE.

Journal de la session, machine non au repos (Orca + Discord + une VM
`VBoxHeadless` consommaient le CPU) :

| passe | p99 par répétition (ms) | CoV | verdict |
|---|---|---|---|
| capture baseline | 6,766 / 6,798 / 6,473 | 2,7 % | baseline écrite |
| passe 1 | 19,468 / 6,501 / 6,783 | 67,8 % | NOISE |
| passe 2 | 13,540 / 18,921 / 11,249 | 27,0 % | NOISE |
| passe 3 | 7,146 / 5,590 / 5,587 | 14,7 % | NOISE |
| passe 4 | 8,225 / 7,899 / 8,037 (3 tentatives) | 26-44 % | NOISE |
| passe 5 | 5,906 / 5,603 / 5,770 | 2,6 % | **PASS** |
| passe 6 (`-AllowBusy`, charge 57 %) | 16,988 / 19,488 / 16,618 | 8,8 % | **FAIL** |
| passe 7 (défaut, charge 29 %) | — (mesure refusée) | — | NOISE (hôte chargé) |

Passe 5 : `total_p99 5,770 ms <= ceiling 8,766 ms`, `preprocess p99 4,026`,
`inference p99 2,438`, `postprocess 0,085`, `acquire 0,141`.

Passe 6 est un **faux positif instruisant** : la machine était saturée (VM
`VBoxHeadless`, Orca, Discord) et le CoV reste à 8,8 % parce que l'hôte est
lent *de façon stable*. Le garde-fou de charge (25 %) existe pour ça : sans
`-AllowBusy`, la porte refuse de mesurer (passe 7, exit 3). Une mesure `-AllowBusy`
est donc informative, jamais un verdict — c'est écrit dans
`docs/guides/latency-gate.md` et c'est mesuré ici.

Ce que ces chiffres disent aussi : une passe prise pendant que la machine
travaille sort 15-70 % au-dessus d'une passe calme. La porte refuse de conclure
dessus (c'est le rôle du CoV), mais un utilisateur qui forcerait `P99` sans lire
le CoV comparerait deux mondes. D'où la règle : machine au repos, local
uniquement, retenter plutôt que relâcher le seuil.

## 5. Non fait

- Pas de push, pas de merge, pas de rebase.
- OpenCV, TensorRT, modèle, driver : non touchés.
- Rien installé (pas de sccache), aucun service/filtre/driver modifié.
- `75;86` mesuré en coût mais non retenu comme défaut.
- Pas de mesure sur machine réellement au repos (VM tierce en cours), donc pas
  de chiffre A/B à CoV < 10 % ; les conclusions ci-dessus restent qualitatives.

## 6. Incertitudes

- Les CSV du banc ne portent pas l'architecture : l'appartenance d'une ligne à
  A ou B vient de l'ordre d'exécution et du `cuobjdump`. Un CSV auto-porteur
  (colonne arch) serait la prochaine amélioration d'outillage.
- La conclusion « pas de gain » est bornée par le bruit : elle exclut un gain
  supérieur à ~20 % sur `total`, pas un gain de 2-5 %.
- `load_s` inclut la désérialisation du moteur ; le JIT seul n'est pas isolé.
- Le seuil de charge CPU (25 %) est une heuristique : il a laissé passer
  `-AllowBusy` à 29 % (mesure propre) et à 57 % (faux FAIL). Le CoV ne détecte
  pas un hôte lent *de façon stable* ; seul le garde-fou de charge le fait.

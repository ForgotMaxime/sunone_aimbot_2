# Rapport — honnêteté de l'instrumentation (2026-12-14, `perf/instrument-honesty`)

Deux trous comblés dans l'outillage de mesure, aucun changement produit.

## Fichiers modifiés

| Fichier | Nature |
|---|---|
| `tools/perf/latency_gate.ps1` | relevé d'environnement (CPU, RAM, compilateurs, VM) + verdict `ENVIRONMENT_NOT_IDLE` (exit 4), `NOISY` (exit 3), état affiché à côté des chiffres et enregistré dans la baseline |
| `tools/perf/gate_environment_test.ps1` | test de la preuve (a) : lance et arrête proprement un faux `cl.exe` |
| `tools/probe/sendinput_latency_probe.cpp` | micro-bench du coût de `SendInput` (10 000 appels, deltas opposés) |
| `docs/guides/latency-gate.md` | règles, codes, exemple d'état, chiffres SendInput |
| `docs/orchestration/REPORT-instrument-honesty-20261214.md` | ce rapport |

## Commandes (codes de sortie)

| Commande | exit | extrait |
|---|---|---|
| `powershell -File tools\perf\gate_environment_test.ps1` | 0 (le test) | `GATE_BUSY exit=4`, `fake process stopped cleanly` |
| `powershell -File tools\perf\latency_gate.ps1` (machine calme) | 0 | `VERDICT: PASS - total_p99 3,279 ms <= ceiling 8,766 ms (CoV 9,3 %)` |
| `cl … sendinput_latency_probe.cpp` + 2 exécutions | 0 | voir ci-dessous |
| `ctest --test-dir build/cuda -C Release` | 0 | **10/10** |

## Preuve (a) — machine volontairement occupée

Un `cl.exe` factice (copie de `powershell.exe` en boucle CPU) est démarré par
`gate_environment_test.ps1`, la porte est lancée, le processus est arrêté :

```
[gate] environment : cpu=4,3% free_ram_gb=7.98 compilers=cl vms=VBoxHeadless
[gate] VERDICT: ENVIRONMENT_NOT_IDLE - cpu=4,3% compilers=cl vms=VBoxHeadless;
       nothing was measured (stop the build/VM/IDE or pass -AllowBusy to record an overridden run)
GATE_BUSY exit=4
GATE_BUSY fake process stopped cleanly
```

Déclenchement par la règle **compilateur**, pas par le CPU (un seul cœur occupé
sur 16 donne 4,3 % au total) : c'est le cas qui passait inaperçu avant.

## Preuve (b) — machine calme, verdict normal

```
[gate] environment : cpu=8,0% free_ram_gb=8,05 compilers=none vms=VBoxHeadless
environment at measurement: cpu=8,0% free_ram_gb=8,05 compilers=none vms=VBoxHeadless
measured (ms, attempt 1, 3 repetitions of 1000 runs)
stage          p50 med   p95 med   p99 med   p99 min   p99 max   p99 CoV
total            2,259     2,718     3,279     2,815     3,360      9,3%
preprocess       1,007     1,409     2,020     1,550     2,064     15,2%
inference        1,215     1,235     1,320     1,298     1,323      1,0%
postprocess       0,022     0,028     0,034     0,031     0,044     18,7%
acquire           0,017     0,032     0,037     0,035     0,041      8,1%
send_input       0,000     0,000     0,001     0,001     0,001      0,0%
[gate] VERDICT: PASS - total_p99 3,279 ms <= ceiling 8,766 ms (CoV 9,3%)
```

La VM `VBoxHeadless` reste **affichée** (`vms=`) sans bloquer : c'est le CPU
qu'elle consomme qui décide, et il était à 8 %.

## Preuve TROU 2 — coût de l'appel `SendInput`

10 000 appels, alternance `(+1,0)` / `(-1,0)`, curseur revenu à sa position,
2 runs, machine au repos (aucun build) :

```
run1: calls=10000 mean_us=55.081 stdev_us=50.797 p50_us=50.200 p95_us=77.500 p99_us=151.200 min_us=30.100 max_us=2561.500
run2: calls=10000 mean_us=46.917 stdev_us=12.892 p50_us=47.200 p95_us=59.600 p99_us=79.800  min_us=30.300 max_us=480.800
```

**Ce que c'est** : le temps entre l'appel `SendInput` et son retour, dans le
thread appelant.
**Ce que ce n'est pas** : la latence jusqu'au photon, la latence USB/périphérique,
ni la latence d'échantillonnage du jeu. Ces chiffres exigent une référence
externe (photodiode, caméra 1000 fps) et ne sont pas mesurés ici.

Le stub du banc `--bench-e2e` n'a **pas** été remplacé : le banc reste sans
effet de bord, la mesure est un outil séparé et explicite.

## Ajustements après revue (2026-12-14)

1. **`-MaxCpuPercent` (défaut 15).** Le seuil est réglable ; le relever est
   permis mais marqué :
   `[gate] NON_CONFORMING: max_cpu=35 (default 15); the figures below can be recorded but cannot prove a fine gain`,
   et la baseline enregistre `max_cpu_percent` + `conforming`. Vérifié dans les
   deux sens : `-MaxCpuPercent 1` refuse (exit 4, `max_cpu=1%`), `-MaxCpuPercent 35`
   affiche l'avertissement et mesure.
2. **Limite de détection documentée** dans `docs/guides/latency-gate.md` : la
   porte voit les compilateurs connus, les VM et le CPU, pas un chargeur au nom
   inconnu. Un PASS prouve l'absence de signe connu, pas un repos parfait.

### Nouvelle baseline (machine calme, recapturée)

```
environment at measurement: cpu=3,0% max_cpu=15% free_ram_gb=7,81 compilers=none vms=VBoxHeadless
total            2,200     2,489     2,791     2,676     2,820      2,8%
preprocess       0,939     1,222     1,526     1,408     1,544      4,9%
inference        1,223     1,235     1,251     1,246     1,292      2,0%
postprocess       0,022     0,026     0,030     0,029     0,030      1,9%
acquire           0,016     0,030     0,033     0,033     0,036      5,1%
```

`total_p99` passe de **6,766 ms** (capture sur hôte chargé) à **2,791 ms**
(CoV 2,8 %) : l'ancienne référence était 2,4× trop haute, ce qui rendait la
porte complaisante. Plafond effectif désormais `max(2,791×1,05 ; 2,791+2) =
4,791 ms`.

## Non fait

- Pas de mesure de bout en bout souris→jeu : hors de portée sans matériel de
  référence, et non demandé.
- Le seuil CPU de 15 % est une règle arbitraire : sur cette machine, l'IDE seul
  peut le dépasser (des runs à 21-32 % ont été refusés). C'est le comportement
  voulu, mais il faudra parfois attendre un creux ou assumer `-AllowBusy`.
- `ENVIRONMENT_NOT_IDLE` ne détecte pas un chargeur qui ne s'appelle pas
  `cl/ninja/msbuild/cmake/nvcc/link/clang` ; le CPU le couvre partiellement.

## Incertitudes

- Le relevé CPU est la moyenne de 3 échantillons `Win32_Processor` (200 ms
  d'écart) : une rafale courte peut passer inaperçue.
- `p99 SendInput` varie d'un run à l'autre (151 µs puis 80 µs) : queue
  d'ordonnancement, pas une constante du chemin.
- La présence de VM est informative : `vmmem` (WSL) peut apparaître selon les
  sessions sans que le bureau soit occupé.

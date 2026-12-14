# Porte de latence locale (P99)

Mesure la latence end-to-end de `ai.exe` et la compare à une baseline versionnée.
**Cette porte tourne en local uniquement** : pas de CI hébergée, pas de runner GPU.

## L'environnement est vérifié avant de mesurer

La porte relève, avant tout lancement : charge CPU (moyenne de 3 échantillons),
RAM libre, processus compilateurs (`cl`, `ninja`, `msbuild`, `cmake`, `nvcc`,
`link`, `clang`, `clang-cl`) et machines virtuelles (`VBoxHeadless`, `qemu*`,
`vmware-vmx`, `vmmem`, `vmwp`).

| Condition | Verdict | Code |
|---|---|---|
| CPU > 15 % **ou** un compilateur tourne | `ENVIRONMENT_NOT_IDLE` (rien n'est mesuré) | **4** |
| CoV > 10 % sur les répétitions | `NOISY` (aucune conclusion) | 3 |
| P99 sous le plafond | `PASS` | 0 |
| P99 au-dessus du plafond | `FAIL` | 1 |
| binaire absent / bench KO / baseline absente | erreur | 2 |

L'état est imprimé **juste au-dessus des chiffres**, pas en note de bas de page :

```
[gate] environment : cpu=4,3% max_cpu=15% free_ram_gb=7.98 compilers=none vms=VBoxHeadless
environment at measurement: cpu=4,3% max_cpu=15% free_ram_gb=7.98 compilers=none vms=VBoxHeadless
```

### Ce que la porte sait détecter — et ce qu'elle ne sait pas

Elle détecte les **compilateurs connus** (`cl`, `ninja`, `msbuild`, `cmake`,
`nvcc`, `link`, `clang`, `clang-cl`), les **VM** connues et la **charge CPU**
globale. Elle **ne détecte pas** un chargeur au nom inconnu (un script, un jeu,
un encodeur, un worker applicatif quelconque) : seul le CPU le couvre
partiellement, et seulement s'il dépasse le seuil au moment de l'échantillon.

Conséquence honnête : **un PASS ne prouve pas que la machine était parfaitement
au repos**, il prouve qu'aucun signe connu n'était présent et que le CPU
échantillonné restait sous le seuil. Pour une preuve fine, il faut en plus un
CoV bas et, idéalement, une machine dédiée.

### Seuil CPU réglable

`-MaxCpuPercent` (défaut **15**) est le plafond de conformité. Le relever est
permis — l'IDE seul dépasse parfois 15 % sur ce poste — mais un tel run est
marqué :

```
[gate] NON_CONFORMING: max_cpu=35 (default 15); the figures below can be recorded but cannot prove a fine gain
```

et la baseline enregistre `max_cpu_percent` + `conforming`. Un run hors seuil
reste mesurable pour constater un gros écart, jamais pour prouver un gain fin.
Le défaut ne doit pas être baissé pour faire passer des runs.

`-AllowBusy` force la mesure malgré un environnement non conforme ; le script
écrit alors `ENVIRONMENT_OVERRIDDEN` et les chiffres sont « enregistrés, pas un
verdict ».

## Utilisation

```powershell
# depuis la racine du dépôt, machine au repos
powershell -ExecutionPolicy Bypass -File tools\perf\latency_gate.ps1
```

Options utiles : `-Runs 1000 -Warmup 200 -Repetitions 3 -Attempts 3` (défauts),
`-Metric preprocess` pour cibler un étage, `-Exe <chemin>` pour un autre binaire,
`-AllowBusy` pour mesurer malgré un environnement non conforme, `-SkipPrewarm`
pour ne pas jeter le premier processus.

Avant la mesure, un premier processus est lancé puis jeté : le premier
démarrage paie le mapping des DLL depuis le disque et la montée en fréquence du
GPU, ce n'est pas une latence par frame. Un lot trop dispersé (CoV > 10 %)
est rejoué jusqu'à `-Attempts` fois, et c'est le lot au CoV le plus faible qui
est gardé : on redonne une chance à la machine d'être calme, on ne relâche
jamais la règle.

## Règles de la porte

- **Métrique par défaut : P99 total** (queue de latence, pas la moyenne).
- **Plafond = max(baseline × 1,05 ; baseline + 2 ms)**. Un étage n'échoue que
  s'il dépasse **à la fois** +5 % relatif et +2 ms absolu : sous ~4 ms, 5 % est
  plus petit que le bruit de la machine, le plancher absolu évite les faux rouges.
- **CoV imprimé** pour le percentile mesuré, sur les répétitions. Au-delà de
  10 %, verdict `NOISY` : on ne conclut pas.
- Le script vérifie aussi `status=ok`, `runs`, `warmup` et le nom du GPU
  enregistrés dans la baseline ; une baseline d'une autre machine n'est pas
  comparable.

## Mesure

`ai.exe --benchmark-providers --bench-e2e` exécute une frame synthétique
résidente (pas de capture écran), horodatée au QPC, et découpe chaque itération
en `acquire / preprocess / inference / postprocess / send_input`. Le résumé CSV
(`benchmark_results/provider_benchmark_e2e.csv`) porte des colonnes
`<étage>_p50_ms|p95_ms|p99_ms`, plus `frame_age_*` (fraîcheur DXGI, lecture
seule). Le script écrit son propre CSV temporaire pour ne lire que sa propre
ligne.

**Attention** : l'étage `send_input` du banc est un stub QPC, pas une vraie
injection. Le coût réel de l'appel `SendInput` se mesure à part avec
`tools/probe/sendinput_latency_probe.cpp` (10 000 appels, alternance (+1,0) /
(-1,0), curseur remis en place). Mesuré le 2026-12-14 sur cette machine :
p50 ≈ 47-50 µs, p95 60-78 µs, p99 80-151 µs (2 runs). C'est le coût de l'appel
**user-mode**, pas la latence jusqu'au photon ni celle du périphérique.

## Baseline

`tools/perf/baseline.json` versionne les valeurs de référence (médiane de 3
répétitions de 1000 runs, warmup 200, premier processus jeté) avec la machine
(CPU, RAM, compilateurs, VM mesurés au moment de la capture). Elle se met à
jour **uniquement** après un changement mesuré et volontaire :

```powershell
powershell -ExecutionPolicy Bypass -File tools\perf\latency_gate.ps1 -UpdateBaseline
```

Une capture de baseline réessaie jusqu'à `-Attempts` lots et garde le **lot le
plus rapide** parmi ceux qui passent le contrôle de CoV : un hôte chargé est
lent de façon stable, ce n'est pas une référence. Et une baseline ne monte
jamais toute seule : si la mesure est au-dessus de la valeur existante, le
fichier est conservé (il faut `-ForceBaseline` pour l'écraser après un
changement assumé).

Rejouer la porte sans `-UpdateBaseline` sur le binaire courant doit donner
`PASS`. Si le verdict est `NOISY` ou `ENVIRONMENT_NOT_IDLE`, ne pas mettre à
jour la baseline : refaire la mesure sur une machine au repos.

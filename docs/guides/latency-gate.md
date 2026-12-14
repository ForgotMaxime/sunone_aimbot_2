# Porte de latence locale (P99)

Mesure la latence end-to-end de `ai.exe` et la compare à une baseline versionnée.
**Cette porte tourne en local uniquement** : pas de CI hébergée, pas de runner GPU.
Un hôte chargé rend les percentiles inutilisables ; le script lit la charge CPU
et refuse de conclure (verdict `NOISE`) quand la dispersion dépasse 10 %.

## Utilisation

```powershell
# depuis la racine du dépôt, machine au repos
powershell -ExecutionPolicy Bypass -File tools\perf\latency_gate.ps1
```

Sortie : tableau P50/P95/P99 par étage, comparaison à la baseline, verdict.

Codes de sortie :

| code | verdict | sens |
|---|---|---|
| 0 | `PASS` | P99 sous le plafond |
| 1 | `FAIL` | P99 au-dessus du plafond |
| 2 | erreur | binaire absent, bench KO, baseline absente |
| 3 | `NOISE` | CoV > 10 % (ou hôte chargé > 25 %) : aucune conclusion |

Options utiles : `-Runs 1000 -Warmup 200 -Repetitions 3 -Attempts 3` (défauts),
`-Metric preprocess` pour cibler un étage, `-Exe <chemin>` pour un autre binaire,
`-AllowBusy` pour mesurer malgré un hôte chargé, `-SkipPrewarm` pour ne pas
jeter le premier processus.

`-AllowBusy` sert au diagnostic, pas au verdict : un hôte saturé mais *stable*
garde un CoV faible et peut sortir un FAIL qui ne dit rien du binaire (mesuré :
57 % de charge, P99 16,99 ms, CoV 8,8 %). Sans `-AllowBusy`, la porte refuse de
mesurer au-dessus de 25 % de charge (verdict `NOISE`, exit 3).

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
  10 %, verdict `NOISE` : on ne conclut pas.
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

## Baseline

`tools/perf/baseline.json` versionne les valeurs de référence (médiane de 3
répétitions de 1000 runs, warmup 200, premier processus jeté) avec la machine et
la configuration du bench. Elle se met à jour **uniquement** après un changement
mesuré et volontaire :

```powershell
powershell -ExecutionPolicy Bypass -File tools\perf\latency_gate.ps1 -UpdateBaseline
```

Une capture de baseline réessaie jusqu'à `-Attempts` lots et garde le **lot le
plus rapide** parmi ceux qui passent le contrôle de CoV : un hôte chargé est
lent de façon stable, ce n'est pas une référence. Et une baseline ne monte
jamais toute seule : si la mesure est au-dessus de la valeur existante, le
fichier est conservé (il faut `-ForceBaseline` pour l'écraser après un
changement assumé). Sans cette règle, un passage sur une machine occupée
transformerait la porte en tampon.

Rejouer la porte sans `-UpdateBaseline` sur le binaire courant doit donner
`PASS`. Si le verdict est `NOISE`, ne pas mettre à jour la baseline : refaire la
mesure sur une machine au repos.

# Tour B — crédibilité des tests (presets `ci` / `ci-asan`)

Date : 2026-12-09 · branche `test/b-credibility` · base `1b80db71`.

## Ce qui change

- `CMakePresets.json`
  - `outputOnFailure` déplacé dans l'objet `output` (schéma CTest ; le champ
    était au niveau racine du testPreset, ce qui rendait **tout** `cmake
    --list-presets` invalide avec CMake 4.4).
  - testPreset `ci` : JUnit `build/ci/test-results.xml`, filtre de labels
    `unit|runtime|node|python`.
  - configurePreset `ci-asan` (hérite de `ci`, `binaryDir` `build/ci-asan`,
    `/fsanitize=address` en compile et link, `ASAN_SAVE_DUMPS` en cache),
    buildPreset et testPreset `ci-asan` (JUnit `build/ci-asan/test-results.xml`).
- `CMakeLists.txt` : `LABELS` ajoutés aux tests existants, aucune autre
  modification (aucun test renommé, aucun `add_test` déplacé).

## Répartition des labels

| label   | tests |
|---------|-------|
| unit    | `overlay_window_geometry_regressions`, `postprocess_golden_regressions` |
| runtime | `input_runtime_regressions`, `vision_outputs_regressions` |
| node    | `node_graph_regressions`, `node_config_migration`, `config_migrate_regressions`, `node_editor_input_regressions` |
| python  | `workflow_mcp_protocol_regressions` (seulement si Python3 est trouvé) |

Critère : ce que le test exerce, pas sa durée. `unit` = logique pure sans
backend/modèle/OS runtime ; `runtime` = vraie boucle worker/contrôle ou
pipeline vision **sans** CUDA, inférence ORT, capture ni périphérique ;
`node` = graphe de nœuds, migration config, éditeur ; `python` = tests Python
workflow/MCP.

Le filtre `include.label` est en regex et matche **chaque** label
individuellement, donc `unit|runtime|node|python` sélectionne l'ensemble des
tests actuels : le gate `ci` garde exactement la sémantique d'avant. Des
sous-ensembles restent possibles avec `ctest --preset ci -L runtime` etc.
Ajouter le label `python` au filtre (plutôt que l'exemple `unit|runtime|node`
du brief) évite de faire disparaître silencieusement le test MCP du gate.

## ASan MSVC : compatibilité runtime

Contrairement à l'hypothèse du brief, `/fsanitize=address` **est** compatible
avec les CRT statiques. Doc Microsoft (« AddressSanitizer language, build, and
debugging reference ») : « The code produced with this option works with static
and dynamic CRTs (for example, /MD, /MDd, /MT, and /MTd). » Vérifié sur cette
machine : `cl /fsanitize=address /MT /Zi` + exécution → rapport ASan correct
(`global-buffer-overflow`). Donc **aucune** cible n'a besoin d'être modifiée
pour son `MSVC_RUNTIME_LIBRARY "MultiThreaded..."`.

Deux vraies contraintes, elles, mesurées :

1. **DLL ASan sur le PATH.** Un binaire `/MT` linke quand même
   `clang_rt.asan_dynamic-x86_64.dll`. Lancé hors prompt développeur :
   `STATUS_DLL_NOT_FOUND` (0xC0000135). `ctest --preset ci-asan` doit donc
   tourner depuis un prompt VS (vcvars64) ou avec le `bin\Hostx64\x64` du
   MSVC sur le PATH — sinon tous les tests échouent pour une raison qui n'a
   rien à voir avec le code.
2. **Incompatibles avec ASan** (doc MSVC) : `/ZI` (edit-and-continue), `/RTC`,
   `/INCREMENTAL`, PGO. Le projet n'utilise ni `/RTC` ni `/ZI`
   (`grep /RTC|/ZI` sur `CMakeLists.txt` : aucun résultat) et le build preset
   est Release ; rien à changer.

## ASAN_SAVE_DUMPS

Le runtime MSVC traite cette variable comme un **nom de fichier**, pas un
répertoire : il écrit `<valeur> .<pid>.dmp`. Mesuré : avec
`ASAN_SAVE_DUMPS=<dir>/asan-dumps`, le fichier atterrit à côté
(`asan-dumps .8140.dmp`, 0 octet) ; avec
`ASAN_SAVE_DUMPS=<dir>/asan-dumps/asan`, il atterrit bien dans le répertoire
(`asan .5928.dmp`, ~84 Mo). Le preset utilise donc la seconde forme et le
répertoire `build/ci-asan/asan-dumps` doit exister avant le run
(`New-Item -ItemType Directory build/ci-asan/asan-dumps`). Les dumps ne sont
écrits qu'en cas d'erreur ASan.

## Preuves (CMake 4.4.4, Ninja 1.13.2)

```
cmake --list-presets=all   -> exit 0, ci + ci-asan listés
cmake --list-presets=build -> exit 0
cmake --list-presets=test  -> exit 0
python -c "import json;json.load(open('CMakePresets.json'))" -> exit 0
cmake --preset ci          -> exit 1, "Microsoft.ML.OnnxRuntime.DirectML
                              package directory was not found"
```

Le configure `ci` échoue **avant** la section tests : `packages/` (NuGet
DirectML/ONNX) et OpenCV DML ne sont pas présents dans ce worktree, et le brief
interdit de télécharger sans le dire. `ctest --preset ci` n'a donc pas été
exécuté ici ; le repeat-until-fail reste celui mesuré par l'orchestrateur sur
`build/cuda` (4 tests, 20 itérations, exit 0, 62,77 s).

Sémantique du filtre et du JUnit validée hors dépôt avec un projet jetable
(`Ninja Multi-Config`, mêmes clés de preset, 3 tests labellisés) :
`ctest --preset probe` → 3/3 passés, `test-results.xml` écrit, résumé par label
affiché, et `environment` du testPreset bien propagé au processus de test
(`ASAN_SAVE_DUMPS` lu côté test).

## Tour de correction : cuda-asan réellement exécuté

Le preset `ci-asan` reste en DML (packages absents, non configurable hors
ligne). La variante exécutable est `cuda-asan` : `AIMBOT_USE_CUDA=ON`,
`BUILD_TESTING=ON`, `AIMBOT_ASAN=ON`, `binaryDir` `build/cuda-asan`.

- `AIMBOT_ASAN=ON` ajoute `/fsanitize=address` **uniquement** aux 8
  exécutables de test, plus `/Z7` et un PDB lié. `ai` et les sources `.cu`
  restent non instrumentés.
- `CMAKE_MSVC_DEBUG_INFORMATION_FORMAT=Embedded` ne marche pas ici :
  `cmake_minimum_required(3.24)` laisse CMP0141 en OLD, la variable est ignorée
  et cl émet `warning C5072: ASan activé sans informations de débogage`.
  D'où `/Z7` explicite sur les cibles de test.
- Sous ASan, `node_editor_input_regressions` prend 48–51 s : son `TIMEOUT 30`
  le tue. Le build ASan porte donc ses timeouts à 180 s (worker loop) et
  300 s (preview) ; aucune assertion n'est modifiée.

Mesures (machine au repos, même arbre source) :

| run | commande | total ctest | résultat |
|---|---|---|---|
| ASan | `ctest --preset cuda-asan` | 81,61 s | 9/9, 0 rapport ASan, 0 dump |
| normal | `ctest --test-dir build/cuda-release -C Release` | 12,21 s | 9/9, 0 marqueur ASan |

Facteur ASan = 81,61 / 12,21 = **6,7x**. `build/cuda-release` a été configuré
avec `-DBUILD_TESTING=ON` (le preset `cuda-release` garde `BUILD_TESTING=OFF`).

Artefacts : ASan dans `b-tests/build/cuda-asan/Release`, normal dans
`b-tests/build/cuda-release/Release`. Le `build/cuda` du dépôt principal est
intact (aucune écriture de code, seulement les logs CTest de la vérification) :
`ctest --test-dir .../sunone/build/cuda -C Release` → 9/9 en 9,51 s au repos.
Un binaire normal lancé avec `PATH=C:\Windows\System32` passe (`exit 0`) et
`dumpbin /DEPENDENTS` ne liste aucun `clang_rt.asan*` : la config normale
n'exige pas le runtime ASan.

Flake observé : le premier run sur `build/cuda` (principal) a échoué sur
`node_graph_regressions` (« Unchanged point data retained a stale error preview
after recovery ») alors qu'un build ninja tournait en parallèle ; relancé au
repos, 9/9. Le test est sensible à la contention, pas à ce changement.

## B4 — flake sous charge : non reproduit

55 exécutions de `node_graph_regressions`, zéro échec :

| charge | exécutions | résultat |
|---|---|---|
| 16 boucles CPU (1 par cœur, 75 s) | 10 (binaires b-tests) + 15 (binaires du principal) | 0 échec |
| rebuild ninja réel (`ai`, `input_runtime_tests`, `node_graph_tests`) | 10 (binaires du principal) | 0 échec |
| `ctest -R node_graph_regressions --repeat until-fail:20` + 16 boucles CPU | 20 | 0 échec, 62,92 s |

Le chemin est déterministe à la lecture : `Fixture::estimateMotion` renvoie
toujours une vélocité `{10,0}` avec `ready=true` (l'entrée Reset n'est pas
connectée), `projectPoint` est pur, et la seule horloge du test est le throttle
du preview (`max_fps=15`, 66,7 ms) comparé à `updatedAt`, avec des pauses de
35 et 75 ms. Aucune correction n'a donc été faite : modifier le test sans cause
identifiée serait du bricolage. Risque résiduel : un échec observé une fois
sous charge réelle n'est pas expliqué, et l'absence de reproduction n'est pas
une preuve d'absence de bug.

Mesure de sortie : `ctest --test-dir build/cuda-release -C Release` → 9/9,
10,89 s, machine au repos.



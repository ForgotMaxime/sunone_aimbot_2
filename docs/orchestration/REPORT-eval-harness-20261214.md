# Rapport — instrument d'évaluation de la qualité de détection (2026-12-14)

Branche `feat/eval-harness`. Outil autonome, Python 3.14 **stdlib uniquement**
(numpy n'est pas installé sur cette machine, rien n'a été installé).

## Fichiers modifiés

| Fichier | Nature |
|---|---|
| `tools/eval/detect_eval.py` | l'outil : labels YOLO + prédictions JSON/CSV → AP50-95 et rappel par bucket en pixels natifs |
| `tools/eval/README.md` | usage, règle d'appariement, fixture, limites |
| `tools/eval/make_toy_fixture.py` | génère l'image PNG et les labels de la fixture (déterministe) |
| `tools/eval/fixtures/toy/` | image 100×100, labels, `predictions.json`, `expected.json` |
| `tools/eval/tests/test_fixture.py` | test golden : lance l'outil sur la fixture, compare aux valeurs calculées à la main (JSON **et** CSV) |
| `CMakeLists.txt` | cible ctest `eval_harness_fixture` (label `python`, timeout 60) |
| `docs/guides.md` | lien vers le README de l'outil |

## Commandes (codes de sortie)

| Commande | exit | extrait |
|---|---|---|
| `python tools\eval\make_toy_fixture.py` | 0 | `fixture written to …\fixtures\toy` |
| `python tools\eval\detect_eval.py --images … --labels … --predictions … --json …` | 0 | tableau ci-dessous |
| `python tools\eval\tests\test_fixture.py` | 0 | `json input: …`, `csv input: …`, `eval_harness_fixture passed` |
| `ctest --test-dir build/cuda -C Release` | 0 | **11/11**, dont `eval_harness_fixture` (0,27 s) |

## Valeur attendue vs valeur trouvée (fixture)

Valeurs attendues, dérivées à la main (voir README) :

| bucket | gt | det | tp | AP50-95 attendu | recall attendu | trouvé |
|---|---|---|---|---|---|---|
| `<8` | 2 | 4 | 2 | 1.0000 | 1.0000 (2/2) | **identique** |
| `8-16` | 2 | 3 | 2 | 1.0000 | 1.0000 (2/2) | **identique** |
| `16-32` | 1 | 2 | 1 | 1.0000 | 1.0000 (1/1) | **identique** |
| `>32` | 1 | 0 | 0 | 0.0000 | 0.0000 (0/1) | **identique** |
| global | 6 | 9 | — | 0.8333 (5/6) | 0.8333 (5/6) | **identique** |

La fixture couvre : matchs exacts, un doublon (seconde boîte sur le même objet
→ FP), un faux positif pur, une boîte à **IoU 0.4** (jamais appariée à 0.5+),
une détection à conf **0.30** sous le seuil de rappel 0.4, et trois bornes de
bucket (7.9 px → `<8`, 8.0 px → `8-16`, 32.0 px → `16-32`).

Sortie réelle de l'outil :

```
bucket      gt   det    tp   AP50-95   recall     hits
<8           2     4     2    1.0000   1.0000    2/2
8-16         2     3     2    1.0000   1.0000    2/2
16-32        1     2     1    1.0000   1.0000    1/1
>32          1     0     0    0.0000   0.0000    0/1
global       6     9     -    0.8333   0.8333    5/6
```

Vérification multi-classes hors fixture (smoke, non commitée) : 2 classes,
1 TP chacune + 1 FP → `global AP=1.0000`, `recall 2/2`, et une image sans label
ne provoque ni erreur ni division par zéro (`gt=0`, AP `-`).

## Règles implémentées

- **Bucket** = `sqrt(w_px × h_px)` de la boîte **de référence**, en pixels
  natifs. Bornes : 8.0 → `8-16`, 32.0 → `16-32`, `>32` strictement.
- **Appariement** : par image, par classe, par seuil ; tri par confiance
  décroissante stable, glouton vers la meilleure référence non appariée de même
  classe avec IoU ≥ seuil ; une détection = un objet (le doublon est FP).
  Une détection appariée hors du bucket évalué est **ignorée** pour ce bucket.
- **AP** : aire sous la courbe PR avec enveloppe de précision (all-point, pas
  les 101 points COCO). Multi-classes : moyenne des classes ayant au moins une
  référence dans le bucket.

## Ce que l'outil ne prouve pas (écrit aussi dans le README)

mAP sur un dataset de jeu ≠ qualité en jeu : pas de cible utile, pas
d'occlusion, pas de priorisation, pas de tracker, **pas de timing** (une
détection parfaite à 20 ms est pire qu'une correcte à 3 ms), pas de latence de
sortie.

## Non fait

- Aucun dataset réel : pas de données de jeu étiquetées sous la main, et la
  consigne interdit tout téléchargement. L'outil est validé sur fixtures.
- Pas de courbes PR exportées, pas de CSV par image : la sortie JSON contient
  les agrégats, pas la trace d'appariement.
- Pas de gestion des polygones/segmentation ; boîtes seulement.
- Pas de test de performance de l'outil (volumes de plusieurs milliers
  d'images non mesurés).

## Incertitudes

- Le lecteur de taille d'image gère PNG/BMP/GIF et les JPEG à SOF ; un JPEG
  exotique (arithmétique) échouerait → `--image-size` fournit l'échappatoire.
- L'interpolation « all-point » donne des AP légèrement différentes de COCO
  (101 points) sur des courbes bruitées : c'est documenté, et la comparaison
  fixture est exacte.
- Les images sans référence sont traitées comme fond : leurs détections
  comptent comme FP pour la classe concernée (comportement COCO). À surveiller
  si un dataset contient des images partiellement étiquetées.

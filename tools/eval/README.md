# Detection-quality harness (`tools/eval`)

Pourquoi cet outil existe : la veille dit qu'on ne gagne pas en changeant de
famille de détecteur, mais qu'on gagne sur la **résolution**, l'**assignation**,
la **tête P2** et le **pré-entraînement**. Rien de tout ça n'est prouvable sans
une mesure adaptée. Et le COCO « small » ne l'est pas : il définit la taille en
pixels de l'**image d'origine**, alors que notre détecteur voit une frame
letterboxée 320. Ici, le bucket vient de la **boîte de référence en pixels
natifs**.

## Usage

```powershell
python tools/eval/detect_eval.py `
  --images  <dossier images> `
  --labels  <dossier labels YOLO> `
  --predictions <predictions.json|predictions.csv> `
  [--conf 0.4] [--json out.json] [--image-size WxH]
```

- **images** : `png/jpg/jpeg/bmp/gif`. Le nom du fichier (sans extension) est la
  clé partagée avec les labels et les prédictions.
- **labels** : un `.txt` par image, format YOLO `class cx cy w h` normalisé
  (`cx cy w h` dans `[0,1]`). Une image sans label est traitée comme un négatif.
- **predictions** : JSON (liste d'objets) ou CSV, avec
  `image, class, conf, x1, y1, x2, y2` **en pixels de l'image**.
- `--image-size WxH` : secours si le format d'image n'est pas reconnu (le
  lecteur natif gère PNG, BMP, GIF et JPEG).

## Ce que l'outil sort

| Sortie | Sens |
|---|---|
| `AP50-95` par bucket `<8`, `8-16`, `16-32`, `>32` | moyenne des AP à IoU 0.50:0.05:0.95, par bucket de la boîte **de référence** |
| `recall` à `--conf` (défaut 0.4, le seuil de prod) | global et par bucket |
| `gt`, `det`, `tp` par bucket | sur combien de boîtes on parle |

Le bucket d'une boîte est `sqrt(largeur × hauteur)` en pixels natifs. Bornes :
`8.0` appartient à `8-16`, `32.0` appartient à `16-32`, `>32` ne contient que
strictement plus de 32. `det` compte les **détections** dont la propre boîte
tombe dans le bucket (utile pour voir si le détecteur produit des boîtes de la
bonne taille), `gt` les références, `tp` les bonnes détections à IoU 0.5.

## Règle d'appariement (écrite pour être rejouable à la main)

Par image, par classe, par seuil d'IoU :

1. les détections sont triées par confiance décroissante (tri stable) ;
2. chacune est appariée à la boîte de référence **non encore appariée** de même
   classe avec le meilleur IoU, si cet IoU ≥ seuil ;
3. un objet = une détection : la seconde boîte sur le même objet est un faux
   positif ;
4. une détection qui a apparié une référence **hors du bucket** évalué est
   ignorée pour ce bucket (ni TP ni FP) ; une détection qui n'a rien apparié est
   un faux positif.

L'AP est l'aire sous la courbe précision-rappel avec enveloppe de précision
(interpolation « all-point », pas les 101 points de COCO). Pour plusieurs
classes, `AP50-95` d'un bucket est la moyenne des classes qui ont au moins une
référence dans ce bucket ; l'appariement reste strictement par classe.

## Validation (fixture déterministe)

`make_toy_fixture.py` écrit `fixtures/toy` : une image 100×100, six références
de tailles 4 / 7,9 / 10 / 8 / 32 / 40 px et neuf prédictions :

| Cas | Boîte | Attendu |
|---|---|---|
| exactes | 7,9 / 10 / 8 / 4 / 32 px | TP |
| doublon | seconde boîte sur l'objet 10 px | FP |
| faux positif pur | (70,20)-(74,24) | FP |
| juste sous IoU | (0,0)-(16,40) vs (0,0)-(40,40), IoU 0.4 | FP (aucun IoU ≥ 0.5) |
| sous le seuil de conf | 0.30 sur l'objet 4 px déjà couvert | FP |

Valeurs attendues, calculées à la main :

| bucket | gt | det | tp | AP50-95 | recall@0.4 |
|---|---|---|---|---|---|
| `<8` | 2 | 4 | 2 | **1.0** | **1.0** (2/2) |
| `8-16` | 2 | 3 | 2 | **1.0** | **1.0** (2/2) |
| `16-32` | 1 | 2 | 1 | **1.0** | **1.0** (1/1) |
| `>32` | 1 | 0 | 0 | **0.0** | **0.0** (0/1) |
| global | 6 | 9 | — | **0.8333** (5/6) | **0.8333** (5/6) |

L'outil retrouve exactement ces valeurs (`tests/test_fixture.py`, cible ctest
`eval_harness_fixture`, entrées JSON **et** CSV). `fixtures/toy/expected.json`
garde la sortie de référence.

```powershell
python tools/eval/tests/test_fixture.py     # exit 0 = valeurs exactes
ctest --test-dir build/cuda -C Release -R eval_harness_fixture
```

## Ce que cet outil ne prouve pas

- **mAP sur un dataset de jeu n'est pas la qualité en jeu** : pas de notion de
  cible utile (tête vs mur), pas d'occlusion, pas de priorisation de la cible
  la plus proche, pas d'interaction avec le tracker.
- **Pas de timing** : une détection parfaite à 20 ms est pire qu'une détection
  correcte à 3 ms. La latence se mesure avec `tools/perf/latency_gate.ps1`.
- **Pas de latence de sortie** : voir `tools/probe/sendinput_latency_probe.cpp`.
- Le bucket en pixels natifs dépend de la résolution de capture : deux datasets
  à des résolutions différentes ne sont pas comparables sans le dire.
- Les labels YOLO sont supposés justes : un label bruité fabrique un faux
  positif et fait chuter l'AP sans que le modèle soit en cause.

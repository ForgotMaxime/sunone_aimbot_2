# REPORT T4 — humanizer mesuré

> **STATUT : CLOS le 2026-12-09.** Baseline mesuré, spike Renderer mesuré, Planner
> écarté, capture native **abandonnée** après l'incident système USBPcap (§6).

Campagne T4, 2026-12-08. Orchestrateur : session
`orca_session_id:91588d0d-05d6-4afd-8710-819eaabd52ec`, dispatch `ctx_76b4311da03a`.
Run Orca `run_c53f90717c25`. Worktrees : `t4a-texture19` (mesure), `t4b-renderer`
(spike), `t4-docs` (ce rapport). Aucun push, aucun merge, aucun fichier produit
modifie.

> Convention du rapport : **mesuré** = commande + exit code + artefact reproductible,
> vérifié par l'orchestrateur en rejouant l'analyse. **non mesuré** = pas de mesure.

---

## 1. Resultat

| Sous-tour | Question | Reponse |
|---|---|---|
| T4a | Le humanizer actuel produit-il une texture 1 kHz plus humaine qu'un mouvement naïf ? | **Non mesurable comme gain.** À la cadence produit (60 Hz), il est statistiquement indistinguable d'une rampe linéaire naïve (0,4906 vs 0,4996 ; marge 1,8 %, portée par une seule feature). À 1 kHz, la distance dépend d'un transport non mesuré (11,4× ou 2,9× le plancher selon le modèle d'expansion). |
| T4a | Y a-t-il un baseline chiffré ? | **Oui.** Plancher humain split-half 0,2529 (60 Hz, médian) ; à 1 kHz 0,2857 en moyenne et 0,2723 en médiane. Humanizer : 1,94× (60 Hz), 11,4× queue-drain et 2,9× spread (1 kHz, moyenne). Coût 3,1 µs/appel. |
| T4a | L'instrument est-il validé ? | **Non.** Verdict pré-enregistré FAIL : le contrôle `f` (humain permuté) bat `e` (humain disjoint) à 60 Hz, et le classement b/c s'inverse entre expansions à 1 kHz. Aucune conclusion produit n'en est tirée. |
| T4b | Le Renderer C99 apporte-t-il la texture manquante, à quel coût ? | **Oui, avec réserve.** 68,1 % de distance en moins sur le humanizer (1,6733 → 0,5338, plancher 0,2723), **24,0 µs/appel** (< 100 µs), déterministe 32/32, 0 rapport à intention nulle, déplacement conservé à 1-2 counts. Gain stable quand on retire les 1-2 features dominantes. |
| T4c | Le Planner ABCurves est-il intégrable ? | **Non** pour la dépendance (Python/NumPy/Numba/PyTorch). Idées transposables listées avec coût, §4. |

**Recommandation : DIFFÉRER l'intégration, garder le Renderer comme seul candidat.**
Le chiffre qui la justifie : le humanizer actuel est à **1,94× le plancher humain et à
1,8 % d'une rampe linéaire naïve** à sa cadence réelle, donc il n'y a rien à préserver ;
le Renderer, lui, fait **−68,1 %** de distance pour **24 µs/appel**, sous le seuil de
0,1 ms. Mais il ne peut pas être intégré maintenant : il exige un profil de 256
rapports **1 kHz authentiques** de l'utilisateur, et le produit n'a aucun chemin de
capture 1 kHz (il décide à 60 fps). Sans ce profil, le composant est inutilisable.
Vendorer le runtime C99 + le modèle 44 484 o est en outre une décision de dépendance
qui appartient au superviseur, pas à l'orchestrateur.

Ce qui n'est **pas** recommandé : intégrer les idées du Planner (coût d'intégration
sans gain mesuré) ; et intégrer les correctifs lot 1 / lot 2, car le contrôle négatif
de T4a est en FAIL et la règle interdit de toucher au produit avant un instrument
validé.

---

## 2. T4a — baseline Texture19

### 2.1 Ce qui a été mesuré, et comment

- Métrique : `abcurves/texture.py` d'ABCurves, **copié verbatim** (en-tête de 7 lignes
  ajouté, corps byte-identique ; sha256 source `298dee37c5210eb7c9aa2a99b4f81bc6ca0202f43a747ec5e8d36d6e54d22830`).
  19 features, W1 sur 199 quantiles intérieurs, agrégat = moyenne puis médiane.
- Échelle : IQR par feature du corpus humain (le vecteur d'échelle d'ABCurves n'est
  pas publié). Unité « IQR humain ». **Non comparable numériquement** aux 0,150 /
  0,263 / 0,639 publiés ; seule la structure (rapport au plancher) l'est.
- Corpus : `web/data/motion.json.gz` d'ABCurves, CC BY 4.0,
  sha256 `b8042fb57120b1b073a2217b5a701f702c71cc4c9673079514fcd6f510ce09d4`,
  43 flux 1 kHz réels décodés, 32 primaires (99-480 ms, 22-350 counts), 11 non primaires.
  Attribution : « ABCurves datasets — Optima Manent ».
- Flux produit : banc headless `tools/t4a/humanizer_texture_harness.cpp` qui appelle le
  **vrai chemin** `MouseThread::graphWindMotion(nodeKey, movement, node)` (32 cibles
  scriptées × 8 configs × 4 passes indépendantes). Aucune capture en jeu, aucun HID.
- Contrôle négatif : 6 signaux pré-enregistrés (a humain split-half, b humanizer ON,
  c linéaire naïf, d bruit uniforme, e humain disjoint, f humain permuté), plus
  fragilité par feature.

### 2.2 Chiffres (reproduits par l'orchestrateur)

Cadence produit 60 Hz, agrégat médian, passe 4 (décisionnelle) :

| Signal | Distance (IQR) | / plancher |
|---|---:|---:|
| a humain split-half (plancher) | 0,2529 | 1,00 |
| e humain disjoint (11 vs 32) | 0,4728 | 1,87 |
| **b humanizer `wind`** | **0,4906** | **1,94** |
| b humanizer `fitts` | 0,5135 | 2,03 |
| **c rampe linéaire naïve** | **0,4996** | **1,98** |
| d bruit uniforme | 0,5505 | 2,18 |
| f humain permuté | 0,0609 | 0,24 |

1 kHz, agrégat moyen (v1), passe 4 :

| Config | queue-drain | /plancher | spread | /plancher |
|---|---:|---:|---:|---:|
| off (1 rapport/événement) | 3,505 | 12,27 | 2,517 | 8,95 |
| wind | 3,275 | 11,46 | 0,834 | 2,92 |
| fitts | 3,243 | 11,35 | 0,848 | 2,97 |
| c linéaire | 2,357 | 8,25 | 1,110 | 3,89 |
| d uniforme | 4,739 | 16,59 | 0,697 | 2,44 |
| plancher | 0,2857 | 1,00 | 0,2811 | 1,00 |

Coût mesuré de `graphWindMotion` : 2,2 µs/appel (off), 3,1 (wind), 3,7 (all),
p95 ≤ 5,0 µs. Pass-to-pass ≤ 3,9 %.

### 2.3 Verdict et limites

- **FAIL de calibration, pré-enregistré, non contourné.** Trois raisons distinctes,
  toutes documentées :
  1. à 1 kHz, le classement b vs c **s'inverse** entre `queue-drain` et `spread` :
     c'est le modèle de transport qui décide. Le transport réel est **non mesuré**
     (pas de capture Raw Input à nous).
  2. à 60 Hz, **4 des 19 features sont structurellement inapplicables** : `bp_80_200`
     et `bp_200_500` sont identiquement nulles (Nyquist = 30 Hz), `bp_30_80` et
     `hf_power` ne peuvent capter que la raie de Nyquist (artefact de parité). La
     bande 10-30 Hz reste valide. Le panneau Texture19 n'est donc pleinement valide
     qu'à 1 kHz ; le diluer à 60 Hz écrase l'écart humain/synthétique de 11× à 2×.
  3. le contrôle `f` (permutation) est mal conçu à 60 Hz : la plupart des features y
     sont invariantes à l'ordre, donc `f` reste proche du corpus (0,0609). Erreur de
     spécification de l'orchestrateur, pas du worker.
- **Ce qui reste solide** : la métrique sépare l'humain du synthétique (0,25-0,29 vs
  0,47-0,55 à 60 Hz ; 0,29 vs 2,4-4,7 à 1 kHz). Le humanizer **n'apporte pas** de
  texture mesurable par rapport à un linéaire naïf. La marge b<c (1,8 %) est portée par
  `sign_flip_rate` (36,3 %) et disparaît si on la retire.
- **Fait indépendant de l'instrument** : `sunone_aimbot_2/mouse/mouse.cpp:454-457`
  arrondit par sous-pas puis `continue` si les deux axes arrondissent à 0 → le produit
  **n'émet jamais de rapport nul**. `zero_rate` produit = 0 par construction, humain
  ~0,36. C'est une absence structurelle de texture, vérifiable à la lecture et non
  dépendante d'un modèle d'expansion.
- Une seule itération d'instrument avait été pré-enregistrée ; elle a échoué ; **pas
  de round 4**. T4a s'arrête sur un baseline mesuré mais non validé pour trancher le
  rang des synthétiques.

### 2.4 Artefacts

`docs/evidence/t4/` (branche `tools/t4a-texture19`, commits `695e292f`, `7d21cd5f`,
`7377dca3`, `530c671b`, `6214ac0a`) : `PREREGISTRATION.md` (sha256 `02807dfa…`,
tardif déclaré, passes 1-3 antérieures conservées), `PREREGISTRATION-V2.md` (sha256
`141c5b23…`, 20:27:57, passe 4 à 20:32:20), `RESULTS.md`, `RESULTS-V2.md`,
`results.json`, `results_v2.json`, `human_corpus.json`, `streams/*.csv`,
`tools/t4a/{analyze.py,analyze_v2.py,texture19.py,texture_rate.py,metric_core.py,controls.py,humanizer_texture_harness.cpp,build_harness.bat}`.

---

## 3. T4b — spike Renderer C99

### 3.1 Dispositif

- Runtime C99 d'ABCurves **vendorisé non modifié** dans `tools/t4b/abcurves/`
  (MIT, provenance + sha256 par fichier). Version 1.5.0 : `main` amont est passé en 2.0
  avec un autre blob, rejeté par le loader ; la version retenue est celle du release
  gelé, cohérente avec `results/detection/renderer_oracle_b80.json`.
- Modèle : `renderer_global_h80.bin`, 44 484 o, sha256
  `8fea217f76c3f501dab9576cbac5cd26970d30d01eedb95da3ca3946a0f52f8b` — vérifié par le
  loader (un modèle corrompu est refusé, exit 3).
- Intention : colonnes `sx, sy` de `stream_wind_p4.csv` (T4a), cumul épinglé aux
  frontières `round(k*1000/60)` ms puis interpolation linéaire, delta par ms quantifié
  en Q16. 32 cibles, 7 651 ms de flux.
- Profil : 256 rapports humains **natifs 1 kHz** (`continuous/H04`), flux Renderer
  **gardé d'un bout à l'autre**, pas de reset.
- Le Renderer émet **nativement à 1 kHz** : aucune expansion inventée de son côté. Côté
  humanizer, la référence A reste `queue-drain` (T4a), donc dépendante du transport —
  c'est la réserve, pas le Renderer.

### 3.2 Mesures (reproduites par l'orchestrateur)

Re-run de `tools/t4b/run_spike.py` : **K1 à K7 identiques** au rapport du worker.

| Critère | Mesure | Verdict |
|---|---|---|
| K1 coût `abc_online_step` seul | p50 **24,0-24,4 µs** (2 runs × 50 000 appels), p95 26,6-26,7, p99 36 | **PASS** (< 100 µs) |
| K2 préparation profil / `begin` | 3 870-4 083 µs au total (p50 14,8-15,4 µs/rapport), `begin` 6,6 µs | mesuré, hors chemin chaud |
| K3 mémoire | état 5 088 o, vue modèle 208 o, rapport 4 o (identiques au README amont) | mesuré |
| K4 déterminisme | 32/32 flux byte-identiques, 3 runs | **PASS** |
| K5 bruit à intention nulle | 0 rapport non nul sur 10 000 ticks | **PASS** |
| K6 conservation du déplacement | erreur médiane 0, max 1 count (X) / 2 counts (Y) | mesuré |
| K7 Texture19 1 kHz | A = 1,6733 ; **B = 0,5338** ; plancher 0,2723 | **PASS avec réserve** |

K7 en détail : gain **68,1 %** sur A, dispersion run-to-run 3,04 % (4 passes T4a) ;
le gain survit au retrait de la feature la plus contributive (68,18 %) et des deux
premières (68,25 %) → il ne repose pas sur 1-2 features. Ratios : A = 6,14× le
plancher, **B = 1,96×**. La distance A reproduit exactement la valeur T4a (1,6733),
ce qui valide la chaîne de calcul commune.

### 3.3 Réserves, écrites

- **Un seul profil**, `nonzero_fraction` 0,9727 — atypique (un humain typique est à
  ~0,64 de rapports non nuls). La sensibilité au profil **n'est pas mesurée**. Les
  docs amont rapportent des intervalles qui se recouvrent entre profils, mais ce n'est
  pas reproduit ici.
- B reste à **1,96× le plancher**, dominé par `sign_flip_rate` (24,8 % de sa distance)
  et `active_run_mean_log1p` (13,8 %) : le Renderer n'atteint pas la variabilité
  humaine locale, il s'en approche.
- Le plancher de comparaison (0,2723, médian) est un plancher **split-half**, pas une
  borne inter-individus.
- Coût mesuré sur i5-12600K (Windows 11), pas sur la machine cible du jeu, et sans
  charge CUDA concurrente.

### 3.4 Artefacts

`docs/evidence/t4/T4B-SPIKE.md`, `t4b_metrics.json`, `t4b_streams/` (32 CSV),
`tools/t4b/{abcurves/,model/,renderer_harness.c,build_renderer.bat,run_spike.py}`
(branche `tools/t4b-renderer`, commit `22c35f26`, base `6214ac0a`).

Défaut mineur constaté par l'orchestrateur : `run_spike.py` termine par un
`relative_to(ROOT)` qui lève `ValueError` (exit 1) si `--out` est hors du dépôt, après
avoir écrit tous les fichiers. Le chemin documenté (`--out docs\evidence\t4`) n'est pas
affecté ; à corriger avant un usage hors dépôt.

---

## 4. T4c — décision Planner

**Décision : non pour la dépendance.**

Le Planner ABCurves n'est pas un composant portable : Continuous = 182 708 paramètres
appris, historique 640 ms, 16 têtes ProDMP, commit de 32 ms, dépend de NumPy, SciPy et
NumBa (6 graphes ONNX, opset 17, en référence) ; Static = 369 904 paramètres, PyTorch.
Chargement + prewarm mesurés chez l'auteur : 529 ms (cache NumBa chaud), 5,98 s (cache
vide), imports 63 ms ; appels frais 209-234 µs. Notre produit est un binaire C++20
CUDA/TensorRT sans runtime Python ; embarquer CPython + NumBa + PyTorch pour une boucle
de visée à 60-240 Hz ajoute une dépendance permanente et un risque de déploiement pour
un gain non démontré. Le Planner est donc **écarté**, pas par principe mais par coût
d'intégration.

Seul composant du dépôt avec un runtime C99 sans heap : le **Renderer**, évalué en T4b.

Idées transposables, avec coût estimé. **HYPOTHÈSE** : les coûts en jours et en LOC sont
des estimations d'orchestrateur, pas des mesures ; les critères d'acceptation, eux, sont
mesurables avec l'instrument T4a.

| Idée | Ce que ça règle | Coût estimé (HYPOTHÈSE) | Critère d'acceptation |
|---|---|---|---|
| Accumulateur delta-sigma hystérétique (dette, seuil 0,5, release 32, quiet gate) | émet des zéros réels et conserve le chemin sans arrondi par tick | 80-120 LOC, 0 dépendance, < 0,1 µs/appel, pas de données | erreur de position < 1 count / 1000 ticks à 0,3 count/ms ; **0** count émis à intention nulle sur 10 000 ticks |
| Bruit dépendant de la vitesse + trémor 8-12 Hz + dérive OU | le bruit actuel est identique à l'arrêt et à pleine vitesse = signal direct | 60-100 LOC, ~0,2 µs/appel, réglage sur traces | PSD 8-12 Hz basse/haute vitesse > 2 |
| Balistique + 0-2 corrections | WindMouse produit ~15 pics par mouvement | 100-200 LOC, remplace le profil de vitesse | médiane de pics > 15 % Vmax ≤ 3 sur 200 mouvements |
| Courbure dépendante de la direction | trajectoires trop droites | 30-40 LOC, ~0 | déviation max et écart angulaire par tranche dans l'IQR humain |
| Tirer une variante, jamais moyenner | variance inter-tirages irréaliste | 40-80 LOC + 4-8 gabarits par classe | variance inter-tirages superposable à l'humain (KS non significatif) |
| Timestamps de réception de cible + commit 32 ms | cible mobile traitée comme fixe par frame | 60-100 LOC | latence ajoutée ≤ 32 ms, mesurée ; **décision produit requise** |
| Lissage triangulaire W5 (intention vs texture) | sépare l'intention du rendu | 15 LOC, 0 | outil de mesure seulement |

Non repris : motor ProDMP, sélecteur cohérent, hazards arrêt/redémarrage, freinage C2,
Planner Static — ils exigent les poids appris et l'écosystème Python/PyTorch, ou un
portage de plusieurs semaines, pour un gain non mesuré.

Hors périmètre, et à ne pas affirmer : aucune liste publique vérifiable de features
anti-cheat (Vanguard/FACEIT/VACnet). `zero_rate` et taux de polls sautés par DPI
restent **non mesurés** faute de capture Raw Input à nous.

---

## 5. Reste et limites

### 5.1 Tout ce qui n'a pas pu être mesuré

- **Capture de l'app en jeu**, et le flux de rapports réellement livré au HID/USB.
- **Latence OS/HID** entre l'appel et le rapport physique.
- **Transport réel 60 Hz → 1 kHz** : c'est l'hypothèse qui fait basculer le classement
  humanizer/linéaire, et elle n'est pas mesurée. T4a en dépend à 1 kHz.
- **Flux produit nativement à 1 kHz** : le produit décide à 60 fps, il n'émet pas
  nativement à 1 kHz.
- **`zero_rate` et taux de polls sautés par DPI** sur nos périphériques.
- **Sensibilité du Renderer au profil** : un seul profil testé, de surcroît atypique
  (`nonzero_fraction` 0,97). La variabilité entre profils n'est pas reproduite.
- **Coût du Renderer sous charge CUDA/TensorRT concurrente**, et sur la machine cible.
- **Le rang humanizer vs linéaire naïf** : non tranché (contrôle négatif FAIL).
- **Variance inter-tirages** (idée lot 1) : non mesurée.

### 5.2 Ce qu'il faudrait pour débloquer

Proposition, pas engagement. **Mise à jour du 2026-12-09** : la capture native par
USBPcap est **interdite** (voir §6, incident système). Les seules voies autorisées pour
un corpus natif sont le **journal côté firmware** sur un pont que nous contrôlons
(Teensy / MAKCU) ou l'acceptation d'une **référence externe**. `WM_INPUT` reste
utilisable pour ce qu'il mesure vraiment : présence, identité du périphérique, cadence
médiane en mouvement (~1 kHz) et plancher à 125 Hz hors mouvement, avec 59-62 % de
rapports non visibles dont le mécanisme n'est pas établi.

1. ~~Capture Raw Input maison à 1 kHz~~ : fait en T4d, insuffisant — `WM_INPUT`
   fusionne. Le profil 256 rapports et le corpus natif ne sont pas obtenus par cette voie.
2. Ensuite seulement : re-pré-enregistrer un instrument valide (features dépendantes du
   temps séparées des marges ; pas d'agrégat médian qui noie la structure temporelle),
   puis décider lot 1 / lot 2.
3. Décision superviseur à prendre, indépendante : vendorer un runtime C99 tiers (MIT)
   + un modèle de 44 484 o dans le produit.

### 5.3 État du dépôt

Aucun push, aucun merge, aucun fichier produit modifié. `main` local = `1b80db71`,
worktree principal propre. Branches locales : `tools/t4a-texture19` (`6214ac0a`),
`tools/t4b-renderer` (`22c35f26`), `docs/t4-report` (ce rapport + `QUEUE.md`).

---

## 6. Incident système — USBPcap interdit (2026-12-09)

**Décision durable : USBPcap est interdit dans ce projet.** Ce n'est pas une
préférence de méthode, c'est la conséquence d'un incident mesuré.

| | |
|---|---|
| **Date** | nuit du 2026-12-08 au 2026-12-09 |
| **Cause** | USBPcap 1.5.4.0 installe un **filtre de classe USB sur les root hubs** (`UpperFilters`) pour capturer le trafic. |
| **Symptôme** | les périphériques de l'utilisateur ont cessé de fonctionner, **y compris après plusieurs reboots** ; la machine n'était plus utilisable normalement. |
| **Remédiation** | l'utilisateur est passé par l'environnement de récupération et a restauré un **point de restauration système**. Rien de perdu, mais le coût est réel. |
| **Décision** | USBPcap **interdit** : ne pas le proposer, ne pas le réinstaller, ne pas le présenter comme une option viable. |
| **État résiduel vérifié par le superviseur** | `UpperFilters` vide, service `USBPcap` absent, `C:\Windows\System32\drivers\USBPcap.sys` absent ; seul reste le dossier inerte `C:\Program Files\USBPcap`. **On n'y touche pas** : ni désinstallation, ni nettoyage. |
| **Voies autorisées pour un futur corpus natif** | journal **côté firmware** sur un pont que nous contrôlons (Teensy / MAKCU), ou acceptation d'une **référence externe**. Rien d'autre. |

**Leçon de méthode** : on ne touche pas à la pile USB d'une machine de travail pour
une mesure, quelle que soit la valeur du chiffre attendu. Le chiffre visé était un
corpus 1 kHz ; le prix a été une restauration système. Une mesure qui exige un pilote
de classe sur le bus d'entrée d'une machine de production n'est pas une mesure, c'est
un risque système déguisé en protocole.

Conséquence sur T4 : la **capture native est abandonnée pour raison de risque système
mesuré**. T4 est clos sur le baseline mesuré, le spike Renderer et la décision Planner,
sans profil natif 256 rapports. Les rapports `REPORT-t4e.md` et `REPORT-t4f.md` sont
conservés comme trace technique, mais leur recommandation USBPcap est **caduque** et
marquée comme telle.

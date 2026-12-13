# T4d — capture Raw Input 1 kHz : réponse au transport, outil, état

Campagne T4, suite du REPORT T4 (`docs/orchestration/REPORT-t4.md`). Décisions
superviseur : pas de vendoring du Renderer, pas de lot 1/2, prochain tour = T4d.

---

## 1. Réponse à la question posée : où est produit le flux 1 kHz ?

**Réponse : (a) pour les backends à pont, (c) pour le backend par défaut.** Preuve
fichier:ligne, rien de supposé.

| Fait | Source |
|---|---|
| Backend par défaut = `WIN32`, donc `SendInput` | `config/config.cpp:106` et `config.cpp:474` ; `mouse/MouseInput.cpp:50` et `:58` |
| Cadence de décision = cadence de capture, 60 fps par défaut | `config/config.cpp:62` et `:428` ; `mouse/mouse.cpp:23-30` (bornage 15-500 fps) |
| Chaque tick met jusqu'à 32 steps en file | `mouse/mouse.cpp:934-946` |
| Le worker les envoie un par un, **sans temporisation** | `mouse/mouse.cpp:263-285`, puis `sendMovementToDriver` `mouse.cpp:801-816` |
| Les `(0,0)` sont jetés à trois endroits | `mouse.cpp:250-253` (`queueMove`), `:456-457` (`buildWindSteps`), `:804-807` (`sendMovementToDriver`) |
| Teensy RawHID : un `hid_write` par step | `mouse/Teensy41RawHid.cpp:105-111` et `:182-210` |
| Firmware Teensy : un `Mouse.move` par commande, `loop()` sans pacing | `firmware/teensy41_mouse_bridge/teensy41_mouse_bridge.ino:31-38`, `:104-105`, `:173-174` |
| MAKCU : un `mouseMove` SDK par appel | `mouse/Makcu.cpp:71-79` |
| Affirmation « HID poll ~1 ms » (documentation, pas une mesure) | `firmware/HUMANIZER_JITTER.md:23` |

Conséquences, et c'est ce qui change le design :

1. **Ponts HID (Teensy, MAKCU, KMBOX, Arduino, RP2350)** : l'app envoie N steps en
   quelques dizaines de µs, le périphérique émet N rapports HID, et le polling USB
   cadence la livraison à ~1 ms. Le 1 kHz est donc produit **par l'endpoint et le
   polling**, pas par l'app. Un burst de 60 Hz devient N rapports consécutifs de 1 ms
   puis des polls vides. C'est **exactement l'expansion `queue-drain`** utilisée en T4a :
   elle est physiquement fondée pour ces backends.
2. **Backend par défaut `WIN32`** : il n'existe **aucun flux de rapports 1 kHz**.
   `SendInput` passe par la file d'entrées Windows, qui coalesce. Le `zero_rate` de
   l'app n'a alors aucun sens au niveau HID, et la texture 1 kHz ne peut pas être
   observée sans un backend à pont.
3. **Dans les deux cas**, « `zero_rate` produit = 0 par construction » n'est **pas** le
   `zero_rate` HID : sur un pont, les polls sans rapport sont des zéros dans une
   reconstruction, pas des rapports nuls émis.

Réserve : `bInterval = 1 ms` est une caractéristique matérielle absente du dépôt. C'est
précisément ce que T4d devait mesurer.

---

## 2. Outil T4d (livré, hors produit)

`tools/t4d/` — aucun fichier produit modifié, rien n'est linké à `sunone_aimbot_2/`.

| Fichier | Rôle |
|---|---|
| `t4d_capture.cpp` | `WM_INPUT` + `QueryPerformanceCounter` par rapport, CSV, modes passive/scripted/selftest |
| `build_all.bat` | VsDevCmd x64 + `cl`, point d'entrée unique |
| `t4d_analyze.py` | intervalles médian/p95/max, part > 1,5 ms, `zero_rate` 1 ms, paquet moyen/max, événements, `manifest.json` avec `csv_sha256` |
| `README.md` | mode d'emploi, sens des chiffres, limites |

Sorties : `raw_<participant>_<mode>_<stamp>.csv` (`t_us,dx,dy,session_id,device`),
`targets_<participant>_<stamp>.csv` (positions + horodatages de présentation),
`capture_*.json`, puis `manifest_*.json` + `summary_*.md` par l'analyseur.

## 3. Mesures faites

### 3.1 Session réelle (seule tentative humaine)

| Champ | Valeur |
|---|---|
| session | `c24daa05-5b43-43d3-8d10-4dfbb5486482` |
| participant (déclaré) | `USER`, DPI déclaré 800 |
| mode | passive, 120 s |
| **rapports** | **0** |
| durée | 120 000,8 ms |
| device | `unknown` (aucun rapport reçu ⇒ identité jamais remplie) |
| verdict analyseur | `NO_DATA` |
| sha256 CSV | `2718d683ab87cd482d4a94c021416eb59f6eef2f59a9aeb9c37058954abd2bbb` |

Donc, pour le flux réel : intervalle médian, p95, `zero_rate`, paquet moyen, max =
**non mesuré**. Il n'y a pas de données, et la comparaison aux 43 flux ABCurves
(`zero_rate` médian 0,36 ; paquet moyen 0,77 ; max 12) **ne peut pas être faite**.

Ce n'est pas un échec du chemin de capture. Chaîne de preuve :
1. un `mouse_event` injecté (200,0) puis (−200,120) ressort en `WM_INPUT` avec les
   bons deltas ⇒ le processus de capture partage le bureau de l'injecteur ;
2. cet injecteur voit `GetForegroundWindow()` = « Orca », session 1 = session console,
   comme `explorer.exe` ⇒ il est sur le bureau interactif ;
3. donc la capture aussi. Le zéro n'est pas un défaut d'attachement.

Interprétation la plus probable, écrite comme telle : **aucun mouvement de la souris
physique n'a atteint le PC pendant ces 120 s**. Une souris est bien présente
(Razer Viper Ultimate, `HID\VID_1532&PID_007B&MI_00`, `Win32_PointingDevice`). La
cadence du périphérique reste donc **non mesurée**.

### 3.2 Session d'auto-test (injectée, pas humaine)

`raw_SELFTEST_passive_20261208-205503.csv` : 3 rapports sur 12 008,8 ms, intervalle
médian 313,72 ms, p95 317,47 ms, `zero_rate` 0,9952, paquet moyen 173,33, max 200,
3 événements. Ces valeurs reflètent **mes propres `Sleep(300)`**, pas une cadence
humaine ni un périphérique : c'est un test d'intégration du pipeline, à ne pas citer
comme mesure de texture. Session `TEST` (15 s) : 0 rapport, même conclusion que 3.1.

### 3.3 Borne supérieure, à ne pas surinterpréter

`t_us` est pris **au déqueue du `WM_INPUT`**, pas à l'émission par le périphérique
(champ `timestamp_source` et `note` du JSON de capture). L'intervalle mesuré est donc
une **borne supérieure** de la cadence réelle. Conséquence de méthode : un médian à
1 ms n'aurait pas prouvé un dispositif à 1 kHz (il pourrait être plus rapide et
coalescé), et un médian > 1,5 ms ne distinguerait pas « périphérique plus lent » de
« latence de file ». T4d ne peut pas séparer les deux sans horodatage noyau/USB.

---

## 4. Correction de portée (point 3 du superviseur)

La phrase du REPORT T4 « `zero_rate` produit = 0 par construction, absence structurelle
de texture » est **mal portée** dès que le flux 1 kHz est produit en aval de l'app. Ce
qui est réellement prouvé, et ce qui ne l'est pas :

- **Prouvé** : l'app ne met jamais `(0,0)` dans ses deltas à 60 fps. Trois filtres
  successifs : `mouse/mouse.cpp:250-253` (`queueMove`), `:456-457` (`buildWindSteps`),
  `:804-807` (`sendMovementToDriver`). C'est un fait de code, indépendant de tout
  backend.
- **Non prouvé, et faux à généraliser** : que le flux HID n'ait pas de zéros. Sur un
  pont, les steps partent en `hid_write` immédiats (`Teensy41RawHid.cpp:105-111`,
  `:182-210`), le firmware émet un rapport par commande sans pacing
  (`teensy41_mouse_bridge.ino:31-38`), et le polling USB laisse des **polls vides** :
  un poll vide devient un zéro seulement dans une reconstruction côté PC, ce n'est pas
  un rapport nul émis. Sur le backend par défaut `WIN32` (`config.cpp:106`), il n'y a
  aucun flux de rapports 1 kHz du tout.
- **Re-formulation retenue** : « l'app n'émet aucun zéro dans ses deltas à 60 fps »
  (fait), et « la texture 1 kHz du HID dépend du backend et du polling, non mesurée
  ici » (limite). L'écart mesuré en T4a (1,94× le plancher, à 1,8 % d'une rampe
  linéaire) reste un résultat **au niveau de l'app**, pas une caractérisation du HID.

---

## 5. Limites

- **Un seul participant déclaré, aucun capturé.** Le plancher T4a reste un **proxy
  inter-sources**, pas une borne inter-individus. Une deuxième session du même
  participant donnerait de l'intra-participant, pas de l'inter-individus : il faut un
  second porteur de souris.
- **Cadence non mesurée** : 0 rapport en 120 s, et l'horodatage est un horodatage de
  déqueue (borne supérieure).
- Le DPI est **déclaré** (`--dpi 800`), pas détecté.
- Le mode `scripted` est **compilé, non exercé** : aucun opérateur pour déplacer la
  souris, et consigne de ne lancer aucune capture concurrente. La cible, l'horodatage
  de présentation et le CSV `targets_*` sont implémentés mais non validés en session.
- Rien ne prouve la latence de livraison USB/HID elle-même.

---

## 6. Capture réelle (2 sessions scripted, 2026-12-08)

Après la correction du compte à rebours visible, deux sessions scripted de 20 cibles
(1,2 s par cible) ont été capturées avec un humain au clavier/souris. Même machine,
même périphérique (Razer Viper Ultimate, `VID_1532&PID_007B&MI_00`), même binaire,
`t_us` toujours pris au déqueue.

| Session | rapports | durée du flux | intervalle médian | p95 | part > 1,5 ms | zero_rate 1 ms | paquet moyen | max | events |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| P1 scripted | 8 629 | 22,80 s | **1,025 ms** | 5,11 ms | 29,9 % | 0,622 | 1,73 | 8 | 17 |
| P1-bis scripted | 9 429 | 22,72 s | **1,025 ms** | 5,06 ms | 31,2 % | 0,585 | 1,52 | 9 | 10 |
| smoke passif, 30 s (participant `SMOKE`) | 2 308 | 30,01 s | 8,003 ms | 11,07 ms | 99,8 % | 0,908 | 15,51 | 138 | 17 |
| smoke passif, 45 s (run superviseur, même période que P1) | 3 930 | 45,00 s | 8,003 ms | 12,01 ms | 99,8 % | 0,901 | 13,67 | 77 | 22 |

Les deux runs passifs donnent exactement le même médian (8,003 ms) et ne permettent donc
**pas** de conclure sur la cadence : la borne de déqueue est lâche dès qu'il y a des
trous. Les runs scripted, eux, sont en mouvement continu et donnent 1,025 ms. Le run de
45 s du superviseur a tourné pendant P1 (23:35:31 contre 23:35:38) : ce n'est pas un
run indépendant, il couvre la même fenêtre de mouvement.

Comparaison aux 43 flux ABCurves (`zero_rate` 0,36 ; paquet moyen 0,77 ; max 12) :
`zero_rate` plus haut (0,59-0,90), paquet moyen plus gros (1,5-15,5 selon la densité de
mouvement), max plus bas en scripted (8-9) et plus haut en passif (77-138).
**La comparaison n'est pas valide terme à terme** : nos messages sont coalescés, ce qui
gonfle mécaniquement le paquet et le taux de trous.

### 6.1 Ce que la capture a réellement mesuré

- Pendant le mouvement, le médian est **1,025 ms** : le périphérique et la pile
  délivrent bien du ~1 kHz. La borne de déqueue est donc **serrée** en mouvement continu.
- En passif, le médian est **8,003 ms** sur deux runs indépendants (30 s et 45 s) :
  la borne ne permet alors **pas** de conclure sur la cadence, et un médian >> 1 ms ne
  prouve rien d'autre que des trous (idle ou coalescence).
- Mais **59-62 % des rapports natifs ne sont pas visibles individuellement** :
  22,8 s à 1 kHz ⇒ ~22 800 rapports attendus, 8 629 observés (P1) ; 22,7 s ⇒ ~22 700
  attendus, 9 429 observés (P1-bis). La file de messages Windows fusionne les rapports
  par rafales, d'où un p95 à 5 ms et 30 % d'intervalles > 1,5 ms sur un médian à 1 ms.
  **Correction (T4e)** : le déficit de 62 % est mesuré, le mécanisme ne l'est pas —
  regroupement par la pile Windows ou cadence adaptative du périphérique sont tous deux
  compatibles avec le plancher de 8,003 ms. Voir `REPORT-t4e.md` §3.
- En passif (pointeur immobile), le médian tombe à 8 ms : la cadence observée dépend
  du mouvement, pas seulement du périphérique.
- 16 mouvements exploitables (≥ 5 rapports, ≥ 10 counts) en P1, 10 en P1-bis.

### 6.2 Profil 256 rapports pour le Renderer : **non fourni**

Une fenêtre de 256 **messages** consécutifs couvre 205-210 ms et contient un nombre
inconnu de rapports natifs fusionnés. Un profil Renderer exige 256 rapports natifs
consécutifs sur ~256 ms à 1 kHz. Il manque donc, par fenêtre de 256 ms, environ
**60 % des rapports** (≈ 100 rapports résolus au lieu de 256). Aucune des deux sessions
ne fournit ce profil.

Conséquence de méthode, nouvelle et mesurée : **WM_INPUT ne peut pas produire un corpus
1 kHz ni un profil Renderer**, même avec un humain qui bouge. Il faut lire les
input reports au niveau HID (hidapi sur la collection du périphérique, un rapport par
poll) ou un filtre noyau. C'est le prochain outil, pas une correction de celui-ci.

### 6.3 Deux participants : non atteint

P1 et P1-bis sont la **même personne**, à 32 s d'intervalle. Ce n'est pas une deuxième
identité : le plancher reste un proxy inter-sources, et l'intra-participant est la seule
chose que ces deux passages apportent.

### 6.4 Verdict

`--smoke 30` : **PASS**, 2 308 rapports, device renseigné. La cause du NO_DATA de 120 s
était bien l'immobilité (cause 2), pas le focus : `RIDEV_INPUTSINK` était déjà actif et
l'est resté. Les deux sessions scripted confirment la chaîne de bout en bout, et
révèlent la limite dure : la coalescence de `WM_INPUT`.

---

## 7. État et gate

**Gate T4d : partiellement satisfait, et sa limite est maintenant mesurée.**

- Cadence : **mesurée**. Médiane **1,025 ms** pendant le mouvement sur deux sessions ;
  le périphérique délivre du ~1 kHz.
- Corpus 1 kHz natif : **non obtenu**, et pas pour une raison de temps humain :
  `WM_INPUT` fusionne 59-62 % des rapports natifs. Aucun outil au-dessus de l'API Raw
  Input ne peut corriger ça.
- Profil Renderer 256 rapports : **non fourni** (§6.2).
- Deux participants : **non atteint** (P1 et P1-bis = même personne).

Ce qui reste bloqué, précisément : lire les **input reports au niveau HID** (hidapi sur
la collection du périphérique, un rapport par poll, horodatage QPC par lecture) ou un
filtre noyau. C'est un nouvel outil, pas une correction de celui-ci. Tant qu'il n'existe
pas, T4a ne peut pas être rejoué sur un corpus natif et le Renderer reste sans profil.
L'outil actuel reste utile pour ce qu'il mesure réellement : présence, identité du
périphérique, cadence médiane, et coalescence.

## 8. Correctif `run_spike.py` et recoupement T4b

- Correctif appliqué (`tools/t4b/run_spike.py:589`) : `relative_to(ROOT)` est protégé
  par `try/except ValueError`, donc `--out` hors dépôt ne lève plus.
- Vérifié de bout en bout dans ce worktree : `--out %TEMP%\t4b_outside_repo` → **exit 0**,
  et les chiffres T4b se reproduisent à l'identique (gain 68,10 %, B/plancher 1,960,
  A 1,6733) — recoupement indépendant du spike, dans une autre arborescence.

## 9. Branches

`tools/t4d-capture` (cet outil + preuves), `tools/t4a-texture19` (`6214ac0a`),
`tools/t4b-renderer` (`22c35f26`), `docs/t4-report` (rapports). **Aucun push, aucun
merge, aucun fichier produit modifié**, `main` local = `1b80db71`.

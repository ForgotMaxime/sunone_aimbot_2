# T4e — capteur HID natif : bloqué par l'ACL Windows, mesuré

> **CADUQUE sur un point (2026-12-09)** : la route « capture au niveau du bus USB
> (USBPcap) » proposée en §4 est **interdite** — l'installation a cassé les
> périphériques de la machine de travail, restaurée depuis. Voir
> `REPORT-t4.md` §6. Les seules voies autorisées sont le journal côté firmware
> (Teensy/MAKCU) ou une référence externe. Le reste de ce rapport (diagnostic ACL,
> refus de lecture, correction de portée) reste valide.

Suite de `REPORT-t4d.md`. Objectif : lire les rapports natifs du Razer via le hidapi
déjà présent dans le produit, pour supprimer la couche `WM_INPUT`. **Résultat : refusé
par Windows, avec preuve reproductible.** Aucun fichier produit modifié.

## 1. Outil

`tools/t4e/` (branche `tools/t4d-capture`) :

| Fichier | Rôle |
|---|---|
| `t4e_hid_capture.cpp` | énumération, sélection par VID/PID + usage 1/2, `hid_read_timeout` bloquant, horodatage QPC après chaque retour, CSV et manifeste au schéma T4d, compte à rebours visible, `--smoke`, `--dump` |
| `hid_access_probe.cpp` | sonde : essaie `CreateFile` en lecture sur **chaque** collection du périphérique |
| `build_all.bat` | VsDevCmd x64 + cl, réutilise `sunone_aimbot_2/mouse/hid.c` **en lecture seule** |

hidapi est celui du produit (`sunone_aimbot_2/mouse/hid.c` + `hidapi.h`), rien de
vendorisé en plus. Le périphérique est trouvé : 8 collections énumérées, dont la
collection souris `usage=0001/0002 iface=0` (Razer Viper Ultimate Dongle).

## 2. Ce qui bloque, et la preuve

`hid_open_path` sur la collection souris rend `NULL` avec `GetLastError = 5`
(`ERROR_ACCESS_DENIED`). La sonde essaie chaque collection du même périphérique, dans
le **même processus non élevé** :

| Collection | usage | lecture | écriture+lecture | query-only |
|---|---|---|---|---|
| 1 (clavier) | 0001/0006 | **refus 5** | refus 5 | OK |
| 2 (consumer) | 000c/0001 | OK | OK | OK |
| 3 (vendor) | 0001/0080 | OK | OK | OK |
| 4 (clavier) | 0001/0006 | **refus 5** | refus 5 | OK |
| 5, 6 (vendor) | 0001/0000 | OK | OK | OK |
| **7 (souris)** | **0001/0002** | **refus 5** | **refus 5** | OK |
| 8 (consumer) | 000c/0001 | OK | OK | OK |

Contrôle décisif : `t4e_hid_capture --path <collection 2> --seconds 2` ouvre le
périphérique sans erreur (`open result=0x1EDBAA0C430`, 0 rapport sur 2 s car cette
collection ne porte pas de mouvement). Donc :

- hidapi fonctionne, la liaison est bonne, le code est bon ;
- le refus porte **uniquement** sur les collections d'entrée système (souris 1/2 et
  clavier 1/6), pas sur les autres collections du même périphérique ;
- ce n'est **pas** un problème d'élévation : les collections 2, 3, 5, 6, 8 s'ouvrent en
  lecture dans ce même processus non élevé (identité `MAX\humax`, non-admin, mesurée).

Conséquence : sous Windows, les rapports de la souris système sont réservés à la pile
d'entrée ; un processus utilisateur ne peut pas les lire par HID, quel que soit le
langage ou la bibliothèque. `--smoke` sur la collection souris rend donc
`hid_open_path failed (GetLastError=5)` : aucun chiffre de cadence native à produire.

## 3. Correction de mon propre chiffre T4d

Dans T4d j'ai écrit que « 59-62 % des rapports sont coalescés par WM_INPUT ». C'est
**trop fort**, et je le corrige ici :

- ce qui est mesuré : sur la durée de mouvement, 8 629 rapports visibles là où un
  débit nominal de 1 kHz en impliquerait ~22 800, soit un **déficit de 62 %** ;
- ce qui n'est pas établi : la cause de ce déficit. Elle est compatible avec un
  regroupement par la pile Windows **et** avec une cadence de rapport adaptative du
  périphérique (les souris sans fil abaissent souvent leur taux au repos ou en
  mouvement lent). Le plancher observé de 8,003 ms (125 Hz) est compatible avec les
  deux, et T4e ne permet pas de trancher puisque la lecture native est refusée.

Formulation retenue désormais : **le flux visible délivre ~1 kHz en mouvement soutenu
et 125 Hz hors mouvement ; le déficit de 62 % par rapport au nominal 1 kHz est mesuré,
son mécanisme ne l'est pas.** La conclusion de T4d ne change pas : pas de corpus natif,
pas de profil 256 rapports.

## 4. Routes possibles, par ordre de coût

1. **Capture au niveau du bus USB** (USBPcap + Wireshark) : voit chaque rapport natif,
   y compris à 1 kHz. Nécessite l'installation d'un pilote de capture (décision
   superviseur, pas un ajout au produit).
2. **Journal côté firmware** sur un pont que nous contrôlons (Teensy / MAKCU) : le pont
   émet chaque rapport HID, il peut les horodater et les renvoyer par le lien série.
   C'est la seule route qui mesure le flux réellement émis par le produit.
3. **Pilote filtre noyau** : coûteux (signature, maintenance), hors périmètre.

Aucune de ces routes n'est un correctif de T4e : toutes demandent une décision
d'installation ou du matériel.

## 5. État

- T4e : **gate non satisfait**, pour une raison externe au code et mesurée (ACL système).
- Rien de poussé, rien de mergé, aucun fichier produit modifié.
- Le second participant humain reste manquant : le plancher reste un proxy.

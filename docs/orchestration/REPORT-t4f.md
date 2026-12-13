# T4f — capture HID native via USBPcap : préparation, en attente du feu vert

> **ABANDONNÉ ET INTERDIT (2026-12-09).** Ce rapport est conservé comme trace
> technique, pas comme plan d'action. L'installation d'USBPcap a désactivé les
> périphériques de la machine de travail, y compris après plusieurs reboots ;
> l'utilisateur a dû restaurer un point de restauration système. USBPcap est
> **interdit dans ce projet** : ne pas le proposer, ne pas le réinstaller. Voir
> `REPORT-t4.md` §6. Voies autorisées pour un corpus natif : journal côté firmware
> (Teensy/MAKCU) ou référence externe. Le reste de ce document (vérification du
> paquet, layout de rapport mesuré) garde une valeur technique.

Suite de `REPORT-t4e.md` (HID natif refusé par l'ACL système). Décision superviseur :
l'utilisateur a autorisé l'installation d'USBPcap **pour la mesure seulement**, et
c'est lui qui lance l'installeur avec UAC. Ce rapport couvre **l'étape 1, préparation
sans installation**.

## 1. Paquet vérifié

| Champ | Valeur |
|---|---|
| Projet | USBPcap (`desowin/usbpcap`, desowin.org/usbpcap) |
| Version | **1.5.4.0**, dernière stable, publiée 2020-05-22 |
| Fichier | `USBPcapSetup-1.5.4.0.exe`, 195 040 octets |
| sha256 | `87A7EDF9BBBCF07B5F4373D9A192A6770D2FF3ADD7AA1E276E82E38582CCB622` |
| Signature | Authenticode **Valide**, `CN=Tomasz Mon`, `E=desowin@gmail.com`, émetteur `Certum Code Signing CA SHA2` |
| Réserve | certificat expiré le 2021-05-22 ; signature horodatée donc toujours valide. Projet non maintenu depuis 2020. |
| Copie locale | `C:\Users\humax\AppData\Local\Temp\opencode\usbpcap\USBPcapSetup-1.5.4.0.exe` |

## 2. Commande exacte (utilisateur, en admin) — **un seul UAC, une seule passe**

Règle appliquée : un seul script, exécuté une fois, aucune décision pendant son
exécution, aucun UAC en boucle.

```powershell
powershell -ExecutionPolicy Bypass -File C:\Users\humax\orca\workspaces\sunone\t4d-capture\tools\t4f\capture_once.ps1
```

Ce que fait `capture_once.ps1`, en une passe :

1. relève l'état du service `USBPcap`, le démarre, vérifie qu'il tourne ;
2. énumère `\\.\USBPcap1..8` et **sélectionne l'interface dont le trafic porte
   VID_1532/PID_007B** (injection de descripteurs, sans mouvement de souris) ;
3. affiche le compte à rebours de 5 s, puis « BOUGEZ 30 s PUIS CTRL+C » ;
4. capture vers `docs/evidence/t4f/capture_native.pcap` (USBPcapCMD n'a pas d'option
   de durée : Ctrl+C est le seul arrêt propre, un kill laisse un fichier vide) ;
5. affiche chemin, taille, **nombre de paquets**, magic, drapeau de troncature, et
   `PCAP VIDE` si aucun paquet ;
6. remet le service dans son état initial (arrêt s'il l'a démarré).

Contraintes respectées : le script n'installe rien, ne télécharge rien, ne modifie
rien hors du `.pcap`. Il n'utilise pas `-I` (qui écrit une clé de registre) : si le
pcap sort vide sur ce hub USB 3.0, la cause connue est ce cas `NonStandardHWIDs`, et
on le rapporte au lieu de bricoler.

Désinstallation : Panneau de configuration > Programmes, ou `Uninstall.exe`.

## 2bis. Risque assumé

USBPcap 1.5.4.0 est signé par `CN=Tomasz Mon` (auteur) avec un certificat **expiré
depuis 2021**, horodaté donc valide à l'époque. Risque assumé, écrit : outil de
**mesure** uniquement, désinstallable, non distribué, non lié au produit, installé par
l'utilisateur avec UAC.

État actuel mesuré **avant** installation, pour servir de témoin :

```text
sc query USBPcap            -> service inexistant (1060)
sc query USBPcapDriver      -> service inexistant (1060)
C:\Program Files\USBPcap    -> absent
```

## 3. Dé-risquage du décodage (fait, sans installation)

Le point qui pouvait tuer T4f était le format des rapports. Il est maintenant établi
par le parseur HID du driver, pas par une hypothèse : `HidD_GetPreparsedData` accepte
un handle **query-only** (access 0) même quand la lecture est refusée, et
`HidP_GetCaps` / `HidP_GetValueCaps` donnent :

```text
caps usage_page=0001 usage=0002 input_report_bytes=9
value wheel 0001/0038 report_id=0 bit_size=8  signed
value Y     0001/0031 report_id=0 bit_size=16 signed, absolute=0
value X     0001/0030 report_id=0 bit_size=16 signed, absolute=0
value vendor ff00/0040 report_id=0 bit_size=8 count=2
```

Conséquences : pas d'octet de report ID, X et Y 16 bits signés, rapport de 9 octets.
Le décodage se fera avec `HidP_GetUsageValue` sur chaque payload capturé, donc le
parseur du driver. Si ce décodage ne reproduit pas les déplacements observés, T4f
s'arrête.

### 3.1 Layout mesuré, pas deviné

`tools/t4f/hidp_decode_probe.cpp` injecte des rapports synthétiques de 9 octets dans le
parseur du driver (`HidP_GetUsageValue`) et regarde quels octets déplacent X, Y et la
molette :

```text
input_report_bytes=9, baseline X=0 Y=0 wheel=0
byte[4]=0x01 -> wheel=1
byte[5]=0x01 -> X=1      byte[6]=0x01 -> X=256
byte[7]=0x01 -> Y=1      byte[8]=0x01 -> Y=256
bytes[5,6]=0xFFFF -> X=-1
bytes[7,8]=0xFFFF -> Y=-1
```

Layout établi par mesure :

| Octets | Contenu | Type |
|---|---|---|
| 0-3 | boutons / vendor (`ff00/0040`, count=2, 8 bits) | non décodé ici |
| 4 | molette | int8 |
| **5-6** | **dx** | **int16 little-endian signé** |
| **7-8** | **dy** | **int16 little-endian signé** |

`dx = int16le(payload[5..6])`, `dy = int16le(payload[7..8])`. Le contrôle de signe
(0xFFFF → −1) confirme l'interprétation signée. Aucune hypothèse d'offset ne reste à
faire au moment de la capture.

Outil : `tools/t4f/report_descriptor_probe.cpp` (build via `tools\t4f\build_all.bat`,
exit 0, sortie ci-dessus). Aucun fichier produit modifié, hidapi non nécessaire ici.

## 4. Chaîne prévue après installation

1. Vérifier le service `USBPcap` et `USBPcapCMD.exe` (commande §3 du README).
2. Lister les interfaces `\\.\USBPcapN`, choisir celle du hub du Razer. Si le filtre
   n'est pas sur le bon hub, on le signale et on demande la main.
3. Capturer :

```powershell
& "C:\Program Files\USBPcap\USBPcapCMD.exe" -d \\.\USBPcap1 -o docs\evidence\t4f\capture.pcap
```

4. Filtrer VID `1532` / PID `007B`, interface 0, endpoint interrupt IN, au parsing.
5. Décoder chaque payload avec `HidP_GetUsageValue` → `dx`, `dy`.
6. Écrire le CSV au schéma T4d (`t_us,dx,dy,session_id,device`) pour réutiliser
   `t4d_analyze.py` sans le modifier, et produire le manifeste.

L'horodatage sera celui du pcap (timestamp de transfert), documenté comme tel : ce
n'est plus une borne de déqueue.

## 5. Critères de sortie

Identiques à l'énoncé, sur du natif :

- rapports sur 10 s de mouvement continu ≈ durée × polling rate, ±5 % ;
- part des intervalles > 1,5 ms nettement inférieure aux 30 % de WM_INPUT ;
- ≥ 256 rapports natifs consécutifs sur un mouvement continu ;
- `zero_rate` et paquet moyen comparés aux 43 flux ABCurves (0,36 / 0,77 / 12), en
  gardant en tête que matériel et DPI diffèrent.

## 6. État et demande

- Installation faite par l'utilisateur. Filtré vérifié branché sur le bon hub :
  la chaîne PnP du Razer donne `USB\VID_1532&PID_007B\5&27ec4662&0&8` puis le root hub
  `USB\ROOT_HUB30\4&2587d9b&0&0`. Le numéro `\\.\USBPcapN` n'est connaissable qu'une fois
  le driver démarré : le script le découvre.
- **Blocage mesuré, non élevé** : `sc start USBPcap` → Accès refusé (5) ;
  `CreateFile \\.\USBPcap1..4` → err 2. La capture exige donc une passe administrateur,
  que je ne déclenche pas. Plus aucune tentative d'élévation n'est faite (consigne STOP).
- **Un seul UAC** : `tools/t4f/capture_once.ps1`, commande unique au §2. Le script est
  auto-suffisant, ne demande aucune décision, et restaure l'état du service.
- **L'analyse du pcap ne demande aucune élévation** : après la capture, le `.pcap` est
  un fichier ordinaire, lu par le parseur (Python/C++) sans driver ni service. Le seul
  moment qui exige l'admin est la capture elle-même.
- Un pcap vide ou tronqué n'est **pas** une mesure : le script l'écrit, et je ne
  conclurai rien dessus.
- Le second participant humain manque toujours : le plancher reste un proxy.

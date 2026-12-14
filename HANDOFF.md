# HANDOFF — Sunone Aimbot 2

> État mesuré au 2026-12-14. Reprise à froid : `git log --oneline -5`,
> `git status --porcelain`, puis §5.

## 1. État en une phrase

Pipeline sain et **mesuré** (build, DDA, latence, qualité), instrument rendu
falsifiable (porte qui refuse de mesurer sur machine occupée, harness AP par bucket),
et build ÷45 grâce au cache. Le levier restant est le **modèle** — bloqué sur un
dataset de jeu labellisé.

## 2. Dépôt

- `main` = **`8958815b`** (fork). PRs #6 → #13 mergées.
- Branche locale `docs/methodologie` (AGENTS/HANDOFF/todo/objectif), non poussée.
- Worktrees : `main` seul (+ `.orca-preparing` interne Orca).

## 3. Ce qui est prouvé (chiffres)

| Sujet | Mesure |
|---|---|
| Build CUDA | `ai.exe` + ctest **11/11** |
| Bug DDA (illegal access) | 2 runs de 630 s sans erreur, `compute-sanitizer` **0 error** |
| Fraîcheur de frame | P50 6,34 / P95 21,65 ms (mode non biaisé, intervalle fixe) |
| Latence totale (bench) | P50 2,200 / P95 2,489 / **P99 2,791 ms**, CoV 2,8 % machine calme |
| `SendInput` (appel seul) | p50 ~48 µs, p99 80-151 µs |
| Build à chaud (sccache) | **3,1 s** (99,1 % hits), binaire identique au désassemblage |
| DLL OpenCV | 245,7 → **113,8 Mo** (−53,7 %), CRC des ops identique |
| Architecture CUDA | `sm_86` compilé ; **gain de latence nul** (assumé) |
| Harnais AP | validé sur fixture calculée à la main (AP global 0,8333) |

## 4. Ce qui reste ouvert

- **Modèle** : aucune mesure de qualité sur données de jeu. `tools/eval/` est prêt, il
  manque le dataset. Bloque : choix de modèle, P2, NWD, copy-paste, pré-entraînement
  synthétique — tout le levier réel.
- **Gate au repos** : la baseline a été refaite machine calme, mais l'IDE et une VM
  tournent souvent ; `ENVIRONMENT_NOT_IDLE` refusera des runs légitimes (seuil 15 %,
  réglable via `-MaxCpuPercent`, avec mention `NON_CONFORMING`).
- **`node_graph_regressions`** : a échoué 1× sous charge CPU, non reproduit en 55 runs.
- **Humanizer** : 5 correctifs identifiés (delta-sigma, bruit ∝ vitesse, balistique,
  courbure, échantillonnage) — **non implémentés**, T4 clos faute d'instrument valide.
- **Deuxième vague d'upgrades** : TRT 10.16.1, OpenCV 4.14, C++23 ciblé — aucun gain
  mesuré promis, non instruits.
- **Non prouvé** : DML (deps absentes), reproductibilité octet-identique, comparaison
  de boîtes sur images réelles (le détecteur ne produit rien sur un bureau).

## 5. Reprise en 5 minutes

```powershell
git log --oneline -5; git status --porcelain
.\build_no-options.bat -Backend CUDA          # ou cmake --build build\cuda (VsDevCmd)
# ctest (PATH CUDA requis) :
$env:PATH = 'C:\Program Files\NVIDIA GPU Computing Toolkit\CUDA\v13.1\bin\x64;' + $env:PATH
ctest --test-dir build/cuda -C Release
# gate de latence (machine calme exigée) :
powershell -ExecutionPolicy Bypass -File tools\perf\latency_gate.ps1
```

Ne pas builder pendant une mesure. Ne jamais push/merge vers `main` sans l'utilisateur.

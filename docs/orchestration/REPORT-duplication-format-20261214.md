# Rapport — format de duplication DXGI (2026-12-14, `perf/duplication-format`)

Étape 1 seule. La mesure conclut « déjà BGRA8 » : l'étape 2 n'est pas
instruite. Aucun code de capture n'a changé (hors instrumentation de mesure).

## Fichiers modifiés

| Fichier | Nature |
|---|---|
| `sunone_aimbot_2/capture/duplication_api_capture.cpp` | instrumentation de mesure : log unique à la création (`[DDA-format]`) + format de chaque texture acquise (une ligne par format distinct) |
| `tools/probe/dda_format_probe.cpp` | sonde lecture seule : `IDXGIOutput5::DuplicateOutput1` avec listes explicites, sans toucher au produit |
| `docs/analysis/obsolescence-audit-20261214.md` | ligne DuplicateOutput1 corrigée (mesure à l'appui, erreur visible) |
| `docs/orchestration/REPORT-duplication-format-20261214.md` | ce rapport |

## Commandes (codes de sortie)

| Commande | exit | extrait |
|---|---|---|
| `cmake --build build\cuda --config Release --target ai --parallel 8` | 0 | 8,8 s |
| `ai.exe` 60 s × 3 sessions | — | mêmes 2 lignes `[DDA-format]` dans les trois |
| `cl … tools/probe/dda_format_probe.cpp` + exécution | 0 | voir ci-dessous |
| `ctest --test-dir build/cuda -C Release` | 0 | **10/10** |

Machine : charge CPU ~30-48 %, aucun build concurrent pendant les sessions.

## Mesure — 3 sessions de 60 s (identiques)

```
[DDA-format] mode_format=B8G8R8A8_UNORM(87) mode=1920x1080@239964/1000 rotation=1
             output5=available r10g10b10a2_modes=335(0x00000000)
             color_space=0 bits_per_color=8 max_lum=270 hdr10=no
[DDA-format] acquired_texture_format=B8G8R8A8_UNORM(87) 1920x1080 sample=1
```

- Le bureau est en **B8G8R8A8_UNORM 8 bits SDR** : `color_space=0`
  (`RGB_FULL_G22_NONE_P709`), `bits_per_color=8`, `hdr10=no`. Aucune
  fluctuation d'un format à l'autre sur 3 sessions.
- `IDXGIOutput5` est présent, le mode R10G10B10A2 est annoncé (335 modes), donc
  le matériel saurait faire du HDR — le bureau ne l'utilise pas.

## Sonde `IDXGIOutput5::DuplicateOutput1` (app fermée)

```
output0=\\.\DISPLAY1 desktop=1920x1080
output6 color_space=0 bits_per_color=8 max_lum=270 hdr10=no
IDXGIOutput5=available
DuplicateOutput1(list=BGRA8,R10G10B10A2) hr=0x887A0004
DuplicateOutput1(list=R10G10B10A2 only) hr=0x887A0004
DuplicateOutput1(list=BGRA8 only)        hr=0x887A0004
DuplicateOutput                           hr=0x00000000
duplicateoutput_mode_format=B8G8R8A8_UNORM(87)
```

`0x887A0004 = DXGI_ERROR_UNSUPPORTED` : sur cette machine `DuplicateOutput1`
échoue **quelle que soit la liste**, y compris `{B8G8R8A8_UNORM}` seul, alors
que `DuplicateOutput` réussit immédiatement après. (Affichage 1920x1080 à
239,964 Hz : très probablement un adaptateur/écran virtuel qui n'implémente pas
la variante 1.5.)

## Conclusion (fait mesuré)

1. Le bureau est **déjà en BGRA8** : `DuplicateOutput1` n'aurait **aucune
   conversion à supprimer**, donc gain nul par construction.
2. Sur cet adaptateur, `DuplicateOutput1` n'est même **pas utilisable**
   (`DXGI_ERROR_UNSUPPORTED` systématique) : l'implémenter n'apporterait rien et
   imposerait un fallback permanent.
3. Étape 2 non instruite. Aucun code de capture modifié, aucun risque pris sur
   l'interop D3D11/CUDA.

L'audit est corrigé en conséquence, avec la mesure citée et la mention
« corrigée le 2026-12-14 après mesure ».

## Non fait

- Étape 2 (`DuplicateOutput1` + fallback + adaptation interop) : sans objet.
- Pas de test sur une machine HDR : la conclusion vaut pour cet adaptateur
  (SDR, 8 bits). Sur un bureau HDR10, la mesure serait à refaire.
- Le log `[DDA-format]` n'est pas dans un run de la porte de latence : il ne
  s'imprime qu'à la création de la capture, donc hors du banc.

## Incertitudes

- `r10g10b10a2_modes=335` prouve que des modes HDR sont *annoncés*, pas que
  l'écran physique les affiche (écran virtuel/240 Hz atypique).
- L'échec `DuplicateOutput1` est mesuré ici mais sa cause exacte (adaptateur,
  driver, écran virtuel) n'est pas isolée : je ne l'attribue pas.
- La sonde crée une duplication exclusive ; elle a été lancée app fermée.
  Lancée pendant que l'app capture, elle échouerait en `E_ACCESSDENIED` — ce
  n'est pas un résultat.

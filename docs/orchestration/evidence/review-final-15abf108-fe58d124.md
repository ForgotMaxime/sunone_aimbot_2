# Revue indépendante — 15abf108..fe58d124 (fix/dda-preprocess-geom2)

## Fichiers modifiés    (aucun — lecture seule)

## Commandes
- `git log --oneline 15abf108..fe58d124` -> 6 commits attendus ; HEAD détaché sur fe58d124 (`git status`).
- `git diff --stat 15abf108..fe58d124` -> 2 fichiers, +125/-22 (trt_detector.cpp, postprocess_golden_tests.cpp).
- `git show 2123add1` -> fix copyTo/ROI + garde géométrie + ctor/initialize + log one-shot + libellé de test.
- `git show c5b2343f` -> retire l'event de la capture, le réenregistre après `launchCudaGraph()`.
- `git show fe58d124` -> retire `traceCudaError`, les probes pré/post-launch et le log de timing.
- `git diff 15abf108..fe58d124` (254 l.) -> relu intégralement.
- `grep`/`Select-String` (copyTo, convertTo, cudaEventRecord, cudaGetLastError, traceCudaError, img_scale, lastInferenceTime, DML) -> voir findings.

## Verdict
OK AVEC RÉSERVES

## Findings
- [Q1] conforme — la letterbox n'est sautée que sur égalité exacte (`sunone_aimbot_2/detector/trt_detector.cpp:853`, `:936`), donc l'ancien piège `newW==w && newH==h` sur source plus petite prend désormais resize+ROI (`:855-860`, `:938-942`) et les branches else copient dans un sous-Mat (`:864-866`, `:948-950`).
- [Q1/CPU] conforme — le chemin CPU est corrigé et gardé (`:853-869`, `:1017-1025`) ; aucun autre `copyTo`/`convertTo` ne peut réduire une destination partagée (`:867`, `:951`).
- [Q2] conforme — la garde est après le dernier `convertTo` (`:951`) et avant le lancement (`:1000-1006`), jette avec w/h, frame, newW/newH, dims/steps et requiredStep (`:977-996`), et n'est atteignable qu'à l'exécution (appel privé `:665`).
- [Q3] conforme avec réserve — le ctor ne jette plus (`:101-110`), `initialize()` lève un `runtime_error` (`:386-387`) remonté par le catch de `inferenceThread` (`:762-765`) ; mais un `detect()` sur un stream nul non initialisé rend `{}` silencieusement (`:659` vs `isInitialized()` `:135-142`).
- [Q4] conforme — aucun `cudaEventRecord` entre `cudaStreamBeginCapture` (`:232`) et `cudaStreamEndCapture` (`:253`), les events sont enregistrés autour de `launchCudaGraph()` (`:675-676`), le chemin non-graphe garde son découpage (`:681-688`) et les 3 durées sont calculées hors du if (`:707-710`) ; le commentaire (`:670-674`) est exact (copyMs ~0, D2H dans inferenceMs).
- [Q5] conforme — les 4 `cudaEventCreate` sont vérifiés puis agrégés avec throw (`:536-553`) et le log des handles est derrière `config.verbose` (`:540-547`).
- [Q6] conforme — plus aucun `cudaGetLastError` (grep : 0 match) ni log par frame ; restent le one-shot géométrie (`:953-972`, verbose, atomique) et le log des handles une fois par initialize (`:540-547`), acceptables.
- [Q7] conforme — seul le libellé d'assertion change (`tests/unit/postprocess_golden_tests.cpp:150`) et il est exact (référence naïve, `:58-60`, `:78-102`) ; aucune assertion ni valeur affaiblie.
- [Q8] conforme — 320→640 suit resize `INTER_LINEAR` + pad 0 (`:923-925`, `:938`), la télémétrie letterbox est posée dans les deux chemins (`:845-847`, `:928-930`) et consommée par `postProcess` (`:1087-1114`) ; `img_scale` n'a aucun consommateur externe (grep) et DML est intact (diff 2 fichiers).
- mineur — `sunone_aimbot_2/detector/trt_detector.cpp:708-710` : les `cudaEventElapsedTime` ignorent de nouveau leur code retour depuis que fe58d124 a retiré le log one-shot de c5b2343f, donc une invalidation d'event redonnerait des durées à 0 sans trace.
- mineur — `tests/unit/postprocess_golden_tests.cpp:126` : `testGoldenAgainstOpenCv` ne teste plus OpenCV depuis 15abf108 (référence hermétique, `:58-60`) et aucun test ne couvre la nouvelle garde ni l'upscale 320→640 (ctest ne porte que sur le postprocess).
- nit — `sunone_aimbot_2/detector/trt_detector.cpp:946-947` (et `:863-864`) : « copyTo into a submatrix never reallocates the destination » est inexact, c'est l'égalité taille/type qui court-circuite `create()` (ici newW==w, newH==h, sans effet).
- nit — `sunone_aimbot_2/detector/trt_detector.cpp:540-547` : log des handles hérité de 14821ddf, non cité dans la liste « kept » de fe58d124 mais verbose et une fois par initialize, donc bénin.

## Non fait
- Aucun build, ctest ni exécution (lecture seule) : la garde, les durées et l'upscale ne sont pas rejoués ; je m'appuie sur le code et les preuves du superviseur.
- Je n'ai pas relu les sources OpenCV installées pour la sémantique `Mat::copyTo` sur sous-matrice.
- Je n'ai pas vérifié le comportement DML à l'exécution ; seul le diff prouve qu'il est hors périmètre.

## Incertitudes
- HYPOTHÈSE : `copyTo` vers un sous-Mat de même taille/type ne réalloue pas (comportement OpenCV documenté, non relu en source) ; c'est cette égalité, pas la ROI seule, qui protège le parent.
- HYPOTHÈSE : en mode graphe `copyMs≈0` et `inferenceMs` inclut les copies D2H ; l'overlay (`sunone_aimbot_2/overlay/draw_stats.cpp:44-46`) et le bench (`sunone_aimbot_2/benchmarks/provider_benchmark.cpp:433`) somment déjà inference+copy, mais l'affichage séparé change de sens selon le mode (documenté seulement dans le .cpp).
- HYPOTHÈSE : le ctor no-throw s'applique aussi aux détecteurs par nœud créés à l'exécution (`:747`) où un throw aurait été attrapé ; la justification « static init » (`:104`) ne vaut que pour l'instance globale (`sunone_aimbot_2/sunone_aimbot_2.cpp:58`), sans impact fonctionnel.
- HYPOTHÈSE : sur mismatch persistant, la garde jette à chaque frame et `inferenceThread` rapporte une erreur par frame (pas de rate-limit, `:762-765`, `:793`) — fail-closed voulu mais potentiellement bruyant.
- HYPOTHÈSE : `img_scale` reste incohérent (src/net à `:496`, net/src à `:847`/`:930`) mais aucun consommateur (grep) ; sans impact mesurable.

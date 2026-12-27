# Mirror's Edge PSVita

Runtime Unreal Engine 3 C++17 et chaîne de cooking offline pour porter **Mirror's Edge (2008)** sur **PlayStation Vita**.

**GOG 41238 host baseline:** [reproduce the PC audit, VM checks and SP00 geometry cook](docs/ME_GOG_41238.md).
The original AMR renderer, deployment scripts and performance reports are not Mirror's Edge results.

**Playable prototype:** [Roof Run on Windows and Vita3K](docs/ME_RUN.md) is a six-gate
time trial on user-supplied SP00 geometry. It uses a separate C++ controller, not the
original tutorial scripts. No game data is included.

## SP04 · Train_Ride · g29

Après recuisson des scènes et des niveaux partagés, les matériaux 2764 et 2766 utilisent
par défaut le fondu d’émission `@emit1`. Le fragment GXP compte 58 instructions primaires
et 2 secondaires. Cette mesure statique ne donne pas le temps GPU sur console.

La lumière projetée par les six fenêtres mobiles du canal 2048 reste à traiter en g30.
Elle requiert la LightFunction 2738 (amplitude maximale observée de 0,141×),
ScreenToLight (RVA `0x00cd2a40`), la texture 7504, la normale et le reflet du spot.
Le réglage historique [`scene_lamps.flag`](docs/engine/rule-scene-lamps-on-walls.md)
conserve son rôle sur les parois fixes.

## Origine du fork

Ce dépôt est un fork autonome issu de la branche vérifiée `amr/ps3-streaming-20261212` (commit `1e8d609`) du portage PS Vita d'*Alice: Madness Returns*.

Il réutilise le socle UE3 déjà éprouvé sur vraie PS Vita :
- lecteur de packages UE3, linker, propriétés taguées et VM UnrealScript (`src/core/`),
- Kismet, Matinee, AnimTree, level streaming, collisions BVH et audio,
- renderer PS Vita GXM/vitaGL, skinning NEON multi-core, cooking offline et banc de tests déterministes (`src/vita/`, `src/host/`, `tools/`).

## Écarts techniques cibles (AMR → Mirror's Edge)

| Élément | Base AMR (héritée) | Cible Mirror's Edge (2008) |
|---|---|---|
| Version UE3 | Package **v690 / licensee 0** (engine 6759) | Package **v536 / licensee 43** (custom DICE) |
| Données sources | Big-endian (Xbox 360 / PS3) | **PC (little-endian)** en priorité, PS3 en option |
| Module jeu | `AliceGame` + Kynapse/Sphinx | **`TdGame`** (`TdMove_*` parkour, caméra FPS corps complet, IA, désarmement, Reaction Time) |
| Éclairage | Lightmaps UE3 (`FLightMap2D`) | Lightmaps statiques **Beast** (`FLightMap2D` format v536/lic43) + **Runner Vision** |
| UI | Scaleform GFx / SWF | UE3 `UIScene` / `TdUIScene` |

## Feuille de route d'adaptation

1. **Isolation du cœur UE3** : extraire les dépendances spécifiques Alice hors du socle commun `src/core/`.
2. **Support package UE3 v536 / licensee 43** : lecture des headers, tables, `UField`/`UStruct`/`UState`, propriétés et transcodage à 100 % du bytecode `TdGame`.
3. **Preuve visuelle PS Vita** : extraction/cooking d'une carte (ex. *Prologue* / tutoriel sur les toits) avec lightmaps Beast et mesure RAM/FPS sur Vita3K puis vraie Vita.
4. **Preuve gameplay `TdGame`** : mouvement de base, requêtes de géométrie parkour et premiers `TdMove_*` (saut, vault, wallrun, climb, slide) + Kismet du tutoriel.

## Controls: what differs from the PC game

- **Sticks:** one round dead zone of 15 % for each stick, instead of the PC's 30 % on each axis. The sticks of the Vita
  are short, so small moves and diagonals answer better this way. This is a choice, not a fault:
  [why and how](docs/engine/rule-vita-stick-dead-zone.md).

The other known differences are in [KNOWN_DIVERGENCES](docs/KNOWN_DIVERGENCES.md).

## Données du jeu

Aucune donnée propriétaire du jeu (`.upk`, `.u`, `.xxx`, `.tfc`, `.bik`, exécutables, captures) ne doit entrer dans ce dépôt ; tout reste dans un dossier local séparé hors git.

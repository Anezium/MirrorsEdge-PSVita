# Mirror's Edge: bugs of the original game

Bugs the PC game has too, and that we reproduce. They are kept by default. Each entry says how to
trigger it, what proves the PC does it, and what a fix would be, so that one can be corrected later
as a deliberate choice. A difference between us and the PC does not belong here: it is our bug.

| # | Bug | Kept or fixed | Decided |
|---|---|---|---|
| 1 | Slide stops on the spot after a springboard | Kept, as on the PC | Owner, 2026-12-22 |

## 1. Slide stops on the spot after a springboard

**What the player sees.** Faith jumps from a springboard, lands and slides: the slide animation starts,
but she stops at once and ends up crouched.

**When.** The slide starts less than about 0.15 s after landing from a springboard (move state 7).
Pressing crouch in the air counts. A later press slides normally, and so does any press after a
plain jump (state 11).

**Proof on the PC** (GOG build 41238, SP01 `Escape_p`, checkpoint `after_intro_flight`, stick input):

| Case | Slide (state 16) at 30 fps | At 60 fps |
|---|---|---|
| Springboard, 1 to 4 ticks (30 fps) or 1 to 7 ticks (60 fps) of walking first | 1 tick, then crouch | 1 tick, then crouch |
| Springboard, 5 ticks (30 fps) or 9 ticks (60 fps) of walking or more | 40 ticks | 80 ticks |
| Plain jump, slide right after landing | 27 to 40 ticks | 55 to 80 ticks |

The first case was also run at 120 fps, with the same result. Our engine gives the same states and
speeds as the PC for it at 30 fps. Keyboard input was not tested. Tapes and traces:
`pc-oracle/slide1222/rates` in the data folder.

**Cause.** `TdPlayerController.PlayerWalking.PlayerMove`, a script of the game: it brakes Faith when
the stick is released after a very short run on the ground. The slide makes the game ignore the stick,
which the script takes for a release. The speed drops from 720 to 13, below `SlideAbortSpeed`, and
the slide is aborted on the next tick.

**Possible fix.** Do not apply that brake while the active move is `TdMove_Slide`. It must have a
switch that restores the PC behaviour, and be off in every comparison with the PC. Not written.

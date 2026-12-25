---
title: The small films turn while a level loads, drawn by a thread without the GPU
kind: rule
scope: engine
status: proposed
commits: []
files: [src/core/screen_film.h, src/core/screen_film.cpp, src/core/thread_layout.cpp, src/vita/me_loading_film.h, src/vita/me_loading_film.cpp, src/vita/render.h, src/vita/render.cpp, src/vita/me_main.cpp, tools/me_cook_loading_film.cpp, tools/deploy/recipes/cook.sh, tools/deploy/recipes/complete.py]
games: [Mirror's Edge]
---
## Problem
While a level loads the PC turns a small film: red figures that fight on a white ground. Ours showed a still page with a word.

## Cause
The film player of the console needs megabytes that the level wants at that time, and the renderer does not exist during a load.

## Change
- The cook writes the film as pictures of BC1 in rows, only the blocks that changed, in LZ4: the file of the
  [televisions](rule-films-on-surfaces.md) with the flag `kScreenFilmRows`.
- `MeLoadingFilm` is one thread (`ThreadRole::LoadingFilm`, core 2, the priority of the loads). It reads a picture and draws the changed blocks
  straight into the picture on the display. It asks nothing of the GPU, so it goes on while a renderer ends and the next one starts.
- `LoadingFrame` holds that picture between two renderers and owns the film. The renderer that takes the picture takes the film too, and ends it before its
  own first picture. A second `show_loading` in between lets it go on.
- READ: the start of the program shows the film for no map, `LoadingSimple` (0x011c5ac0); every other load, also the way back to the title,
  takes `LoadingFaith01` to `03` by a dice (0x011c6a70).
- `loading_films_off.flag` on the card gives the still page back.

## Why it is safe
A film that is not there leaves the page with its word. A damaged one stops where it is, and the log says why. The thread has ended before the memory of
the picture is given back: `reset`, the destructor and `shutdown` all wait for it.

## Proof
- `screen_film_in_rows_draws_over_the_screen`: nine pictures over the turn of a film, each pixel, and nothing outside.
- `screen_film_refuses_a_damaged_file` and the other cases of `screen_film`.
- MEASURED: the four films of the player cooked and read back on the host.
- `test_release_complete.py`: a package without such a film is red.

## Gain
| Case (MEASURED on the host, 960x544, 30 pictures a second) | Card | Read each second | Memory of the heap |
| --- | --- | --- | --- |
| `LoadingFaith01` to `03` | 3.5, 2.3, 2.3 MB | 0.62 to 0.78 MB | 0.33 MB |
| `LoadingSimple` | 0.05 MB | 0.03 MB | 0.27 MB |

At 15 pictures a second the reads are 0.36 to 0.44 MB.

## Limits and reuse
- Not seen on a console, and it can make a load longer: the film reads the same card. Compare one load with and without the flag. If it costs, cook
  the films with 15 pictures a second.
- The film can tear: it is drawn into the picture on the display, after the start of the blank.
- A wait inside a level, for a zone, keeps its word on the picture.

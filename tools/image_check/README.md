# Image check of cooked scenes

`me_image_check` shades a cooked scene from cameras of the PC game and compares
each surface with the capture taken there. It names the material that is wrong,
and what is behind it when the surface is transparent.

    me_image_check --scenes <chapter dir> --captures <private dir> \
      --cameras tools/image_check/flight_office.tsv \
      --exceptions tools/image_check/flight_office_exceptions.tsv --report out.tsv

Exit code 1 means a surface is further from the PC than 0.15 of the display
range, or 0.03 worse than its exception. Exit code 2 is an input error.

* `flight_office.tsv` holds the cameras. The exposure and the exponent of the
  last two columns were read from the tone mapping pass of the PC game while it
  drew the capture. The captures are game images and stay out of the repository.
* `flight_office_exceptions.tsv` is **debt, not approval**: the surfaces that
  were still wrong when the check was added. The list should only shrink.
  `--freeze <file>` writes a new one and keeps the known reasons.
* The report ends with the materials that no camera has seen.

## What it does not prove

It reads the cooked colours, light and blending on the PC. It does not run the
GXM shaders, so captures of the console are still needed. It has no sky, normal
maps, specular, reflections, dynamic light, particles or bloom.

## Proof that it catches bugs

| Cook of the Flight office | Red surfaces of 73 |
|---|---:|
| Wave 2 (`49e3729a`): black windows, unlit frosted glass, wrong light | 53 |
| Windows and frosted glass fixed | 46 |
| Light maps decoded as sRGB as well | 25, all listed as exceptions |

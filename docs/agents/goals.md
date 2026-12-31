# Mirror's Edge v0.0.6 RC4

## Current milestone
Load through New Eden twice without restarting the Vita game.

## Metrics
Run `python tools/gate.py endurance --game games/mirrors-edge.json --run RUN --vpk VPK`.
1. One boot, 14 live chapters in player order with 14 pause-menu returns and zero new dumps.
2. Zero refused GPU block releases, 80,740,352 bytes free on all 15 title entries and at least 2 MiB after each SP05 pool publication.
3. Zero clock errors, including the initial inherited 222 MHz, the 111 MHz step, 222 MHz target and 111 MHz restores.

## Guardrails
- User-found regressions after sign-off = 0.
- Zero recooks. Keep both setup archives and both RC3 cook revisions unchanged.
- Use an isolated test profile. Keep the full log and receipts outside git. Require owner approval before push or publication.

## Non-goals
Other games, engine integration, visual changes and additional release assets.

## Hard stops
Stop for owner approval when the metrics and guardrails pass. Stop after two attempts without progress
or two failed fixes with the same premise. Stop at 30 runs. Limit any performance or visual search
to six measured iterations. Remaining quota never justifies more work.

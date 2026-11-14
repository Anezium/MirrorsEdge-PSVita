#!/bin/sh
# Stage the unpacked .upk files and the coalesced config for the PS Vita app.
#
# Usage: tools/stage_vita_data.sh [destination]
# Default destination: <workspace>/amr-data/vita-stage/data/amr
#
# The destination mirrors the console layout: copy its contents to
# ux0:data/amr, install build/vita/amr_vita.vpk, then launch the app.
#
# The script only creates directories and copies files. It never deletes
# anything and writes only under the destination.
set -eu

root=/Users/anezium/vita-j0/madness-spike
src="$root/amr-data/packages"
dst="${1:-$root/amr-data/vita-stage/data/amr}"

# The console build's coalesced container. amr-data has a copy when the FTP
# upload was staged before; mac-run holds the extracted game image.
coalesced=""
for f in "$root/amr-data/Coalesced_INT.bin" \
         "$root/mac-run/game/AliceGame/CookedXenon/Coalesced_INT.bin"; do
    if [ -f "$f" ]; then
        coalesced="$f"
        break
    fi
done

if [ ! -d "$src" ]; then
    echo "missing package source: $src" >&2
    exit 1
fi
if [ -z "$coalesced" ]; then
    echo "missing Coalesced_INT.bin under amr-data/ or mac-run/game/" >&2
    exit 1
fi

mkdir -p "$dst/packages"

# The union of checkpoint and legacy PlayerStart streamed packages. Checkpoint
# needs LSP_Pubs; PlayerStart additionally needs Doctor_Office. They are not in
# packages.txt (the app loads them by
# PackageName when a volume or Kismet action asks), but the files must be
# next to the startup set.
required="Chapter1_L1_Minge_World Chapter1_L1_Cin_114 Chapter1_L1_Doctor_Ext
Chapter1_L1_Doctor_Office Chapter1_L1_LSP_DocUp Chapter1_L1_LSP_DocLow
Chapter1_L1_Doctor_Ins2 Chapter1_L1_Doctor_S Chapter1_L1_LSP_Road
Chapter1_L1_Minge_01 Chapter1_L1_LSP_Market Chapter1_L1_Minge_02 Chapter1_L1_LSP_Pubs
Chapter1_L1_Sound_01 Chapter1_L1_Music_01"
missing=""
for name in $required; do
    [ -f "$src/$name.upk" ] || missing="$missing $name"
done
if [ -n "$missing" ]; then
    echo "missing streamed sublevel package(s):$missing" >&2
    echo "unpack them with tools/amr_unpack.py <CookedXenon> <names>" >&2
    exit 1
fi

count=0
for f in "$src"/*.upk; do
    [ -f "$f" ] || continue
    cp "$f" "$dst/packages/"
    count=$((count + 1))
done
cp "$coalesced" "$dst/Coalesced_INT.bin"

# The package set the Vita app loads at startup, one name per line, no .upk
# suffix: the seven script packages and the two level packages (persistent
# level first; the app adopts both). The streamed sublevels are loaded later
# by PackageName from the same directory (docs/STREAMING.md). Edit this file
# on the console to load a different set.
cat > "$dst/packages.txt" <<'EOF'
Core
Engine
GameFramework
IpDrv
GFxUI
Kynapse
AliceGame
Chapter1_L1_P
Chapter1_L1_Doctor_Ins
EOF

# The run file the app reads from ux0:data/amr/run.cfg. Keys and values are
# separated by spaces or '='; '#' starts a comment. ticks and input are the
# scenario's length and scripted input (the host --input grammar, inclusive
# frame ranges); every prints the pawn pose every N frames and dt is the frame
# time. Edit the copy on the console to change a run without rebuilding.
cat > "$dst/run.cfg" <<'EOF'
# AMR Vita run: 900 ticks, forward for frames 30..150, pose every 30 frames.
ticks 900
input forward:30-150
every 30
# 1/30 exactly, the host default; a decimal such as 0.0333333 is 9 ulp
# smaller in float and makes host and Vita integration drift apart.
dt 1/30
EOF

echo "staged $count .upk file(s) in $dst/packages"
echo "coalesced config: $coalesced -> $dst/Coalesced_INT.bin"
echo "package list: $dst/packages.txt (9 startup names; 14 streamed sublevels load by name)"
echo "run config: $dst/run.cfg (900 ticks, forward:30-150, pose every 30)"

#!/bin/sh
# Stage the unpacked .upk files for the PS Vita M0 probe.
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

if [ ! -d "$src" ]; then
    echo "missing package source: $src" >&2
    exit 1
fi

mkdir -p "$dst/packages"

count=0
for f in "$src"/*.upk; do
    [ -f "$f" ] || continue
    cp "$f" "$dst/packages/"
    count=$((count + 1))
done

# The M0 set, one name per line, no .upk suffix. Edit this file on the console
# to load a different set (Chapter1_L1_* packages are staged too).
cat > "$dst/packages.txt" <<'EOF'
Core
Engine
GameFramework
IpDrv
GFxUI
Kynapse
AliceGame
EOF

echo "staged $count .upk file(s) in $dst/packages"
echo "package list: $dst/packages.txt (7 names)"

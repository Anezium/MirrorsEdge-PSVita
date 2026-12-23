# paths of the release recipe on alice-gates; WORK, SRC and OUT come from release.py
set -euo pipefail
export PYTHONUTF8=1 PYTHONIOENCODING=utf-8 PYTHONDONTWRITEBYTECODE=1
ulimit -c 0
S=$WORK/stage; H=$WORK/host; V=$WORK/vita; D=/mnt/e/PSVita/Mirrors-Edge/MirrorsEdge-Data
T=$S/legacy; O=$S/out; G=$S/graph; PREV=~/wave1-bundle-stage/out; CAST=/home/gates/me-b3-kit/cast
export LD_LIBRARY_PATH=$D/deps/usr/lib/x86_64-linux-gnu TMPDIR=$S
cd $S

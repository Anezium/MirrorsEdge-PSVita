# tests without game data
source $RECIPE/env.sh; cd $H; env -i HOME=$HOME PATH=$PATH ./amr_unit_tests | tail -1 | tee /dev/stderr | grep -q " 0 failed"

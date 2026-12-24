#!/usr/bin/env bash
# Build the display pack from this release's nine staged scene sets.
set -euo pipefail
host=${1:?host build directory}
stage=${2:?staged sp01b directory}
scratch=$(mktemp -d)
trap 'rm -rf -- "$scratch"' EXIT
chunks=${3:-$scratch/chunks}  # a third argument keeps the sublevels, which two unit cases read
rm -rf -- "$chunks"
"$host/me_stream_cook" SP01b "$stage" "$chunks" \
    4+6 0+2 2+3 3+4 4+5 5+6 6+7 7+8 1+6 1+7 0+2+3 2+3+4 3+4+5 4+5+6 5+6+7 6+7+8 1+8 6+7+4 --verify
# The first row covers missing both 2210 and 2214. Keep row order for placement.
"$host/me_stream_pack" SP01b "$chunks" "$scratch/levels.vlp" \
    8+Escape_Off-R1_Slc+Escape_Off-R1_Slc_Lgts+Escape_Off+Escape_Off_Art+Escape_Off_Lgts+Escape_Off_Spt+Escape_Intro-Off_Spt \
    4+6 0+2 2+3 3+4 4+5 5+6 6+7+Escape_Off-R1_Spt 7+8+Escape_Off-R1_Spt 1+6 --cap 83886080
"$host/me_stream_pack" --check "$scratch/levels.vlp" --stage SP01b "$stage" --cap 83886080
cp "$chunks/levels.reach" "$stage/levels.reach"
mv "$scratch/levels.vlp" "$stage/levels.vlp"

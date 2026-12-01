#!/opt/homebrew/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
test -s evidence/backup/manifest.json
exec nice -n 10 /opt/homebrew/bin/python3.12 device.py stage "${1:?stage profile required}"

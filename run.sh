#!/usr/bin/env bash
set -euo pipefail
root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
if [[ ! -x "$root/bin/lie2me" ]]; then
    echo "Run ./setup.sh for a new installation or ./build.sh with existing models." >&2
    exit 1
fi
export LIE2ME_ROOT="$root"
export OMP_NUM_THREADS="${OMP_NUM_THREADS:-4}"
export OPENBLAS_NUM_THREADS=1

# Leave graphics routing to the desktop and model selection to the app.
exec "$root/bin/lie2me" "$@"

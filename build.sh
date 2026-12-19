#!/usr/bin/env bash
set -euo pipefail
root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
build="${LIE2ME_BUILD:-$root/build}"
if [[ -n ${LIE2ME_MODELS:-} ]]; then export LIE2ME_MODELS="$(realpath -m "$LIE2ME_MODELS")"; fi
cmake -S "$root" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build "$build" --parallel "${LIE2ME_JOBS:-4}"
cmake --install "$build" --prefix "$root"
echo 'Built the native application. Launch with ./run.sh.'

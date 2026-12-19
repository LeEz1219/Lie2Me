#!/usr/bin/env bash
set -euo pipefail
root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
build="${LIE2ME_BUILD:-$root/build}"
export LIE2ME_ROOT="$root"
export LIE2ME_MODELS="$(realpath -m "${LIE2ME_MODELS:-$root/models}")"
export OMP_NUM_THREADS="${OMP_NUM_THREADS:-4}" OPENBLAS_NUM_THREADS=1
args=()
if [[ ${1:-} == --without-lips ]];then args+=(--without-lips);shift;fi
"$root/setup.sh" --check "${args[@]}"
# Reconfigure after changes to the model directory and test the current sources.
"$root/build.sh"
display_name=$(sed -n 's/^Name=//p' "$root/packaging/lie2me.desktop")
if [[ $("$root/run.sh" --version) != "$display_name C++20" ]]; then
    echo "The desktop launcher and binary versions do not match." >&2
    exit 1
fi
ctest --test-dir "$build" --output-on-failure --no-tests=error
"$root/run.sh" --check
"$root/bin/compare_decoders" --audio
if [[ ${1:-} == --desktop ]];then
    temp="$(mktemp -d)"
    trap 'rm -rf -- "$temp"' EXIT
    ffmpeg -nostdin -v error -f lavfi -i "flite=text='The quick brown fox jumps over the lazy dog':voice=slt" -af apad=pad_dur=0.6 -ar 16000 -ac 1 "$temp/english.wav"
    GDK_BACKEND=x11 WEBKIT_DISABLE_DMABUF_RENDERER=1 LIE2ME_HOME="$temp/profile" "$root/run.sh" --ui-smoke "$temp/english.wav"
fi

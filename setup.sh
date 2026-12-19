#!/usr/bin/env bash
set -euo pipefail

usage() {
    cat <<'USAGE'
Usage: ./setup.sh [--without-lips] [--models-only | --check]

Developer setup checks the included models, restores missing files and runs ./build.sh.
  --without-lips   Skip the visual speech assets. These are restricted to
                   non-commercial research. See MODELS.md.
  --models-only    Install or verify models and skip the native build.
  --check          Verify existing files offline and skip the native build.
  --help           Print this message.

Set LIE2ME_MODELS to select an alternate model directory.
Setup never overwrites an existing model. Move mismatched files aside first.
USAGE
}

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)
models=${LIE2ME_MODELS:-"$root/models"}
[[ $models = /* ]] || models="$PWD/$models"
lips=1
offline=0
build=1
for arg in "$@"; do
    case $arg in
        --without-lips) lips=0 ;;
        --models-only) build=0 ;;
        --check) offline=1; build=0 ;;
        --help|-h) usage; exit 0 ;;
        *) printf 'Unknown option %s\n' "$arg" >&2; usage >&2; exit 2 ;;
    esac
done

die() {
    printf 'Setup failed. %s\n' "$*" >&2
    exit 1
}

if ((lips)); then
    printf '%s\n' 'Auto-AVSR LRS3 visual speech weights are for non-commercial research only.' \
        'Use --without-lips to skip this check. See MODELS.md.'
fi
printf 'Model directory %s\n' "$models"
if [[ -e "$models/whisper/.incomplete" || -L "$models/whisper/.incomplete" ]]; then
    die "An incomplete Whisper installation exists. Move $models/whisper aside before retrying."
fi

# The desktop updater and the Ubuntu packages use the same pinned file list.
declare -a files sizes hashes sources
declare -A seen=()
revision=
while IFS=$'\t' read -r group file size digest src extra || [[ -n $group ]]; do
    [[ $group =~ ^(vision|expression|audio|lips)$ &&
       $file =~ ^([A-Za-z0-9_-][A-Za-z0-9_.-]*/)?[A-Za-z0-9_-][A-Za-z0-9_.-]*$ &&
       $size =~ ^[1-9][0-9]*$ && $digest =~ ^[a-f0-9]{64}$ &&
       ( $src == https://* || $src == bundled || $src == revision ) && -z $extra ]] \
        || die 'Invalid entry in models.tsv.'
    [[ ! -v seen[$file] ]] || die "Duplicate entry for $file in models.tsv."
    seen[$file]=1
    if [[ $file == whisper/model.bin && $src =~ /resolve/([0-9a-f]{40})/ ]]; then
        revision=${BASH_REMATCH[1]}
    fi
    if [[ $group == lips && $lips == 0 ]]; then continue; fi
    files+=("$file")
    sizes+=("$size")
    hashes+=("$digest")
    sources+=("$src")
done < "$root/models.tsv"
[[ ${#seen[@]} == 15 ]] || die 'Incomplete model catalog.'

verify() {
    local path=$1 index=$2 actual
    [[ -f $path ]] || return 1
    [[ $(stat -Lc '%s' -- "$path") == "${sizes[index]}" ]] || return 1
    actual=$(sha256sum < "$path") || return 1
    [[ ${actual%% *} == "${hashes[index]}" ]]
}

# Check existing files before opening a network connection or writing anything.
missing=()
for i in "${!files[@]}"; do
    file=${files[i]}
    dst="$models/$file"
    if [[ -e $dst || -L $dst ]]; then
        verify "$dst" "$i" || die "Unexpected file or checksum mismatch at $dst. File left unchanged."
        printf 'Verified %s\n' "$file"
    else
        missing+=("$i")
        if ((offline)); then printf 'Missing %s\n' "$file" >&2; fi
    fi
done
if ((offline && ${#missing[@]})); then die 'One or more model files are missing.'; fi

previous_umask=$(umask)
umask 077
tmp=
restore=
cleanup() {
    if [[ -n $restore ]]; then rm -f -- "$restore/slice" "$restore/convert"; rmdir -- "$restore"; fi
    if [[ -n $tmp ]]; then rm -f -- "$tmp"; fi
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
for i in "${missing[@]}"; do
    file=${files[i]}
    dst="$models/$file"
    src=${sources[i]}
    dir=$(dirname -- "$dst")
    mkdir -p -- "$dir"
    tmp=$(mktemp -- "$dir/.sl-model-XXXXXXXXXX")
    if [[ -f "$root/models/$file" ]]; then src=bundled; fi
    case $src in
        bundled)
            [[ -f "$root/models/$file" ]] || die "Restore $file from the source package."
            cat -- "$root/models/$file" > "$tmp"
            ;;
        revision)
            [[ -n $revision ]] || die "Missing Whisper revision in models.tsv."
            printf 'base %s\n' "$revision" > "$tmp"
            ;;
        https://*/FMAE_RAFDB.pth)
            [[ $file == fmae-rafdb.bin ]] || die "Unexpected model source."
            [[ -n $restore ]] || restore=$(mktemp -d)
            curl -q --fail --location --show-error --silent --proto '=https' --proto-redir '=https' \
                --connect-timeout 20 --max-time 14400 --retry 3 --max-filesize 3644093965 \
                --output "$restore/slice" -- "$src" || die "Could not restore $file."
            [[ $(sha256sum < "$restore/slice" | cut -d' ' -f1) == 353841f082ec23b6095f928da489814a1db32da36dd6d4410c70cee75a0f5677 ]] \
                || die 'Unexpected FMAE source.'
            "${CXX:-c++}" -O2 -std=c++20 -I"$root/include" "$root/src/fmae_weights.cpp" \
                "$root/tools/prepare_fmae.cpp" -lcrypto -o "$restore/convert"
            "$restore/convert" "$restore/slice" "$tmp"
            ;;
        https://*/model.pth)
            [[ $file == vsr/attention.int8.bin ]] || die "Unexpected model source."
            [[ -n $restore ]] || restore=$(mktemp -d)
            curl -q --fail --location --show-error --silent --proto '=https' --proto-redir '=https' \
                --connect-timeout 20 --max-time 1800 --retry 3 --max-filesize 260415588 \
                --range 708836480-969252067 --output "$restore/slice" -- "$src" || die "Could not restore $file."
            [[ $(sha256sum < "$restore/slice" | cut -d' ' -f1) == 910958a18085d0d64e534641bc87855e62998b302ccdd1429a95fe988c5d1473 ]] \
                || die 'Unexpected visual decoder source.'
            "${CXX:-c++}" -O2 -std=c++20 -I"$root/include" "$root/src/attention_weights.cpp" \
                "$root/tools/prepare_attention.cpp" -o "$restore/convert"
            "$restore/convert" "$restore/slice" "$tmp"
            ;;
        https://*)
            printf 'Downloading %s\n' "$file"
            curl -q --fail --location --show-error --silent --proto '=https' --proto-redir '=https' \
                --connect-timeout 20 --max-time 1800 --retry 3 --max-filesize "${sizes[i]}" \
                --output "$tmp" -- "$src" || die "Could not download $file. Run setup again to retry."
            ;;
        *) die "Unrecognized source for $file." ;;
    esac
    verify "$tmp" "$i" || die "Unexpected size or SHA-256 for $file. Discarded."
    # A same-directory hard link publishes the verified file atomically and
    # cannot replace a file created by another installer during the download.
    ln -T -- "$tmp" "$dst" || die "Could not install $dst without overwriting an existing file."
    rm -- "$tmp"
    tmp=
    printf 'Installed %s\n' "$file"
done
umask "$previous_umask"
printf 'Verified all %d requested files.\n' "${#files[@]}"
if ((build)); then
    cd -- "$root"
    export LIE2ME_MODELS="$models"
    ./build.sh
fi

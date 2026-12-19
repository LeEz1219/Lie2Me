#!/usr/bin/env bash
# Common release staging for the Ubuntu installer and the source archive.
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd -P)
version=$(awk '$1 == "project(Lie2Me" && $2 == "VERSION" {print $3}' "$root/CMakeLists.txt")
if [[ ! $version =~ ^[0-9]+\.[0-9]+\.[0-9]+$ || $(dpkg --print-architecture) != amd64 ]]; then
    printf 'Expected a Lie2Me release version and Ubuntu 26.04 amd64.\n' >&2
    exit 1
fi

stage_runtime() {
    local app=$1 exe file group
    mkdir -p "$app"/{bin,ui,vendor}
    for exe in lie2me benchmark compare_decoders evaluate_events; do
        install -m 0755 "$root/bin/$exe" "$app/bin/"
    done
    install -m 0755 "$root"/{setup,run}.sh "$app/"
    install -m 0644 "$root"/*.md "$root/models.tsv" "$app/"
    install -m 0644 "$root"/ui/{*.html,*.css,*.js,*.svg} "$app/ui/"
    install -m 0644 "$root"/vendor/{README.md,SHA256SUMS} "$app/vendor/"
    cp -a -- "$root"/vendor/{lib,licenses} "$app/vendor/"
    (cd -- "$app/vendor" && sha256sum --check --strict SHA256SUMS)
    if [[ $("$app/bin/lie2me" --version) != "Lie2Me v$version C++20" ]]; then
        printf 'Version mismatch. Rebuild the binaries before packaging.\n' >&2
        return 1
    fi

    # Only ship catalogued files, never a developer's alternate model
    # directory, temporary downloads, or symlinks to a host machine.
    LIE2ME_MODELS="$root/models" "$app/setup.sh" --check >/dev/null
    while IFS=$'\t' read -r group file _ || [[ -n $group ]]; do
        install -Dm 0644 "$root/models/$file" "$app/models/$file"
    done < "$app/models.tsv"
    LIE2ME_MODELS="$app/models" "$app/setup.sh" --check
}

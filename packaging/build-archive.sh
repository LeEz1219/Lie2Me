#!/usr/bin/env bash
set -euo pipefail
source "$(dirname -- "${BASH_SOURCE[0]}")/stage.sh"
out=${1:-"$root/../Lie2Me-$version-CPP-linux-amd64.tar.gz"}
if [[ $# -gt 1 || $out == --help ]]; then
    printf 'Usage: ./packaging/build-archive.sh [OUTPUT.tar.gz]\n'
    exit 0
fi

tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
app="$tmp/Lie2Me"
stage_runtime "$app"
install -m 0644 "$root"/{.gitattributes,.gitignore,CMakeLists.txt} "$app/"
install -m 0755 "$root"/{build,verify}.sh "$app/"
mkdir -p "$app"/{include,src,tools,tests,packaging}
install -m 0644 "$root"/include/{*.hpp,*.hpp.in} "$app/include/"
for component in src tools tests; do
    install -m 0644 "$root/$component"/*.cpp "$app/$component/"
done
install -m 0755 "$root"/packaging/{build-*.sh,lie2me} "$app/packaging/"
install -m 0644 "$root"/packaging/{stage.sh,lie2me.desktop,*.cmake,*.in,*.manifest,*.json,*.py,*.md} "$app/packaging/"
cp -a -- "$root/packaging/windows-release" "$app/packaging/"
ln -s ../ui/lie2me.svg "$app/packaging/lie2me.svg"
cp -a -- "$root"/vendor/{include,ubuntu26} "$app/vendor/"
chmod -R u=rwX,go=rX "$app"

epoch=${SOURCE_DATE_EPOCH:-$(stat -c %Y "$root/bin/lie2me")}
tar -C "$tmp" --sort=name --mtime="@$epoch" --owner=0 --group=0 --numeric-owner \
    -cf - Lie2Me | gzip -n -1 > "$out"
printf 'Built %s\n' "$out"

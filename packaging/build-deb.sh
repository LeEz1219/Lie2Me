#!/usr/bin/env bash
set -euo pipefail
source "$(dirname -- "${BASH_SOURCE[0]}")/stage.sh"
out=${1:-"$root/../lie2me_${version}_amd64.deb"}
if [[ $# -gt 1 || $out == --help ]]; then
    printf 'Usage: ./packaging/build-deb.sh [OUTPUT.deb]\n'
    exit 0
fi

tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
mkdir -p "$tmp/DEBIAN"
stage_runtime "$tmp/usr/lib/lie2me"
install -Dm 0755 "$root/packaging/lie2me" "$tmp/usr/bin/lie2me"
install -Dm 0644 "$root/packaging/lie2me.desktop" "$tmp/usr/share/applications/lie2me.desktop"
install -Dm 0644 "$root/ui/lie2me.svg" "$tmp/usr/share/icons/hicolor/scalable/apps/lie2me.svg"

cat > "$tmp/DEBIAN/control" <<EOF
Package: lie2me
Version: $version
Section: science
Priority: optional
Architecture: amd64
Maintainer: Lie2Me local build <build@lie2me.invalid>
Depends: bash, ca-certificates, curl, ffmpeg, libavcodec62, libavformat62, libavutil60, libc6, libgcc-s1, libglib2.0-0t64, libgtk-3-0t64, libjavascriptcoregtk-4.1-0, libjpeg-turbo8, libssl3t64, libstdc++6, libswresample6, libswscale9, libwebkit2gtk-4.1-0, pulseaudio-utils, libudev1
Recommends: libvulkan1
Installed-Size: $(du -sk "$tmp/usr" | cut -f1)
Description: Lie2Me speech and movement analysis for Ubuntu 26.04
 Analyze camera, microphone and recorded media on this computer.
 All models are included. Manage them in Model setup.
 The English lip reading model is for non-commercial research only.
EOF
chmod -R u=rwX,go=rX "$tmp"
dpkg-deb --root-owner-group -Zzstd -z6 --build "$tmp" "$out"

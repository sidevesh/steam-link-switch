#!/usr/bin/env bash
# Extract the arm64 native libraries from YOUR OWN copy of the Steam Link app
# (.apkm bundle from APKMirror, or a plain .apk) into an SD-card-ready tree.
#
#   tools/extract-libs.sh ~/Downloads/com.valvesoftware.steamlink_*.apkm [outdir]
#
# Nothing from the app is committed to this repo or redistributed; the libraries are
# Valve's and stay on your machine and your SD card.
set -euo pipefail
in="${1:?usage: extract-libs.sh <steamlink.apkm|.apk> [outdir]}"
out="${2:-$(dirname "$0")/../sdcard/switch/steamlink/lib}"
work="$(mktemp -d)"; trap 'rm -rf "$work"' EXIT
mkdir -p "$out"
case "$in" in
  *.apkm) unzip -q -o "$in" 'split_config.arm64_v8a.apk' 'icon.png' -d "$work"; apk="$work/split_config.arm64_v8a.apk"
          icon="$work/icon.png" ;;
  *.apk)  apk="$in"; icon="" ;;
  *) echo "expected .apkm or .apk" >&2; exit 1 ;;
esac
unzip -q -o -j "$apk" 'lib/arm64-v8a/*.so' -d "$out"
echo "extracted $(ls "$out" | wc -l) libraries to $out"

# The app's own icon, for the hbmenu entry. Switch NRO icons are 256x256 JPEG. Kept in assets/ (git-ignored).
assets="$(dirname "$0")/../assets"
if [ -n "${icon:-}" ] && [ -f "$icon" ]; then
  mkdir -p "$assets"
  if command -v magick >/dev/null; then magick "$icon" -resize 256x256 -quality 95 "$assets/icon.jpg"
  elif command -v convert >/dev/null; then convert "$icon" -resize 256x256 -quality 95 "$assets/icon.jpg"
  else echo "ImageMagick not found; skipping icon (fallback icon will be used)"; fi
  [ -f "$assets/icon.jpg" ] && echo "wrote app icon to $assets/icon.jpg (rebuild to embed it)"
fi

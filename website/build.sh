#!/bin/sh
# Puts the website together, with the newest release, and the pictures, the logo and the drawings that the app and the
# README have
#
# build.sh FOLDER   a new folder

set -e
root=$(cd "$(dirname "$0")/.." && pwd)
newest=$(gh release view --repo Crimson-Org/crimson-chat --json tagName,assets \
	--jq '.tagName + " " + (.assets[] | select(.name | endswith(".AppImage")) | .url)')
[ -n "$newest" ]
cp -r "$root/website" "$1"
rm "$1/build.sh"
sed -i -e "s|@VERSION@|${newest%% *}|" -e "s|@DOWNLOAD@|${newest#* }|" "$1/index.html"
# Not every app that previews a link shows a WebP
cp "$root/demo1.png" "$1"
for name in demo1 demo2; do
	magick "$root/$name.png" -quality 90 "$1/pictures/$name.webp"
done
sed 's|stroke="#000"|stroke="#ff6b7d"|' "$root/assets/patterns/arcade.svg" > "$1/pattern.svg"
cp "$root/assets/icons/scalable/apps/io.github.CrimsonOrg.CrimsonChat.svg" "$1/logo.svg"

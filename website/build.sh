#!/bin/sh
# Puts the website together, with the pictures, the logo and the drawings that the app and the README have
#
# build.sh FOLDER   a new folder

set -e
here=$(dirname "$0")
cp -r "$here" "$1"
rm "$1/build.sh"
cp "$here/../demo1.png" "$here/../demo2.png" "$1"
cp "$here/../assets/patterns/arcade.svg" "$1/pattern.svg"
cp "$here/../assets/icons/scalable/apps/io.github.CrimsonOrg.CrimsonChat.svg" "$1/logo.svg"

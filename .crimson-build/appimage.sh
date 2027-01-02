#!/bin/sh
# Generated from tasks.json by Crimson Build, edit that file instead
# Pack Crimson Chat into an AppImage in dist
set -eu
script_directory=$(cd "$(dirname "$0")" && pwd)
cd "$script_directory/.."

crimson_needs() {
	command -v "$1" >/dev/null 2>&1 || { printf '%s\n' "$1 is needed, install it with your package manager" >&2; return 1; }
}

sh "$script_directory/build.sh"
export PROGRAM="crimson-chat"
export APPLICATION_ID="io.github.CrimsonOrg.CrimsonChat"
export PREFIX="${HOME}/.local"
export STD="c11"
export WARN="-Wall -Wextra -Wpedantic -Werror -Wno-unused-parameter"
export OPT="-O2 -g"
export GTK_MINOR="16"
export ADWAITA_MINOR="7"
export SOURCE_VIEW_MINOR="16"
export PKGS="wayland-client gtk4-layer-shell-0 gtk4-wayland gtk4 >= 4.${GTK_MINOR} libadwaita-1 >= 1.${ADWAITA_MINOR} gtksourceview-5 >= 5.${SOURCE_VIEW_MINOR} gstreamer-1.0 gstreamer-app-1.0 gstreamer-video-1.0 gstreamer-controller-1.0 sqlite3 enchant-2"
export HEADER_PKGS="libpipewire-0.3"
export DEFINES="-D_GNU_SOURCE"
export VERSION_CHECKS="-DGDK_VERSION_MIN_REQUIRED=GDK_VERSION_4_${GTK_MINOR} -DGDK_VERSION_MAX_ALLOWED=GDK_VERSION_4_${GTK_MINOR} -DADW_VERSION_MIN_REQUIRED=ADW_VERSION_1_${ADWAITA_MINOR} -DADW_VERSION_MAX_ALLOWED=ADW_VERSION_1_${ADWAITA_MINOR} -DGTK_SOURCE_VERSION_MIN_REQUIRED=GTK_SOURCE_VERSION_5_${SOURCE_VIEW_MINOR} -DGTK_SOURCE_VERSION_MAX_ALLOWED=GTK_SOURCE_VERSION_5_${SOURCE_VIEW_MINOR}"
export INCLUDES="-Isrc -Ibuild -Isubprojects/crimson-core/src"
export HEADERS="src/*/*.h subprojects/crimson-core/src/*/*.h subprojects/crimson-core/src/*/*/*.h"
export ENGINE="build/engine/release/libengine.a"
export EXTRA_LIBRARIES="/usr/lib/enchant-2/enchant_hunspell.so"
export EXTRA_LICENSES="crates=build/bundled-licenses.txt emoji=po/emoji/LICENSE compared-emoji=po/emoji/LICENSE-COMPARED open-sans=data/fonts/OFL.txt wlr-protocols=src/voice/wlr-foreign-toplevel-management.xml"
export LIBS="-lm -lgcc_s -lutil -lrt -lpthread -ldl"
printf '==> %s\n' 'needs quick-sharun'
crimson_needs "quick-sharun"
printf '==> %s\n' 'sh scripts/bundled-licenses.sh build/bundled-licenses.txt'
sh scripts/bundled-licenses.sh build/bundled-licenses.txt
printf '==> %s\n' 'sh subprojects/crimson-core/scripts/appimage.sh'
sh subprojects/crimson-core/scripts/appimage.sh

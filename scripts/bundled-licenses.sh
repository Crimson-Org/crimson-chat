#!/bin/sh
# Writes the notices of every crate that the engine bundles to the given file, and of the libraries that they download.
# Crates with the same text share it, and a crate that ships no text is named with its license and its address

set -eu
output=$1
cargo_home=${CARGO_HOME:-$HOME/.cargo}
staging=$output.parts
trap 'rm -rf -- "$staging"' EXIT
mkdir -p "$staging/texts"

cargo tree --manifest-path src/engine/Cargo.toml --edges normal --prefix none --no-dedupe --format '{p}|{l}|{r}' \
	| sort -u > "$staging/crates"
while IFS='|' read -r crate license address; do
	# The engine itself is the only crate that comes from a folder
	case $crate in *"(/"*) continue ;; esac
	name=${crate%% *}
	version=${crate#* v}
	version=${version%% *}
	folder=$cargo_home/registry/src/*/$name-$version
	# One that comes straight from a repository has its texts at the top of that
	case $crate in *"#"*) folder=$cargo_home/git/checkouts/*/$(printf '%.7s' "${crate##*#}") ;; esac
	has_text=false
	# The star in the folder stands for a name that cargo makes up
	# shellcheck disable=SC2231
	for text in $folder/[Ll][Ii][Cc][Ee][Nn][CcSs][Ee]* $folder/COPYING* $folder/COPYRIGHT* $folder/NOTICE*; do
		[ -f "$text" ] || continue
		has_text=true
		sum=$(cksum < "$text" | tr ' ' '-')
		cp "$text" "$staging/texts/$sum"
		printf '%s\n' "$name $version" >> "$staging/texts/$sum.crates"
	done
	$has_text || printf '%s\n' "$name $version - $license - $address" >> "$staging/textless"
done < "$staging/crates"
find build/engine/release/build -path '*/out/*' -name 'LICENSE*' -type f -exec cat {} + > "$staging/downloaded"

{
	for users in "$staging"/texts/*.crates; do
		sort -u "$users"
		printf '\n'
		cat "${users%.crates}"
		printf '\n\n----\n\n'
	done
	cat "$staging/downloaded"
	printf '\n\n----\n\n'
	cat "$staging/textless"
} > "$output"

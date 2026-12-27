#!/bin/sh
# Writes the notices of every crate that the engine bundles to the given file, where crates with the same text share it,
# and a crate that ships no text is named with its license and its address

set -eu
output=$1
crates=${CARGO_HOME:-$HOME/.cargo}/registry/src
staging=$output.parts
trap 'rm -rf -- "$staging"' EXIT
mkdir -p "$staging/texts"

cargo tree --manifest-path src/engine/Cargo.toml --edges normal --prefix none --no-dedupe --format '{p}|{l}|{r}' \
	| sort -u > "$staging/crates"
while IFS='|' read -r crate license address; do
	# The engine itself is the only crate that comes from a folder
	case $crate in *"("*"/"*) continue ;; esac
	name=${crate%% *}
	version=${crate#* v}
	version=${version%% *}
	has_text=false
	for text in "$crates"/*/"$name-$version"/[Ll][Ii][Cc][Ee][Nn][CcSs][Ee]* "$crates"/*/"$name-$version"/COPYING* \
		"$crates"/*/"$name-$version"/COPYRIGHT* "$crates"/*/"$name-$version"/NOTICE*; do
		[ -f "$text" ] || continue
		has_text=true
		sum=$(cksum < "$text" | tr ' ' '-')
		cp "$text" "$staging/texts/$sum"
		printf '%s\n' "$name $version" >> "$staging/texts/$sum.crates"
	done
	$has_text || printf '%s\n' "$name $version - $license - $address" >> "$staging/textless"
done < "$staging/crates"

{
	for users in "$staging"/texts/*.crates; do
		sort -u "$users"
		printf '\n'
		cat "${users%.crates}"
		printf '\n\n----\n\n'
	done
	cat "$staging/textless"
} > "$output"

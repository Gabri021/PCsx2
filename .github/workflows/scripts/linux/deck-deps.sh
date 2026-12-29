#!/usr/bin/env bash

# The libraries take hours to build because of the browser, so releases use a package that was built once.
# They have to stay in /w/deps, some of their files contain the path.

set -euo pipefail

SCRIPTDIR=$(realpath "$(dirname "${BASH_SOURCE[0]}")")

case "${1:-}" in
	id)
		# Changes when anything that goes into the libraries changes. Ignores Windows line endings.
		cd "$SCRIPTDIR/.."
		export LC_ALL=C
		shopt -s nullglob # there aren't always patches for the web engine
		for file in linux/build-dependencies-qt.sh common/*.patch linux/webengine-patches/*.diff; do
			echo "$file $(tr -d '\r' < "$file" | sha256sum | cut -d ' ' -f 1)"
		done | sha256sum | cut -c 1-12
		;;
	pack)
		if [ ! -d /w/deps/lib/cmake/Qt6WebEngineWidgets ]; then
			echo "/w/deps has no Qt WebEngine, build it with BUILD_FFMPEG=1 BUILD_WEBENGINE=1 build-dependencies-qt.sh /w/deps" >&2
			exit 1
		fi
		tar -C /w -I "zstd -T0 -15" -cf "$2" deps
		;;
	unpack)
		tar -C /w -I zstd -xf "$2"
		;;
	*)
		echo "Syntax: $0 id | pack <deps.tar.zst> | unpack <deps.tar.zst>" >&2
		exit 1
		;;
esac

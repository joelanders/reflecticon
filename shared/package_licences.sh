#!/bin/sh
# Put the licence notices a machine's binaries must carry into its release archive.
#
#   shared/package_licences.sh DEST FOLDER...
#
# Copies the repository's LICENSE (AGPL-3.0) and every tracked LICENSE* file under the given source
# folders into DEST/licences/, keeping each file's path so its origin is plain. The third-party cores
# built into the plugins (the MAME ES5510 and m6800 ports, floooh's chips, m8080) are BSD-3, zlib or MIT:
# their notices have to travel with the binaries, not only with the source.
#
# Run from the repository root (plugin.yml's Package steps). Only tracked files are read, so build
# folders and fetched dependencies inside a machine's folder are left out.
set -eu
dest="$1/licences"; shift
mkdir -p "$dest"
cp LICENSE "$dest/LICENSE"
git ls-files -- "$@" | while IFS= read -r f; do
    case "${f##*/}" in
        LICENSE*) mkdir -p "$dest/${f%/*}"; cp "$f" "$dest/$f" ;;
    esac
done

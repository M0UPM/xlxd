#!/bin/sh
# fetch-octetra.sh
#
# Fetches the TETRA ACELP speech codec that ambed uses for Brew (TETRA)
# streams: the ETSI EN 300 395-2 reference code in the reentrant packaging
# from github.com/outerplane/tetra-codec (mirror: github.com/lloovve/tetra-acelp).
#
# The code is ETSI-derived and not redistributable under this repository's
# licence, so it is fetched at build time rather than committed. The makefile
# runs this automatically when the sources are missing; it can also be run
# by hand from ambed/:   sh octetra/fetch-octetra.sh
#
set -e

HERE="$(cd "$(dirname "$0")" && pwd)"
COMMIT="21d884064478d63306ec654378e666ae41503d00"
SUMS="25937aef3c9e8da3cb351376d82e19c2  tetra-codec.h
4f077084c59ad1303a78bc2578607ebe  tetra-codec.c
d862b67393e0509f9b86fc7f8007cddf  tetra-codec-impl.c
c9f229685e290af20f6e7d016cdb291a  tetra-codec-impl.h"

verify() { ( cd "$HERE" && printf '%s\n' "$SUMS" | md5sum -c --quiet - ) >/dev/null 2>&1; }

# already fetched and intact: nothing to do
if verify; then exit 0; fi

TMP="$HERE/.fetch_tmp"
rm -rf "$TMP"; mkdir -p "$TMP"
trap 'rm -rf "$TMP"' EXIT

echo "Fetching TETRA ACELP codec (outerplane/tetra-codec $COMMIT)..."
if git clone -q https://github.com/outerplane/tetra-codec "$TMP/oc" && \
   ( cd "$TMP/oc" && git checkout -q "$COMMIT" ); then
    cp "$TMP/oc/include/tetra-codec.h" "$HERE/"
    cp "$TMP/oc/source/tetra-codec.c" "$TMP/oc/source/tetra-codec-impl.c" \
       "$TMP/oc/source/tetra-codec-impl.h" "$HERE/"
else
    echo "  upstream unavailable, trying mirror..."
    git clone -q --depth 1 https://github.com/lloovve/tetra-acelp "$TMP/mirror"
    cp "$TMP/mirror/codec/tetra-codec.h" "$TMP/mirror/codec/tetra-codec.c" \
       "$TMP/mirror/codec/tetra-codec-impl.c" "$TMP/mirror/codec/tetra-codec-impl.h" "$HERE/"
fi

if ! verify; then
    echo "ERROR: fetched codec does not match the expected checksums" >&2
    ( cd "$HERE" && printf '%s\n' "$SUMS" | md5sum -c - ) >&2 || true
    exit 1
fi
echo "Done. TETRA codec source is in $HERE"

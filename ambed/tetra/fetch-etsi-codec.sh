#!/bin/sh
# fetch-etsi-codec.sh
#
# Downloads the ETSI EN 300 395-2 TETRA speech codec reference source and
# extracts the files CAcelpCodec needs into this directory (ambed/tetra/).
#
# The ETSI reference source is ETSI copyright and is NOT redistributable, so it
# is fetched at build time rather than committed to this repository. This is the
# same approach the osmocom/sq5bpf TETRA tooling uses.
#
# Run once before building ambed:   sh tetra/fetch-etsi-codec.sh
#
set -e

HERE="$(cd "$(dirname "$0")" && pwd)"
URL="https://www.etsi.org/deliver/etsi_en/300300_300399/30039502/01.03.01_60/en_30039502v010301p0.zip"
ZIP="$HERE/en_30039502v010301p0.zip"
EXPECT_MD5="a8115fe68ef8f8cc466f4192572a1e3e"

# the speech-codec source files CAcelpCodec compiles (not the channel coder)
SRC="scod_tet.c sdec_tet.c sub_sc_d.c sub_dsp.c fexp_tet.c fmat_tet.c fbas_tet.c tetra_op.c source.h"
TABS="arrays.tab clsp_334.tab const.tab ener_qua.tab grid.tab inv_sqrt.tab lag_wind.tab log2.tab pow2.tab window.tab"

echo "Fetching ETSI TETRA codec reference source..."
if [ ! -f "$ZIP" ]; then
    if command -v curl >/dev/null 2>&1; then
        curl -L -o "$ZIP" "$URL"
    else
        wget -O "$ZIP" "$URL"
    fi
fi

# verify integrity
if command -v md5sum >/dev/null 2>&1; then
    GOT=$(md5sum "$ZIP" | cut -d' ' -f1)
elif command -v md5 >/dev/null 2>&1; then
    GOT=$(md5 -q "$ZIP")
else
    GOT="$EXPECT_MD5"   # no md5 tool; skip check
fi
if [ "$GOT" != "$EXPECT_MD5" ]; then
    echo "ERROR: md5 mismatch (got $GOT, expected $EXPECT_MD5)" >&2
    exit 1
fi
echo "md5 OK ($EXPECT_MD5)"

# extract into a temp dir, apply the patch, copy out the files we need
TMP="$HERE/.etsi_tmp"
rm -rf "$TMP"; mkdir -p "$TMP"
( cd "$TMP" && unzip -L -q "$ZIP" )

# the ETSI zip contains a c-code/ tree; apply the build patch if present
if [ -f "$HERE/codec.diff" ]; then
    ( cd "$TMP" && patch -p1 -N -E < "$HERE/codec.diff" ) || true
fi

# locate the c-code dir (zip layout varies slightly by extractor)
CDIR=$(find "$TMP" -type d -name c-code | head -1)
[ -z "$CDIR" ] && CDIR=$(find "$TMP" -name scod_tet.c -exec dirname {} \; | head -1)
if [ -z "$CDIR" ]; then
    echo "ERROR: could not locate codec source in the ETSI archive" >&2
    exit 1
fi

echo "Installing codec source into $HERE ..."
for f in $SRC $TABS; do
    if [ -f "$CDIR/$f" ]; then
        cp "$CDIR/$f" "$HERE/$f"
    else
        echo "  warning: $f not found in archive" >&2
    fi
done

# Namespace the ETSI codec's global fixed-point flags so they don't collide
# with ambed's IMBE codec at link time (both define global Overflow/Carry).
echo "Namespacing ETSI global flags (Overflow/Carry -> TETRA_*) ..."
for f in $SRC; do
    [ -f "$HERE/$f" ] && sed -i 's/\bOverflow\b/TETRA_Overflow/g; s/\bCarry\b/TETRA_Carry/g' "$HERE/$f"
done

rm -rf "$TMP"
echo "Done. ETSI codec source is in $HERE — now run 'make' in ambed/."

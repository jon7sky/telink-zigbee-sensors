#!/bin/sh
# Build and run the AC protocol host tests with the PC's C compiler.
# From the repo root: sh src/ac_proto/test/run.sh
set -e
D=$(dirname "$0")
CC=${CC:-gcc}
OUT=${TMPDIR:-/tmp}/test_ac_proto
$CC -std=c99 -Wall -Wextra -O1 -DAC_PROTO_HOST_TEST -DAC_PROTO_MITSUBISHI_AC=1 \
	-o "$OUT" "$D/test_ac_proto.c" "$D/../ac_proto.c" "$D/../mitsubishi_ac.c"
"$OUT"

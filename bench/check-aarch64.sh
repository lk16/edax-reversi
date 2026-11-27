#!/bin/bash
# Compile-check the tree for aarch64 from an x86-64 box with no aarch64 sysroot.
#
#   bench/check-aarch64.sh [extra clang flags...]
#   bench/check-aarch64.sh -DCOUNT_LAST_FLIP=11
#
# aarch64 and x86-64 are both LP64 little-endian Linux glibc targets, so the
# host's glibc headers serve after overriding the three that really are
# x86-specific.  That is enough to prove edax's own sources -- including the
# NEON-only paths, which no x86 build ever touches -- compile for aarch64.  It
# does NOT prove a link against a real aarch64 glibc; for that, and for running
# anything, the sandbox needs qemu-user plus a proper sysroot.
#
# See docs/arm-tuning.md for the full write-up of this technique.
set -eu
cd "$(dirname "$0")/.."
SHIM=.a64shim
ARCH=${ARCH:-armv8-a+crc}

mkdir -p "$SHIM/gnu" "$SHIM/bits"
: > "$SHIM/gnu/stubs.h"          # the x86 one pulls in stubs-32.h/-64.h
cat > "$SHIM/bits/wordsize.h" <<'EOF'
/* The x86 header keys this off __x86_64__, which is not defined when the
   target is aarch64; it would then say 32, making uint64_t "unsigned long
   long" and mismatching arm_neon.h's "unsigned long". */
#define __WORDSIZE 64
#define __WORDSIZE_TIME64_COMPAT32 0
#define __SYSCALL_WORDSIZE 64
EOF
cat > "$SHIM/bits/floatn.h" <<'EOF'
/* aarch64 has no __float128; mirrors glibc's real aarch64 bits/floatn.h. */
#ifndef _BITS_FLOATN_H
#define _BITS_FLOATN_H
#include <features.h>
#define __HAVE_FLOAT128 0
#define __HAVE_DISTINCT_FLOAT128 0
#define __HAVE_FLOAT64X 0
#define __HAVE_FLOAT64X_LONG_DOUBLE 0
#include <bits/floatn-common.h>
#endif
EOF

out=$(mktemp -d)/all-aarch64.o
clang -target aarch64-linux-gnu -march="$ARCH" \
	-isystem "$SHIM" -isystem /usr/include/x86_64-linux-gnu \
	-std=c17 -pedantic -W -Wall -Wextra -O3 -ffast-math \
	-fomit-frame-pointer -DNDEBUG -D_GNU_SOURCE=1 "$@" \
	-c src/all.c -o "$out"

readelf -h "$out" | grep -q AArch64 || { echo "not an aarch64 object!"; exit 1; }
echo "OK: src/all.c compiles for aarch64 (-march=$ARCH ${*:-}), $(llvm-size -A "$out" | awk '$1==".text"{print $2}') bytes of .text"

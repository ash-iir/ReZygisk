#!/bin/sh
# Compile-only harness: tries to build EVERY loader/zygiskd .c into a host
# object with gcc + the test stubs (no linking, nothing executed). Shows which
# translation units are at least syntax/type-clean against glibc and which are
# too Android/NDK-coupled to even compile on a host.
set -u
cd "$(dirname "$0")/.." || exit 2
OUT=$(mktemp -d); trap 'rm -rf "$OUT"' EXIT
# Build-time -D values normally injected by common.mk / the module Makefiles:
DEFS="-DZKSU_VERSION=\"host-test\" -DMIN_APATCH_VERSION=10655 -DMIN_KSU_VERSION=10940 \
      -DMIN_KSUD_VERSION=11425 -DMIN_MAGISK_VERSION=26402 -DRZ_HOST_PTRACER_SHIM"
CF="-std=gnu18 -D_GNU_SOURCE -fsyntax-only -w $DEFS -include tests/stubs/compat.h -Itests/stubs"
ok=0; bad=0
for f in $(find loader/src zygiskd/src -name '*.c' | sort); do
  case $f in
    loader/*)  INC="-Iloader/src/include -Iloader/src/ptracer -Iloader/src/injector -Iloader/src/external/csoloader -Iloader/src/external/plti" ;;
    zygiskd/*) INC="-Izygiskd/src -Izygiskd/src/root_impl" ;;
  esac
  if gcc $CF $INC "$f" 2>"$OUT/err"; then
    printf 'COMPILES  %s\n' "$f"; ok=$((ok+1))
  else
    printf 'NO-HOST   %s  -- %s\n' "$f" "$(grep -m1 'error:' "$OUT/err" | sed 's/^[^ ]* //')"; bad=$((bad+1))
  fi
done
echo "host-compilable: $ok   not host-compilable: $bad"

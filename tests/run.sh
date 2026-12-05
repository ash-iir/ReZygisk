#!/bin/sh
# Host (Linux/glibc) build + run of the ReZygisk unit/mock tests.
# Needs only gcc (+ strip). No NDK, no make, no device, no root.
# Project sources are compiled UNMODIFIED; only test-side stubs are added.
#
#   ./tests/run.sh          build + run
#   SAN=1 ./tests/run.sh    build with AddressSanitizer + UBSan
#
# Exit status: 0 only if every build step and every test binary succeeds.
set -u
cd "$(dirname "$0")" || exit 2
R=..
B=build
CC=${CC:-gcc}
CFLAGS="-std=gnu18 -D_GNU_SOURCE -g -O0 -Wall -Wextra -Wno-unused-function"
[ "${SAN:-0}" = 1 ] && CFLAGS="$CFLAGS -fsanitize=address,undefined -fno-omit-frame-pointer"
COMPAT="-include stubs/compat.h"
LI="-I$R/loader/src/include"
ZI="-I$R/zygiskd/src"

rm -rf "$B" && mkdir -p "$B"
fail=0
cc() { echo "+ $CC $*" >>"$B/build.log"; $CC "$@" || { echo "!!! BUILD FAILED: $*"; fail=1; }; }

echo "== build (log: tests/$B/build.log) =="
# stubs
cc $CFLAGS -Istubs -c stubs/android_log_stub.c -o $B/android_log_stub.o
cc $CFLAGS -Istubs -c stubs/bionic_stub.c      -o $B/bionic_stub.o
STUBS="$B/android_log_stub.o $B/bionic_stub.o"

# real loader sources -> host objects
for s in misc socket_utils elf_util; do
  cc $CFLAGS $COMPAT -Istubs $LI -c $R/loader/src/common/$s.c -o $B/$s.o
done

cc $CFLAGS -Istubs $LI unit/test_misc.c         $B/misc.o         $STUBS -o $B/test_misc
cc $CFLAGS -Istubs $LI unit/test_socket_utils.c $B/socket_utils.o $STUBS -o $B/test_socket_utils
cc $CFLAGS -Istubs $LI unit/test_elf_util.c     $B/elf_util.o     $STUBS -o $B/test_elf_util -ldl

# zygiskd/src/utils.c is #included by these (its helpers are static)
cc $CFLAGS $COMPAT -Istubs $ZI unit/test_mountinfo.c $STUBS -o $B/test_mountinfo
# privileged syscalls intercepted at link time with --wrap
WRAPS="-Wl,--wrap=fopen -Wl,--wrap=umount2 -Wl,--wrap=setns -Wl,--wrap=unshare -Wl,--wrap=mount"
cc $CFLAGS $COMPAT -Istubs $ZI mock/test_mock_umount.c $STUBS $WRAPS -o $B/test_mock_umount

# ELF fixtures: one source, several hash-table layouts (fixtures never sanitized)
FX=fixtures/elf/libfixture.c
for h in gnu sysv both; do
  cc -shared -fPIC -O1 -g -Wl,--hash-style=$h $FX -o $B/libfixture_$h.so
done
strip --strip-all $B/libfixture_both.so -o $B/libfixture_stripped.so || fail=1

[ $fail -ne 0 ] && { echo "BUILD FAILED"; exit 1; }
echo "build OK"

# parse_mountinfo reads "/proc/<pid>/mountinfo"; pid "../tmp/rzmnt/<name>"
# resolves to /tmp/rzmnt/<name>/mountinfo. Stage the fixtures there.
rm -rf /tmp/rzmnt && mkdir -p /tmp/rzmnt
for d in fixtures/mnt_*; do
  name=${d#fixtures/mnt_}
  mkdir -p "/tmp/rzmnt/$name" && cp "$d/mountinfo" "/tmp/rzmnt/$name/mountinfo"
done

for t in test_misc test_socket_utils test_elf_util test_mountinfo test_mock_umount; do
  echo
  echo "=== $t ==="
  # elf test dlopen()s ./libfixture_*.so, so run every binary from build/
  if (cd "$B" && "./$t"); then :; else echo "!!! $t exited non-zero"; fail=1; fi
done

rm -rf /tmp/rzmnt /tmp/rz
echo
if [ $fail -eq 0 ]; then echo "ALL TEST BINARIES PASSED"; else echo "SOME TEST BINARIES FAILED"; fi
exit $fail

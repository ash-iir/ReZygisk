#!/bin/bash
# Reproduces the FINDINGS list in dev-reports/cppcheck_aggregate.txt.
# Prints the merged, sorted findings to stdout (diff it against the report).
# Pass 1: whole tree. Pass 2: hook.c with [[clang::musttail]] elided, because
# cppcheck 2.17 can't parse that attribute and abandons the rest of the file.
set -u
cd "$(dirname "$0")/.." || exit 2

COMMON=(--enable=warning,style,performance,portability --inconclusive --std=c11
  --platform=unix64 -D__LP64__ -D__aarch64__ -D__ANDROID__ -DANDROID -D_GNU_SOURCE
  "-DElfW(t)=Elf64_##t" -U__riscv -U__arm__ -U__i386__ -U__x86_64__
  -Iloader/src/include -Iloader/src/ptracer -Iloader/src/injector
  -Izygiskd/src -Izygiskd/src/root_impl -Itests/stubs
  --suppress=missingIncludeSystem --inline-suppr --check-level=exhaustive
  "--template={file}:{line}:{column}: [{severity}] {id}: {message}")

TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT

cppcheck "${COMMON[@]}" loader/src zygiskd/src 2>"$TMP/p1" >/dev/null

mkdir -p "$TMP/hook"
sed 's/\[\[clang::musttail\]\]//' loader/src/injector/hook.c > "$TMP/hook/hook.c"
cp loader/src/injector/*.h "$TMP/hook/"
cppcheck "${COMMON[@]}" -I"$TMP/hook" "$TMP/hook/hook.c" 2>"$TMP/p2" >/dev/null
sed -i "s#$TMP/hook/hook.c#loader/src/injector/hook.c#" "$TMP/p2"

{ grep -v 'injector/hook.c:354:23: \[error\] syntaxError' "$TMP/p1"; cat "$TMP/p2"; } | sort | uniq

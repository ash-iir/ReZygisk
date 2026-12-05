# ReZygisk host tests

Logic and mock tests that run on a plain Linux host with **gcc only**: no NDK, no device, no root, and no `make` needed.
Project sources under `loader/` and `zygiskd/` are compiled **unmodified**. Everything Android-specific is supplied by stubs in this folder.

```
./tests/run.sh              # build + run all tests (exit 0 = all pass)
SAN=1 ./tests/run.sh        # same, with AddressSanitizer + UBSan
./tests/compile_check.sh    # try to compile every .c on the host (syntax/type)
./tests/cppcheck_aggregate.sh   # reproduce dev-reports/cppcheck_aggregate.txt findings
```

| File | What it tests | How |
|---|---|---|
| `unit/test_misc.c` | `parse_int`, `parse_maps`, `free_maps` (loader/src/common/misc.c) | links the real `misc.o`; fixture maps file plus this process's real `/proc/self/maps` |
| `unit/test_socket_utils.c` | read/write loops, `read_loop_offset`, string protocol, typed helpers, SCM_RIGHTS fd passing | links the real `socket_utils.o`; real `socketpair()`, `fork()`, temp files |
| `unit/test_elf_util.c` | `ElfImg_create`, GNU-hash / SysV-hash / linear `.symtab` lookup, prefix lookup, IFUNC, stripped and bad ELF | links the real `elf_util.o`; checks every result against `dlsym()`/`dladdr()` on a fixture `.so` built 4 ways, and on the host libc |
| `unit/test_mountinfo.c` | `parse_mountinfo`, `free_mounts`, `zd_strndup`, `stringify_root_impl_name` (zygiskd/src/utils.c) | `#include`s the real utils.c (those helpers are `static`); mountinfo fixtures for KSU, Magisk, clean and malformed, plus the host's own mountinfo |
| `mock/test_mock_umount.c` | the real `umount_root()` and `save_mns_fd()` | `ld --wrap` intercepts `fopen` (to point at fixtures), `umount2` (records calls), and `setns`/`unshare`/`mount` (no-ops) |

Stubs: `stubs/android/log.h` + `android_log_stub.c` (liblog), `stubs/bionic_stub.c` (`__system_property_get`), `stubs/sys/system_properties.h`, and `stubs/compat.h` (bionic-vs-glibc spellings, force-included).

Fixture trick: the parsers build `"/proc/%s/maps"` or `"/proc/%s/mountinfo"`. Passing a "pid" of `../tmp/<dir>` gives `/proc/../tmp/<dir>/...`, which is `/tmp/<dir>/...`. That lets the real code read a fixture with no source change.

`KNOWN_BUG(cond, id)` in `stubs/test.h` records a confirmed defect as XFAIL without failing the run. It is not used at present.

**Not covered here:** ptrace injection, remote calls, the hooks themselves, the zygiskd daemon loop, the root-implementation probes, and anything about detector evasion. These need a rooted Android device. See `dev-reports/testing.md`.

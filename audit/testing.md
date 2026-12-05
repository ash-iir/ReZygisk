# ReZygisk — Host Test Plan & Results

**Author:** QA/build engineer (test harness only — no changes to `loader/src` or `zygiskd/src` sources)
**Date:** 2026-12-05
**Commit:** `acdcd01` + uncommitted working-tree edits by other devs (20 source files modified while this was written)
**Host:** Linux 6.12 aarch64, gcc 14.2.0 (Debian), glibc 2.41, cppcheck 2.17.1

---

## TL;DR

- **5 test binaries, 360 assertions, all passing** on a plain Linux host — no NDK, no Android device, no root.
- Also passing clean under **AddressSanitizer + UBSan** (`SAN=1 ./tests/run.sh`), which exercises the allocation/free paths in `parse_maps`, `parse_mountinfo`, `read_string`, and `ElfImg_*`.
- The suite was **validated by mutation testing**: six deliberate bugs were injected into the real source and every one was caught by a test (see §5). The tests are not vacuous.
- **Static analysis** of all of `loader/src` + `zygiskd/src` is in `dev-reports/cppcheck_aggregate.txt`: after working around a cppcheck parser limitation, **0 error/warning, 21 style** findings, triaged there.
- **Honest limitation:** the actual value of ReZygisk — ptrace-based Zygote injection and the Duck-Detector/root-hiding evasion — **cannot be validated on this host.** It needs a rooted Android device. What is covered here is pure logic, parsing, the IPC wire protocol, ELF symbol resolution, and the mount-unmount *selection* logic. See §6.

---

## 1. What can and cannot be tested without a device

ReZygisk is a KernelSU/Magisk/APatch Zygisk injector written in C11. It splits into:

- `loader/` — the ptracer (`loader/src/ptracer`), the injected code (`loader/src/injector`), and shared helpers (`loader/src/common`).
- `zygiskd/` — the root-side daemon, root-impl probes, and the mount-namespace machinery.

Most of it is inseparable from a live Android system: `ptrace`-driven remote calls into a traced process, hooking ART/JNI, talking to the KernelSU/Magisk kernel interfaces, `setns`/`unshare` into a real mount namespace. None of that exists on a CI host.

But a meaningful slice is **pure logic over well-defined inputs** and can be tested faithfully:

| Area | File | Testable on host? |
|---|---|---|
| integer / `/proc/<pid>/maps` parsing | `loader/src/common/misc.c` | **Yes** — fixtures + real `/proc/self/maps` |
| IPC wire protocol (loops, strings, fd passing) | `loader/src/common/socket_utils.c` | **Yes** — real `socketpair`/`fork` |
| ELF symbol resolution | `loader/src/common/elf_util.c` | **Yes** — real `.so`, checked against `dlsym` |
| `/proc/<pid>/mountinfo` parse + unmount selection | `zygiskd/src/utils.c` | **Yes** — fixtures + `--wrap` on syscalls |
| root-impl name formatting | `zygiskd/src/utils.c` | **Yes** |
| ptrace remote-call, hooks, daemon loop, root probes | ptracer/injector, zygiskd daemon | **No** — needs a device |

A **compile-check** harness (`tests/compile_check.sh`) additionally confirms how much of the tree even *parses* against glibc with only the test stubs: **21 of 22** `.c` files compile host-side (the one exception, `injector/hook.c`, only because it `#include`s the `csoloader.h` git-submodule header, which is not checked out in this clone — not a code defect). This is a cheap, broad smoke-check that catches syntax/type regressions across the whole tree even where the logic can't be run.

---

## 2. How the harness works (no source edits)

Everything lives under `tests/`. Project sources are compiled **unmodified**.

- **Android shimmed, not changed.** `tests/stubs/android/log.h` + `android_log_stub.c` replace bionic liblog (the stub records the last message so tests can assert on error-path logging). `tests/stubs/bionic_stub.c` + `tests/stubs/sys/system_properties.h` cover `__system_property_get`. `tests/stubs/compat.h` (force-included) bridges a few bionic-vs-glibc spellings (`ELF_ST_TYPE`, `PATH_MAX`, and a compile-check-only `sigabbrev_np`/`sys_signame` shim).
- **Static helpers are `#include`d, not linked.** `parse_mountinfo`, `umount_root`, `save_mns_fd`, `zd_strndup` and friends are `static` in the current `zygiskd/src/utils.c`, so `test_mountinfo.c` and `test_mock_umount.c` `#include "../../zygiskd/src/utils.c"` directly. The **real** functions and the **real** struct definitions run — nothing is re-implemented.
- **Privileged syscalls are intercepted at link time**, not stubbed in source. `test_mock_umount` builds with `ld --wrap` on `fopen` (redirect to a fixture), `umount2` (record target+flags, return success), and `setns`/`unshare`/`mount` (no-op success). The real `umount_root()`/`save_mns_fd()` control flow executes.
- **Fixture trick.** The parsers build `"/proc/%s/maps"` / `"/proc/%s/mountinfo"`. A "pid" of `../tmp/rzmnt/ksu` resolves to `/proc/../tmp/rzmnt/ksu/mountinfo` = `/tmp/rzmnt/ksu/mountinfo`, so the real parser reads a fixture with no source change and no root. Fixtures: `tests/fixtures/mnt_{ksu,magisk,clean,malformed}/mountinfo` and `tests/fixtures/elf/libfixture.c`.
- **Ground truth from the system, not hand-computed.** ELF results are compared against `dlsym()`/`dladdr()` from the real dynamic linker; `/proc/self/maps` and `/proc/self/mountinfo` are parsed and sanity-checked against reality.

Run it:

```sh
./tests/run.sh          # gcc only; exit 0 iff everything passes
SAN=1 ./tests/run.sh    # + AddressSanitizer + UBSan
```

---

## 3. Test inventory

### `tests/unit/test_misc.c` — `misc.c` (links real `misc.o`)
- `parse_int`: valid numbers, empty string, trailing junk, leading `-`/space (all → −1). (Overflow is documented as an un-guarded UB edge, deliberately not exercised — see §4.)
- `parse_maps`: a crafted maps fixture — asserts start/end, r/w/x perm bits, private flag, offset, and the path for a named mapping, an **anonymous empty-path** line, a lib path, and `[stack]`; plus the missing-file → `NULL` + logged error path, and `free_maps`.
- `parse_maps` on the host's **real `/proc/self/maps`**: every entry well-formed, finds this binary's executable mapping and `[stack]`.

### `tests/unit/test_socket_utils.c` — `socket_utils.c` (links real `socket_utils.o`)
Over a real `socketpair`/`fork`/temp files: loop round-trip; **1 MiB payload** (forces loop iteration, child verifies every byte); short-read on early EOF returns the partial count; write to a closed peer → −1 + log; `read_loop_offset` `pread` and `read` branches; length-prefixed string round-trip incl. empty and 100 KB strings; **truncated** string stream → `NULL` + log (not junk); typed `uint8/uint32/size_t` helpers; **SCM_RIGHTS fd passing** (received fd refers to the same inode/dev, data readable); `read_fd` with no ancillary data → −1 + log.

### `tests/unit/test_elf_util.c` — `elf_util.c` (links real `elf_util.o`, `-ldl`)
Fixture `.so` built **four ways** (`--hash-style=gnu`, `sysv`, `both`, and a stripped copy):
- Every exported symbol address equals `dlsym`; data symbols readable with correct values; a resolved function is **called** and returns the right result.
- **Hidden** symbols (absent from `.dynsym`, so invisible to `dlsym`) are found via the linear `.symtab` scan and called — proving the symtab path, not just the hash path.
- **Prefix** lookup (how `hook.c` finds mangled ART symbols) found and called; unknown prefix and empty prefix → 0.
- **GNU IFUNC** (`rz_ifunc`, and glibc's own `strlen`): the resolver is invoked and the returned function works.
- **Stripped** build: exported lookup still works via hash tables; hidden/prefix lookups cleanly return 0 (no crash).
- The **host libc** (`libc.so.6`): `getpid`, `fopen`, `dl_iterate_phdr`, `socketpair`, `strlen` all match `dlsym` — a large, real, non-synthetic ELF.
- NULL base → `ElfImg_create` locates it via `dl_iterate_phdr`; non-ELF file → `NULL`, no crash.

### `tests/unit/test_mountinfo.c` — `zygiskd/src/utils.c` (source `#include`d)
`zd_strndup`; `parse_mountinfo` on the KSU fixture with per-field assertions (id, parent, maj:min, root, target, type, source, `shared:`/`master:`/`propagate_from:` optional fields, overlay fs-options, and a line with **no** optional field before `-`); missing file → `false`; malformed line → correctly skipped (regression guard on the `parsed < 4` fix another dev just landed); the host's **real `/proc/self/mountinfo`** parsed without crash/leak; `stringify_root_impl_name` for None/Multiple/KernelSU/KernelSU Next/APatch/Magisk, with the longest name asserted to fit `LONGEST_ROOT_IMPL_NAME`.

### `tests/mock/test_mock_umount.c` — real `umount_root()` / `save_mns_fd()` (`--wrap`)
- `umount_root` under **KSU**: selects exactly `/data/adb/modules`, `/data/adb/modules/mymod`, `/system_ext`, and unmounts them **child-before-parent (reverse order)** with `MNT_DETACH`; never touches `/proc`, `/dev`, `/data`.
- under **Magisk**: selects `magisk`, `worker`, and the `/adb/magisk` bind.
- **`worker` is Magisk-only**: under KSU it is left mounted (guards a real source conditional).
- clean namespace → nothing unmounted; missing mountinfo → `false`, nothing unmounted.
- `save_mns_fd(Mounted)`: real fork/socket handshake, returns a genuine `/proc/<child>/ns/mnt` fd (verified via `readlink` → `mnt:[...]`), and the second call hits the cache (same fd). `save_mns_fd(Clean)`: runs the child path through the wrapped `umount_root`, and the unchanged mount table yields the cached fd.

---

## 4. Results

`./tests/run.sh` (gcc, no sanitizer):

```
=== test_misc ===
[PASS] misc: 66 passed, 0 failed, 0 xfail(known bug), 0 xpass
=== test_socket_utils ===
[PASS] socket_utils: 52 passed, 0 failed, 0 xfail(known bug), 0 xpass
=== test_elf_util ===
[PASS] elf_util: 117 passed, 0 failed, 0 xfail(known bug), 0 xpass
=== test_mountinfo ===
[PASS] mountinfo/zygiskd-utils: 91 passed, 0 failed, 0 xfail(known bug), 0 xpass
=== test_mock_umount ===
[PASS] mock: umount_root / save_mns_fd: 34 passed, 0 failed, 0 xfail(known bug), 0 xpass

ALL TEST BINARIES PASSED
```

**Totals: 360 assertions, 0 failed, 5/5 binaries pass.** (`[log …]`/`Unmounting root` lines in raw output are the intercepted log stub printing captured messages — expected, not errors.)

`SAN=1 ./tests/run.sh` (AddressSanitizer + UBSan): **all pass, no leak/UB reports.** (Assertion count for `misc` rises to 266 because the fixture is reparsed in a loop under ASan; still 0 failed.)

Observations recorded along the way (no source edits made; these are for the owning devs):

- **`parse_int` has no overflow guard** — `val * 10 + …` on a long digit string is signed-int UB. Current callers feed it short `/proc/self/fd` entry names, so it is safe *in practice*; flagged, not asserted (asserting UB would itself be UB).
- **Churn during testing:** other devs reworked these files mid-session — `parse_mountinfo`/`umount_root`/`free_mounts` became `static`, `strndup`→`zd_strndup`, and an unchecked-`sscanf` path on malformed mountinfo lines was fixed (`if (parsed < 4) continue;`). I had initially flagged that unchecked `sscanf` as a bug; the landed fix is correct, and `test_parse_mountinfo_malformed` now **regression-guards** it rather than reporting it.

---

## 5. Did the tests actually prove anything? (mutation testing)

A green suite is worthless if it can't fail. Six single-line bugs were injected into the **real** sources and the suite re-run:

| # | Injected bug | Caught by | Result |
|---|---|---|---|
| M1 | `parse_int` returns the running value instead of `-1` on a non-digit | `test_misc` | **FAIL** (3 asserts) ✓ |
| M2 | `read_string` ignores the short-read check | `test_socket_utils` | **FAIL** (2 asserts) ✓ |
| M3 | `getSymbAddress` adds +16 to the resolved address | `test_elf_util` | **FAIL** (many) ✓ |
| M4 | `umount_root` iterates targets forward instead of reverse | `test_mock_umount` | **FAIL** (order asserts) ✓ |
| M5 | `umount_root` drops the Magisk-`worker` clause | `test_mock_umount` | **FAIL** (count assert) ✓ |
| M6 | `parse_mountinfo` drops the `parsed < 4` skip | `test_mountinfo` | **FAIL** (length assert) ✓ |

**6/6 mutants killed.** The assertions are load-bearing.

---

## 6. Coverage — honest gaps

**Covered (logic / static only):**
- `misc.c` parse_int + `/proc/.../maps` parsing and cleanup.
- `socket_utils.c` IPC wire protocol end to end (the exact loops the loader↔daemon use), including fd passing.
- `elf_util.c` symbol resolution across all three lookup strategies, IFUNC, stripped and malformed inputs — checked against the real linker.
- `zygiskd/src/utils.c` mountinfo parsing and the **unmount selection + ordering** logic per root implementation, plus the mns-fd caching handshake.
- Whole-tree compile check (21/22 TUs) and whole-tree cppcheck (`dev-reports/cppcheck_aggregate.txt`).

**NOT covered — needs a rooted Android device, cannot be faked here:**
- **The actual injection.** `ptrace` remote calls, register/stack manipulation, syscall-gadget hunting, linker-ready waiting, GOT/PLT patching (`loader/src/ptracer/*`, `loader/src/injector/*`). None of this runs without a traced Zygote on Android.
- **Duck-Detector / root-hiding evasion.** This is the product's whole point, and it **cannot be validated on a host at all.** `umount_root` tests here prove *which mounts would be selected and in what order* against sample mountinfo — they do **not** prove the kernel actually detaches them, that the resulting namespace hides root, or that any specific detector is defeated. Validating evasion means installing the module on a rooted device and running real detectors (and that result depends on Android version, kernel, and the detector du jour).
- **The zygiskd daemon loop, companion process, and root-impl probes** (`zygiskd/src/zygiskd.c`, `companion.c`, `root_impl/*`): they read live KernelSU/Magisk/APatch kernel interfaces and `/proc`. Only their name-formatting helper is unit-tested.
- **ART/JNI hooking correctness** (`injector/hook.c`): host-tested only to the extent of ELF symbol lookup and static analysis; the hooks themselves require a running ART.
- **The installer shell scripts** (`module/src/*.sh`) were syntax-checked (`sh -n`, all clean) and `scripts/sign.py` byte-compiles, but their behaviour (flashing, service start) is not exercised.
- **Non-aarch64 arches.** Tests and cppcheck run with the aarch64/LP64 `#ifdef` branches active; `__arm__`/`__i386__`/`__x86_64__`/`__riscv` paths are neither run nor statically analysed here.

**Bottom line:** this harness is a fast, deterministic guard for the parsing, protocol, ELF, and mount-selection *logic* — the parts where a silent regression is easy and expensive. It is **not** an end-to-end validation of ReZygisk, and in particular says **nothing** about whether injection works or whether root-hiding defeats any detector. Those remain device-only tests.

---

## 7. Files added (all under `tests/` and `dev-reports/`; no source files touched)

```
tests/run.sh                     build+run driver (gcc only; SAN=1 for ASan/UBSan)
tests/Makefile                   thin wrapper over run.sh
tests/compile_check.sh           host compile (syntax/type) of every .c
tests/cppcheck_aggregate.sh      regenerates the cppcheck findings list
tests/README.md                  how to run / what each test does
tests/stubs/test.h               assert harness (CHECK*, KNOWN_BUG)
tests/stubs/android/log.h        liblog header stub
tests/stubs/android_log_stub.c   liblog impl (captures last message)
tests/stubs/bionic_stub.c        __system_property_get stub
tests/stubs/sys/system_properties.h
tests/stubs/compat.h             bionic<->glibc compat (force-included)
tests/unit/test_misc.c
tests/unit/test_socket_utils.c
tests/unit/test_elf_util.c
tests/unit/test_mountinfo.c
tests/mock/test_mock_umount.c
tests/fixtures/mnt_{ksu,magisk,clean,malformed}/mountinfo
tests/fixtures/elf/libfixture.c
dev-reports/cppcheck_aggregate.txt
dev-reports/testing.md           (this file)
```

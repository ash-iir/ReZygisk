# Injector / common audit: `loader/src/injector/*`, `loader/src/common/*` (+ `loader/src/include/*`)

Scope: alloc.c, cpp_strings.c, entry.c, hook.c, ptrace_clear.c (with their headers, plus jni_hooks.h, module.h, art_method.h, registers.h read for context), daemon.c, elf_util.c, misc.c, socket_utils.c, and loader/src/include/*.h.
Base: HEAD `acdcd01`. **Line numbers below refer to HEAD (pre-fix)** unless marked "new".
Every applied change is marked in the source with `/* FIX(injector-audit): ... */`.
Full diff of my edits: `work/dev-reports/injector.patch`.

Limits: there was no NDK or device, and the `loader/src/external/{plti,csoloader}` submodules are **not checked out**. That means plti/csoloader ownership rules could not be checked. Host checking was done with aarch64 gcc 11 plus stub headers (see "Verification").

Severity: **High** = crash or memory corruption reachable in practice. **Med** = a crash or wrong result that needs an error path or bad input. **Low** = hygiene, linkage or hardening.

---

## A. Fixed in place (safe fixes)

### socket_utils.c / socket_utils.h
| # | file:line (HEAD) | Sev | Issue | Fix |
|---|---|---|---|---|
| S1 | socket_utils.c:41-46 | **High** | `read_loop_offset(fd,…,0)` silently used `read()` (current file position) instead of `pread(…,0)`. `ptracer/remote_csoloader.c:54` reads the ELF header with offset 0 this way, so it reads from wherever the fd happens to point. | Split into the static `read_loop_impl()`. `read_loop_offset()` now always uses `pread`, and `read_loop()` keeps using `read()` so sockets and pipes still work (pread there gives ESPIPE). Host test: after `lseek(fd,4)`, `read_loop_offset(fd,b,2,0)` returns "AB". |
| S2 | socket_utils.c:200-208 | **Med** | `read_<T>`/`write_<T>` returned a short byte count on EOF. `daemon.c` `safe_read`/`safe_write` only test `== -1`, so a peer closing mid-value counted as success with the value partly or fully unset (e.g. `info->pid`, `res`). | Fixed-size helpers are now all-or-nothing: they return -1 unless exactly `sizeof(T)` bytes moved. The only loader callers are in daemon.c, and all compare against -1. |
| S3 | socket_utils.c:179 | **Med** | `read_string`: peer-supplied `str_len == SIZE_MAX` made `malloc(str_len+1)` into `malloc(0)`, followed by an unbounded `read_loop` into it (heap overflow). | Reject `SIZE_MAX`. |
| S4 | socket_utils.c:151 | Med | `write_string(fd, NULL)` crashes in `strlen`. This is reachable through `rezygiskd_get_process_flags(uid, ctx->process)` when `GetStringUTFChars` failed. | NULL guard that returns -1. |
| S5 | socket_utils.c:97 | Low | `sendmsg` was not retried on EINTR (every other call is). | `TEMP_FAILURE_RETRY`. |
| S6 | socket_utils.h:10,12 | Low | Parameter names differed from the definitions (cppcheck `funcArgNamesDifferent`). | Renamed `len` to `count`. |

### daemon.c
| # | line | Sev | Issue | Fix |
|---|---|---|---|---|
| D1 | 164, 283 | Med | `malloc(sizeof(char*) * count)` and `malloc(len * sizeof(int))` take the count from the daemon, so the multiplication can overflow on 32-bit. | `calloc(count, size)`. |
| D2 | 24 | Low | `fopen(".sid","r")` was opened without CLOEXEC. | `"re"` |

### misc.c
| # | line | Sev | Issue | Fix |
|---|---|---|---|---|
| M1 | 156-160 | Med | `parse_maps`: when no maps are parsed, `info_array->maps` leaks. | Free it. |
| M2 | 86 | Low | `line[strlen-1]=0` chops the last character of a line that was truncated at 1024 (no `\n`). | Strip only a real `\n`. |
| M3 | 174 | Low | `free_maps(NULL)` crashes. | NULL guard. |
| M4 | 56 | Low | `/proc/<pid>/maps` opened without CLOEXEC. | `"re"` |

### elf_util.c
| # | line | Sev | Issue | Fix |
|---|---|---|---|---|
| E1 | 222-226, 249 | **High** | No check that the section header table (`e_shoff + e_shnum*sizeof(Shdr)`) lies inside the mmapped file. Also, the loop strides by `e_shentsize` while later code indexes `Shdr[]`. A truncated or odd file faults: the host test with a 3000-byte truncated .so gets **SIGBUS on HEAD**, while the fixed version is handled cleanly. | Added `in_file()`. A table that is out of bounds or has a foreign `e_shentsize` is now treated as missing. |
| E2 | 249-335 | **High** | Section data (`sh_offset/sh_size`) was dereferenced for SYMTAB/DYNSYM/HASH/GNU_HASH without a bounds check. | Sections lying outside the file are skipped (except `SHT_NOBITS`). |
| E3 | 236-251 | Med | `.shstrtab` and `sh_name` were not bounds-checked, so `strcmp(sname,".symtab")` could read past the mapping. | Bounds plus `memchr` NUL check; otherwise the name is `"<?>"`. |
| E4 | 344-377 | Med | The linked `.dynstr`/`.strtab` offset was not validated. | Also require `in_file()`. |
| E5 | 385-388 | Med | Program headers were walked without a bounds check. | `in_file()` guard. |
| E6 | 502-509 | Med | `GnuLookup` read `gnu_chain_[sym_index-symndx]` **before** checking `sym_index < dynsym_count`, and divided by `dynsym->sh_entsize`, which can be 0. | Reordered, plus the entsize/NULL guard. |
| E7 | 555-573 | Med | `ElfLookup` (SysV .hash) had no bounds checks at all: bucket/chain index, `st_name`, and an infinite loop on a chain cycle. | Index < dynsym count, a step cap, and an `st_name < strtab size` check. |
| E8 | 287, 309-311 | Low | `(2+nbucket+nchain)*4` and the GNU bloom/bucket size were computed in 32-bit and could wrap on 32-bit ABIs. | 64-bit arithmetic. |
| E9 | 20-86, 426-626, 681 | Low (linkage) | Internal helpers (`ElfHash`, `GnuHash`, `offsetOf_*`, `dl_cb`, `_find_module_base`, `calculate_valid_symtabs_amount`, `_load_symtabs`, `GnuLookup`, `ElfLookup`, `LinearLookup*`) were global. Debug builds have no `-fvisibility=hidden`, so they were exported. `__riscv_hwprobe` was a **global definition of a name bionic itself exports**, which risks a clash or interposition on riscv64. | `static`. None are declared in any header; I grepped the repo to confirm no other users. |

### hook.c
| # | line | Sev | Issue | Fix |
|---|---|---|---|---|
| H1 | 1083-1154 | **High** | `load_modules_only()` was not re-entrant. `hook_unloader()` runs again on every `property_get` if unhooking `property_get` fails (line 1522). The second run leaks the old array and keeps the old `zygisk_module_length`, so it indexes the new `malloc(count)` array **out of bounds**. | Return early if modules are already loaded. Also `modules_count==0` now returns true instead of depending on `malloc(0)`. |
| H2 | 607 | **High** | `if (map->path && !strstr(...)) continue;` lets a NULL path through to `dlopen(NULL)`, which returns a handle to the main executable. | `!map->path \|\| !strstr(...)` |
| H3 | 499-513, 572-581 | Med | `collect_dl_libs` leaves an entry with `path == NULL` counted when strdup fails, and module entries (step 3) never checked strdup. NULL paths then reach `regexec()`, `strstr()` and `dlopen()`. | Drop the entry (`length--`). |
| H4 | 931-936 | Med | `rezygisk_module_register` indexes `zygisk_modules[DECODE_ID(api->impl)]` without the range check every other API entry point does. `impl` is module-controlled. | Same check as `api_connect_companion`. |
| H5 | 670-700 | Med | `api_plt_hook_register`/`_exclude`: `strdup` was unchecked (a NULL `symbol` then goes to `strcmp`/plti). For exclude, a failed strdup silently turned a symbol-specific exclude into the wildcard. The capacity check also ran outside the mutex. | strdup before locking, with regfree/free on failure; capacity re-checked under the lock. |
| H6 | 423-436 | Med | `ToReflectedMethod` result was unchecked (`CallIntMethod(NULL)` aborts) and `amethod_from_reflected_method` was unchecked (`amethod_get_data(0)` crashes). Methods beyond the 32-entry `hooks[]` were **not registered, yet `fnPtr` was overwritten with the original**, so the module believes the hook is live. | Skip with `fnPtr = NULL` (the existing "not hooked" signal) in all three cases. |
| H7 | 1013, 1036 | Med | `GetIntArrayElements` NULL was unchecked (OOM leads to a NULL dereference / `SetIntArrayRegion(NULL)`). | Guard plus `ExceptionClear`. |
| H8 | 1335, 1370, 1330 | Med | `GetStringUTFChars(*nice_name)` on a null jstring aborts, and `ReleaseStringUTFChars(…, NULL)` is invalid. | Guarded. ⚠ See R4: process flags then fail open. |
| H9 | 277-286 | Med | `ReopenOrDetach` hook: `read_std_string` can return NULL (null long-mode data pointer), which is passed to `strncmp`/`access`. | Fall through to the original. |
| H10 | 989-1005 | Low | `rz_fork_pre` closes every fd >= 1024, including the `opendir` stream's own fd, mid-`readdir`. | Fetch `dirfd` first and skip it. |
| H11 | 327-338 | Low | After `free(zygisk_modules)` in the unloader, `zygisk_module_length` stayed non-zero, leaving a dangling (ptr,len) pair. | Reset to 0 on both paths. |
| H12 | 140-141, 234-236, 390, 931 | Low (linkage/residue) | `zygisk_modules`, `zygisk_module_length`, every `old_*` / `new_*` hook symbol (`DCL_HOOK_FUNC`), `hook_jni_methods` and `rezygisk_module_register` were global. In debug builds they are exported from libzygisk.so with telling names (`new_fork`, `old_property_get`, …). | `static`. They are only used in this TU (jni_hooks.h is `#include`d) and appear in no header. `plti_ctx` was **left global** because plti.h isn't available to verify that it doesn't `extern` it. |

### ptrace_clear.c
| # | line | Sev | Issue | Fix |
|---|---|---|---|---|
| P1 | 47 | Low | `/dev/urandom` opened without `O_CLOEXEC`, and `read` was not retried on EINTR. | Added both. |
| P2 | 18 | Low | `/proc/self/status` opened without CLOEXEC; `()` prototypes. | `"re"`, `(void)`. |

---

## B. Found, NOT applied (risky, behavioural, or unverifiable): proposed diffs

**R1. High: an early unhook failure is forgotten, so libzygisk is munmapped with live hooks (hook.c:1480, 1406).**
`hook_unregister()` sets `should_unmap_zygisk = false` when unhooking `property_get` fails inside `hook_unloader()`. `rz_cleanup()` later sets it back to `true` unconditionally. The PLT slot in libandroid_runtime would then point into unmapped memory and crash.
```diff
+static bool unmap_blocked = false;   /* sticky: any unhook failure forbids munmap */
 static bool hook_unregister(...) {
   if (!(...)(&plti_ctx, lib_name, symbol, backup)) {
     ...
-    should_unmap_zygisk = false;
+    should_unmap_zygisk = false;
+    unmap_blocked = true;
@@ rz_cleanup
-  should_unmap_zygisk = true;
+  should_unmap_zygisk = !unmap_blocked;
```

**R2. Med (unverified): ownership of `lib_path_copy` in `api_plt_hook_register_v4` (hook.c:805-829).**
If `plti_add_manual_lib()` stores the pointer rather than copying it, then (a) the `free(lib_path_copy)` on the later strdup/`plt_hook_list_add` failure paths, and (b) `api_plt_hook_commit_v4`/`rz_cleanup` freeing `plt_hook_list[i].lib_path`, are use-after-frees inside plti. Check against the plti source. If plti keeps it, give plti its own `strdup` copy.

**R3. Med: `RegisterNatives` result is ignored (hook.c:452).**
On failure, modules have still been handed the original `fnPtr`s as if hooked, and `do_hook_zygote` records restore entries. Proposed:
```diff
-  (*env)->RegisterNatives(env, clazz, hooks, (jint)hooks_count);
+  if ((*env)->RegisterNatives(env, clazz, hooks, (jint)hooks_count) != JNI_OK) {
+    (*env)->ExceptionClear(env);
+    LOGE("RegisterNatives failed for %s", clz);
+    for (int i = 0; i < numMethods; i++) methods[i].fnPtr = NULL;
+  }
```

**R4. Med (policy): an unknown process name fails open.**
After H8/S4, a NULL `nice_name` or a `GetStringUTFChars` failure makes `rezygiskd_get_process_flags` return 0, so the process is not treated as on the DenyList. Before the fix it crashed. Consider failing closed, the same way the isolated-service branch already does (`ctx->info_flags |= PROCESS_ON_DENYLIST` when `ctx->process == NULL` and it is not the manager). This is left to the maintainers because it changes behaviour.

**R5. Med: `ElfLookup` chain bound uses the dynsym count, not `nchain` (elf_util.c).**
`chain_` has `nchain` entries (`d_un[1]`), which is normally equal to the dynsym count, but that is not guaranteed. A full fix needs a `chain_count_` field in `ElfImg` (header/ABI change, shared with ptracer). Similarly, `GnuLookup`'s `gnu_chain_[]` reads are not bounded by the GNU_HASH section end, and `hash >> gnu_shift2_` is UB when `gnu_shift2_ >= 32`. Proposed: store `gnu_chain_end_` and `nchain_` in `ElfImg_create`, check them in both walks, and reject `gnu_shift2_ >= 32` at parse time.

**R6. Med: hard-coded `FileDescriptorInfo` layout (hook.c:247-264).**
The offsets of `file_path` and `is_sock` depend on `sizeof(struct stat)` in bionic vs the framework build, on `off_t` width on 32-bit (`_FILE_OFFSET_BITS`), and on the libc++ string ABI (cpp_strings.c assumes the standard little-endian layout, with no `_LIBCPP_ABI_ALTERNATE_STRING_LAYOUT`). A mismatch means `close()` of a wrong fd in Zygote. This can't be validated without a device. I recommend a per-API-level self-check (e.g. verify that the `fd` field equals an open fd, and that `file_path` starts with `/`) before acting.

**R7. Low: `read_fd` hardening (socket_utils.c:108-149).**
- No `MSG_CMSG_CLOEXEC`. Received module and module-dir fds survive exec.
- No `MSG_CTRUNC` check.
- Extra fds in a multi-fd cmsg are leaked.
- Receives `int cnt` (4 bytes) with `MSG_WAITALL` while `write_fd` sends 1 byte. This works only because Linux stops a stream read at an SCM_RIGHTS boundary, which is fragile.

Not applied because module fds are handed to third-party modules and CLOEXEC changes their semantics.

**R8. Low: `hook_functions()` ignores `plti_add_lib`/`hook_register` failures (hook.c:1502-1511), and `entry()` returns before hooking if `stat(lib_path)` fails.** These are design choices; at minimum, log them as one summary.

**R9. Low:**
- `rezygiskd_get_info` leaves `root_impl`/`pid` unset on early error paths (daemon.c:143-153).
- `get_daemon_socket_path` ignores `snprintf` truncation and trusts `.sid` contents (daemon.c:35).
- `parse_int` has no overflow check (misc.c:12).
- `write_loop`/`read_loop` spin forever on EAGAIN with a dead non-blocking peer.
- `g_ctx` is read by `api_*` without synchronisation.
- `_load_symtabs` has a dead `if (!st_name)` check (elf_util.c:454).

### Out-of-scope finding (for the ptracer owner)
`ptracer/remote_csoloader.c:54,74,218,330,353,368,380,412,445,523,583` test `if (!read_loop_offset(...))`. A `-1` error and a short read both evaluate as success. They should be `!= (ssize_t)expected`. (S1 fixes the offset-0 semantics; it does not fix these checks.)

---

## C. Detection-relevant residue (not changed)
1. **Logs in release:** `NDEBUG` only removes LOGD/LOGV. All `LOGE`/`LOGW`/`PLOGE` stay, with tags `zygisk-core64`/`zygisk-elfutil64` (logging.h, elf_util.c:12), and they reach logcat from Zygote and app processes (e.g. "Closed leaked fd", "Failed to read modules from ReZygiskd", module paths). The format strings are also left in `.rodata` of the in-memory image until unmap. Suggest compiling LOGE/LOGW out in release, or using a neutral tag.
2. **Strings in the image:** `/data/adb/rezygisk`, `/data/adb/modules/%s/module.prop`, `ReZygiskd` and similar remain in memory if unmapping fails (`should_unmap_zygisk=false` path; see R1).
3. **Heap scrubbing (alloc.c):** `--wrap=free/realloc` scrubs only frees made by objects linked into libzygisk.so (including the static plti/csoloader). Buffers freed inside libc (`regfree`, `fclose`/stdio buffers, `opendir`/`closedir`, `strdup` done by the hooked `old_strdup` caller) are not scrubbed. The `realloc` shrink path keeps the block without scrubbing its tail. `self_path` is freed (and scrubbed) only on the successful-unmap path.
4. **Seccomp residue (ptrace_clear.c):** on kernels before 5.10 the injected filter stays installed in Zygote and is inherited by every child (one extra filter on every syscall). `Seccomp_filters:` is not shown on those kernels, but the zygote's `Seccomp: 2` is anomalous for anyone who can read its status.
5. **`ZYGISK_ENABLED=1`** in the environment of manager processes. This is intended, but it is a visible marker if a non-manager is ever misflagged.
6. **Exported symbols:** fixed for debug builds by H12/E9. Release already used `-fvisibility=hidden` plus `--exclude-libs,ALL` and `--strip-all`, so release was not affected.

---

## D. Verification

**cppcheck 2.x, `--enable=all --inconclusive --std=c11`:**
- Plain run (exact flags requested): `injector-cppcheck-before-plain.txt` and `injector-cppcheck-after-plain.txt`. Without configuration it **cannot parse** hook.c (`[[clang::musttail]]`) or elf_util.c (`ElfW`), so those two files are not analysed in that mode. Before and after are identical apart from `read_loop_offset` moving from "should be static" to "unused" (it is used by ptracer, which is outside the checked set).
- Configured run, `work/dev-reports/injector-cppcheck.sh` (with `-I` include paths, `ElfW(t)`, LP64/aarch64, and hook.c from a temp copy with `musttail` stripped): **64 findings before, 41 after**, and **no errors or warnings in either**. The change is 20 `staticFunction` resolved (E9/H12), 2 `funcArgNamesDifferent` resolved (S6) and 1 `constVariablePointer` gone; `read_loop_offset` moved from `staticFunction` to `unusedFunction` (it is used by ptracer, outside the checked set). What remains is style only:
  - `const`-pointer suggestions;
  - `unusedFunction` / `staticFunction` false positives for functions called from other TUs (ptracer, zygiskd protocol, `__wrap_free` required by `--wrap`, `entry`);
  - `unreadVariable g` in `ElfHash` (a false positive).

**gcc host checks (aarch64, gcc `-std=c11 -Wall -Wextra -fsyntax-only`, stubbed `android/log.h`, AOSP `jni.h`, and minimal plti/csoloader prototypes in `/tmp/stubs`):** all 9 .c files compile **warning-free both before and after** (the only diagnostic is gcc ignoring clang's `musttail`). Not compiled for 32-bit (no `-m32` multilib) and not with the NDK.

**Behavioural host tests:**
- socket_utils: pread-at-0 after `lseek`, string round-trip, `write_string(NULL)`, a short `read_uint32_t`, `read_string` with length SIZE_MAX, and SCM_RIGHTS fd passing. All pass.
- elf_util: compared HEAD and fixed against `dlsym` for the system libc and for test .so files built with `--hash-style=sysv` (ElfLookup path) and `--hash-style=gnu`. Results are identical (all MATCH).
- elf_util with a truncated ELF: HEAD gets SIGBUS; the fixed version is handled cleanly.

## Files changed
- `loader/src/common/socket_utils.c`, `daemon.c`, `misc.c`, `elf_util.c`
- `loader/src/include/socket_utils.h`
- `loader/src/injector/hook.c`, `ptrace_clear.c`
- Not changed: `alloc.c`, `cpp_strings.c`, `entry.c`, and the other headers (they had no safe fix worth making).

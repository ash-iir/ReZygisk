# zygiskd (userspace daemon) review: `zygiskd/src/`

Scope: `main.c zygiskd.c companion.c utils.c utils.h constants.h root_impl/{apatch,kernelsu,magisk,common}.{c,h}`. All files read in full.
Repo HEAD: `acdcd01`. No NDK and no device, so nothing was built for Android or run.
Verification:
- `gcc -std=gnu11 -fsyntax-only -Wall -Wextra` on every TU, with stub `android/log.h` and `sys/system_properties.h` in `/tmp/stub`. All TUs pass with 0 errors and 0 warnings after the fixes, ignoring the `gettid` and `enum : uint32_t` stub noise.
- cppcheck before and after (see below).

Artifacts:
- `work/dev-reports/zygiskd.diff`: the exact applied patch (`git diff -- zygiskd/src`)
- `work/dev-reports/zygiskd_cppcheck_before.txt`, `work/dev-reports/zygiskd_cppcheck_after.txt`

Line numbers below are **original (pre-patch)** lines unless marked "now".

---

## 1. cppcheck (`--enable=all --inconclusive --std=c11 zygiskd/src`)

| | Before | After |
|---|---|---|
| clarifyCalculation | utils.c:418 | gone |
| staticFunction | 9 (companion.c:27,51; apatch.c:68,77; utils.c:170,511,521,534,672) | gone |
| constVariablePointer / constParameterPointer | common.c:123, zygiskd.c:115, zygiskd.c:257 | gone |
| Remaining | – | only `information` lines: missingInclude (no sysroot), normalCheckLevelMaxBranches, checkersReport |

cppcheck cannot see most of the real bugs below: it lacks system headers and does not model the macro or protocol behaviour. gcc `-Wall -Wextra` found the LOG macro bug (§2, item 1).

---

## 2. Findings fixed in place (safe, minimal, each one marked `/* FIX: ... */`)

| # | File:line (orig) | Sev | Issue | Fix |
|---|---|---|---|---|
| 1 | utils.h:25-35 | **Med** | `LOGI/LOGW/LOGE` expand to **two bare statements**. In `if (x) LOGE(...);` (utils.c:209, 865, 875, 888, 906) only `__android_log_print` was conditional; `printf` **always ran**. gcc `-Wmultistatement-macros` | Wrapped in `do { ... } while (0)`. All uses were checked to be plain statements, so this is a drop-in change |
| 2 | utils.c:88-92 | Low | `set_socket_create_context` tid fallback leaked `FILE*` when `fwrite` failed | `fclose` before return |
| 3 | utils.c:105-114 | **Med** | `get_current_attr`: `fread(output,1,size)` then `output[ret]='\0'` is a 1-byte stack overflow when the attr fills the buffer | `fread(..., size - 1, ...)` |
| 4 | utils.c:338-351 | **Med** | `read_string`: for a zero-length string, `buf` was **never NUL-terminated**. Callers use uninitialized stack buffers (`zygiskd.c` GetProcessFlags `process[]` goes to `strcmp`, `magisk --sqlite`, and the keep-list match; companion `name[]`). Also `buf_size-1` underflow if `buf_size==0` | Always `buf[str_len]='\0'`; guard `buf_size==0` |
| 5 | utils.c:396 | Low | `exec_command` used `wait(NULL)`, which reaps *any* child | `waitpid(pid, NULL, 0)` |
| 6 | utils.c:418 | Style | **clarifyCalculation** `pfd.revents & ~POLLIN ? false : true`. Precedence was already `(a&b)?:`, so behaviour was correct but unclear | `return (pfd.revents & ~POLLIN) == 0;`. Same semantics |
| 7 | utils.c:181 | **Med** | Listener `socket()` without `SOCK_CLOEXEC` is inherited by every exec'd companion (`binder:0_1`) and by magisk/apd helpers. Companions outlive the daemon, so they keep the listening socket alive | `SOCK_STREAM \| SOCK_CLOEXEC` |
| 8 | zygiskd.c:454 | **Med** | `accept()` without CLOEXEC: the zygote client fd being served leaks into a companion spawned during that request (`spawn_companion` runs while `client_fd` is open). The companion then holds the zygote-side connection open forever | `accept4(..., SOCK_CLOEXEC)`. Passing the fd by SCM_RIGHTS is unaffected |
| 9 | zygiskd.c:259 | Low-Med | `spawn_companion` socketpair without CLOEXEC: each module's daemon end leaked into every later companion. The code already does `fcntl(companion_fd, F_SETFD, 0)` before exec, which shows CLOEXEC was intended | `SOCK_CLOEXEC`. The companion end is still cleared explicitly, so exec inheritance is unchanged |
| 10 | zygiskd.c:711 | Low | `open(module_dir, O_RDONLY)` without O_CLOEXEC | `\| O_CLOEXEC` |
| 11 | zygiskd.c:735-746 | **Med** | `UpdateMountNamespace` passed a client-supplied `mns_state` unvalidated to `save_mns_fd`. Any value other than 0 or 1 forks, opens the zygote ns fd, never caches it (**fd leak per request**), and returns the *mounted* ns | Reject values other than `Clean` and `Mounted` |
| 12 | zygiskd.c (includes) | Low | `sigaction` used without `<signal.h>` (only reached transitively) | `#include <signal.h>` |
| 13 | utils.c:559-574 | **Med** | `parse_mountinfo`: `sscanf` return ignored, so `id/parent/maj/min` were read **uninitialized** on a bad line. A line longer than 4096 bytes (overlay with many `lowerdir`s, which is realistic with many modules) was split by `fgets`, and its tail was parsed as a bogus mount entry | Init to 0; drain the over-long tail; skip if `sscanf` < 4 fixed fields. The head of a long line keeps root, target, type and source, so umount matching is preserved |
| 14 | root_impl/common.c:115-138 | **High** | `uid_from_pkg`: if no `/data/user_de/*/pkg` matched, it returned `APP_ID(st.st_uid)` with `st` **uninitialized**. That garbage uid could equal a real app's uid, so `uid_is_manager()` would return a false positive and that app gets `PROCESS_IS_MANAGER`, which skips the denylist and clean-mns flags | `found` flag; return 0 (the existing fail signal) |
| 15 | root_impl/apatch.c:48 | Low | `atoi(apatch_version + 4)` read past the NUL on short or empty `apd -V` output | Check the `"apd "` prefix, else `Abnormal` |
| 16 | root_impl/magisk.c:91-92 | Low | `output + strlen("value=")` read past the NUL on short output | Use it only if the `"value="` prefix is present and non-empty, else default pkg |
| 17 | root_impl/magisk.c | Low | `NAME_MAX` used without `<limits.h>` (gcc error in a clean environment) | `#include <limits.h>` |
| 18 | root_impl/kernelsu.c:134-139 | Low | ioctl path: when `ksud` is missing, `ksu_fd` (the KSU driver fd) stays open forever. `root_impl_cleanup` only closes it when impl==KernelSU | `close(ksu_fd); ksu_fd=-1;` |
| 19 | static linkage | Style | cppcheck staticFunction ×9 | `static` on `load_module`, `entry_thread`, `_apatch_free_package_config`, `_apatch_get_package_config`, `chcon`, `free_mounts`, `parse_mountinfo`, `umount_root`. Removed the `chcon` prototype from utils.h; it is not used elsewhere, which was checked with grep over the repo |
| 20 | utils.c:511 | Low | The daemon defined a **global `strndup`**, which interposes libc's symbol for the whole binary. It cannot simply become `static`: that conflicts with the `<string.h>` declaration | Renamed to `static zd_strndup`; the 6 call sites were updated. The loader has its own binary and is unaffected |
| 21 | common.c:123, zygiskd.c:115,120,257 | Style | const-correctness (cppcheck) | `const struct dirent *`, `const char *name`, `spawn_companion(const char *restrict name, ...)` |

---

## 3. Findings left as report-only (risky, or not verifiable without a device)

### R1. **High (detector-relevant).** kernelsu.c:144-154: KSU kernel umount is disabled as a side effect of *detection*

`ksu_get_existence()` sends `KSU_IOCTL_SET_FEATURE {feature_id=1 (kernel_umount), value=0}` while it is only probing. That probe runs:
- for `zygiskd root` (main.c:33), which is just a query CLI;
- when impl later resolves to **Multiple**. The daemon then exits (zygiskd.c:376-399), but KSU's in-kernel umount stays **off**. Nobody unmounts module mounts for denylisted apps, which shows up as a full mount divergence;
- the old prctl path never disables it. The two interfaces are inconsistent.

The general effect: once ReZygisk takes umount away from KSU, any process ReZygisk does not handle keeps every module mount, while the main app gets the clean ns. Examples are an isolated or app-zygote process where the loader's setns fails, or a crash before `UpdateMountNamespace`. That is exactly a main-vs-isolated mount divergence.

Proposed (not applied: it changes KSU interaction semantics and needs device testing):
```diff
--- a/zygiskd/src/root_impl/kernelsu.c
+++ b/zygiskd/src/root_impl/kernelsu.c
@@ ksu_get_existence
-  struct ksu_set_feature_cmd cmd = { .feature_id = 1, .value = 0 };
-  if (ioctl(ksu_fd, KSU_IOCTL_SET_FEATURE, &cmd) == -1) { LOGW(...); }
+  /* moved to ksu_take_over_umount(), called only once KernelSU is the selected impl */
@@
+void ksu_take_over_umount(void) {
+  if (!ksu_uses_new_ksuctl || ksu_fd == -1) return;
+  struct ksu_set_feature_cmd cmd = { .feature_id = 1, .value = 0 };
+  if (ioctl(ksu_fd, KSU_IOCTL_SET_FEATURE, &cmd) == -1)
+    LOGW("Failed to ioctl KSU_IOCTL_SET_FEATURE: %s\n", strerror(errno));
+}
--- a/zygiskd/src/main.c   (daemon path only, NOT the "root" subcommand)
   root_impls_setup();
+  { struct root_impl i; get_impl(&i); if (i.impl == KernelSU) ksu_take_over_umount(); }
   zygiskd_start(argv);
```
A more conservative option is to **leave kernel_umount enabled** (drop the ioctl), so KSU's umount remains a fallback for processes ReZygisk misses. Whether double umount is harmless needs device testing.

### R2. **Med (detector-relevant, unverified).** utils.c:741-753 `lock_clean_mns_propagation()` changes mountinfo propagation tags

In the clean ns, the daemon does `MS_REC|MS_SLAVE` on `/`, which matches what zygote does for app namespaces as far as I recall (not verified against AOSP here). It then sets `MS_REC|MS_PRIVATE` on `/apex /system /vendor /product /system_ext /odm /oem /*_dlkm`. Private mounts drop the `master:N` optional field in `/proc/self/mountinfo`.

As a result, a "clean" main app would show `/system`, `/vendor` and `/apex` lines **without** propagation tags. An isolated process or a stock app would show `master:N`. That is a cheap per-line fingerprint, and it *widens* main-vs-isolated divergence even when every root mount was removed.

Verify on device with `diff <(grep -E ' /(system|vendor|apex) ' /proc/<main>/mountinfo) <(... /proc/<isolated>/mountinfo)`.

Option (not applied, because it trades away the protection against late root mounts propagating into the cached clean ns):
```diff
-      lock_clean_mns_propagation();
+      /* keep rslave from "/" so propagation tags match a stock app ns; rely on the
+         hash_root_mounts() refresh in save_mns_fd to rebuild after late root mounts */
```

### R3. Med. utils.c:723-738 `umount_root` returns `true` even when umounts fail

Failures are only logged. `save_mns_fd` then caches the namespace as "clean" (`clean_mns_hash_valid=true`) although it may still contain module mounts. Proposed: count failures with `errno != EINVAL && errno != ENOENT` (EINVAL is expected after a parent's lazy detach) and return false if any, so `clean_mns_needs_retry` triggers. Not applied: a mount that permanently fails to unmount would mean no clean ns at all, which is a behaviour change.

### R4. Low-Med. utils.c:602-613 mountinfo octal escapes are not decoded

Targets containing space, tab, newline or backslash appear as `\040` and so on. `umount2()` on the escaped string fails with ENOENT, so such module mounts would survive in the clean ns. A decode helper is needed before `umount2`. Not applied: it needs care and testing.

### R5. Low-Med. zygiskd.c:454-461: any `accept` error other than EINTR breaks the loop and the daemon exits

This includes transient errors such as `ECONNABORTED` and `EMFILE`. Suggest `continue` for ECONNABORTED and back off on EMFILE/ENFILE. Not applied: a lifecycle change.

### R6. Low. Pipes in `exec_command` and `non_blocking_execv` are not `O_CLOEXEC`

Use `pipe2(link, O_CLOEXEC)`; the child's `dup2` clears the flag on stdout. Low value while the daemon is single-threaded, so it was left alone. Also, `dup2` return values are unchecked in the children (utils.c:377, 442).

### R7. Low. magisk.c `magisk_uid_should_umount` interpolates the process name into SQL

The name goes inside `"..."` without escaping. Process names come from zygote, so this is not attacker-controlled in practice, but a `"` breaks the query (it fails closed).

### R8. Low. companion.c `entry_thread`

It compares only `st_ino` and not `st_dev`, so an fd reused after the module closed it could be closed wrongly. The log text "Client fd changed" fires when the fd is **unchanged** (it is inverted). Cosmetic and edge-case; left.

### R9. Low. `read_fd` (utils.c:248-289)

It ignores `MSG_CTRUNC` and only takes the first fd; extra fds received in the same cmsg would leak. `MSG_WAITALL` with a 4-byte iov against a 1-byte send works on Linux because unix stream recv stops at an SCM_RIGHTS boundary, but it is fragile.

### R10. Low. `read_*/write_*` helpers

They do not retry short reads or EINTR. Callers mostly check sizes, so a short read becomes an error, not a corruption.

### R11. Low (unverified). `save_mns_fd` caches `mounted_namespace_fd` forever

The cache never checks the pid the request came from. This is fine while zygote shares init's ns; it is not re-validated after a zygote restart.

### R12. Info (inherent design). The clean ns is created by `unshare(CLONE_NEWNS)` in a forked child

Its mount IDs and ns inode differ from zygote's. Any process left in the zygote ns (for example an isolated service that does not get `PROCESS_CLEAN_MNS`, or one where setns fails) will differ in mount IDs and the mount set. Only the loader can fix that, by applying the same ns to isolated processes; it is out of this scope.

### R13. Low. `main()` returns 0 when `zygiskd_start` fails (socket creation or allocation)

The supervisor cannot tell success from failure.

### R14. Low (unverified). apatch.c:40 checks `/data/adb/ap/bin/apd` but executes `/data/adb/apd`

This is consistent with APatch layouts I have seen, but it was not confirmed here.

---

## 4. Detector notes: TMP_PATH, mount residue, `/data/local/tmp`

**`/data/local/tmp`: zygiskd never touches it.** `grep -rn "local/tmp"` over the whole repo finds zero hits in `zygiskd/src`. The only hits are `Makefile:15-16,124`, the developer `make install` flow. It `adb push`es the module **zip** to `/data/local/tmp` and runs `ksud module install` on it, and that file stays behind on dev devices that used `make install`. It is a zip, not `ksud`. The detector's "ksud in /data/local/tmp" (Native Root) finding is a **KernelSU/ksud artifact and is not produced by ReZygisk's daemon**. zygiskd only *checks for* `/data/adb/ksu/bin/ksud` (kernelsu.c:99, 134) with `access()`, which is read-only.

**TMP_PATH = `/data/adb/rezygisk`** (zygiskd.c:42):
- The directory, `.sid` and its contents are created and wiped by `module/src/post-fs-data.sh` and `uninstall.sh`, which are outside this scope.
- zygiskd only reads `.sid` and binds unix sockets inside the directory (`<sid>_3`/`_6`, `<sid>_m`, or the `cp32.sock`/`cp64.sock`/`init_monitor` fallback).
- It also only reads `/data/adb/rezygisk_clean_app_mns` and `/data/adb/rezygisk_mns_keep.list`.
- Everything sits under `/data/adb`, which untrusted apps cannot search, so there is no stat oracle. These are **regular files and sockets, not mounts**, so TMP_PATH adds nothing to mountinfo.

**Mount residue:** zygiskd performs **no mount operation in the global or zygote namespace**. Every `mount` and `umount2` call happens in the forked child after `unshare(CLONE_NEWNS)` (utils.c:871-894), and that child `_exit`s. The daemon itself only `setns`es into init's ns (main.c:54). zygiskd therefore leaves no mount artifacts.

What it *does* influence is the **content of the clean ns**:
- R2: propagation tags are stripped on system partitions;
- R3 and R4: incomplete umount is silently accepted, and escaped paths are never unmounted;
- R1: KSU kernel umount is disabled, which removes the fallback for processes that miss the clean ns.

These are the daemon-side contributors to main-vs-isolated divergence, and all of them need device verification.

---

## 5. Summary

- **Found:** 21 issues fixed and 14 left as report-only items.
- **Fixed in place:** 1 high, 8 medium, and the rest low or style. They are listed in §2, and the patch is in `work/dev-reports/zygiskd.diff`.
  - The high one is `uid_from_pkg`'s uninitialized uid, which could give a false "is manager" result.
  - The mediums include the two-statement LOG macros, the `read_string` missing NUL, the `get_current_attr` overflow, fd leaks into companions (CLOEXEC), the unvalidated `mns_state` fd leak, and the `parse_mountinfo` uninitialized values and split lines.
  - cppcheck: `clarifyCalculation` (utils.c:418), all 9 `staticFunction` and all 3 const findings are cleared; only informational lines remain.
- **Left:** R1 (KSU kernel_umount disabled during detection, high and detector-relevant) and R2 (MS_PRIVATE fingerprint) carry proposed diffs above. R3 to R14 are documented. Nothing was compiled for Android or tested on a device.

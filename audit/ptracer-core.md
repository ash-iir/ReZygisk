# ReZygisk ptracer core review — `monitor.c` + `main.c`

Scope (edited files only): `loader/src/ptracer/monitor.c`, `loader/src/ptracer/main.c`.
Reviewer: C systems dev. No Android NDK/device here, so nothing was compiled against Bionic or run; verification was gcc `-Wall -Wextra -fsyntax-only` (with small stubs for Android-only headers) and `cppcheck --enable=all --inconclusive --std=c11`. **No test results or detector outcomes are claimed.**

Line numbers below refer to the files **as originally read** (pre-edit).

Severity key: **bug** = incorrect behaviour / crash / UB; **risk** = correctness hazard under some inputs/timing; **detection** = contributes to root-detectability; **style** = cosmetic / lint.

---

## Summary

| # | File:line | Sev | Issue | Status |
|---|-----------|-----|-------|--------|
| 1 | main.c:1-6 | bug | `kill`/`SIGKILL` used with no `<signal.h>` (compiled only by transitive luck) | **fixed** |
| 2 | main.c:38-49 | bug | `ctl` branch guarded by `argc>=2` but dereferences `argv[2]` → OOB / NULL `strcmp` | **fixed** |
| 3 | main.c:28-33 | risk | `strtol` result unchecked → `kill(0/-1, SIGKILL)` on bad arg | **fixed** |
| 4 | main.c:64-68 | bug | `info` read uninitialized when daemon unreachable (early return in `rezygiskd_get_info`) | **fixed** |
| 5 | monitor.c:1174-1178 | bug | `waitpid` error fall-through: phantom `pid==-1` + stale status, and WNOHANG busy-spin | **fixed** |
| 6 | monitor.c:637-641 | bug | socket fd leaked on `bind()` failure | **fixed** |
| 7 | monitor.c:1675-1696 | risk | `monitor_events_init()` / `register_event()` return values ignored → init SEIZEd but SIGCHLD never serviced | **fixed** |
| 8 | monitor.c:956-964 | risk | forked child uses `exit()` (flushes inherited stdio) + `strcat` into partly-init buffer | **fixed** |
| 9 | monitor.c:1323,1342-1345 | risk | `sprintf` → `snprintf`; forked child `exit()` → `_exit()` | **fixed** |
| 10 | monitor.c:819-828, 858-869 | risk | SET_INFO failure/truncation paths leave `modules_len` non-zero over NULL/partial array; `malloc(count*size)` overflow | **fixed** |
| 11 | monitor.c:721-728 | risk/detection | `START`: `PTRACE_SEIZE` return ignored → status shows ✅ while init untraced | **fixed** |
| 12 | monitor.c:734-743 | bug | `STOP`: `PTRACE_INTERRUPT` return ignored → wedged in `STOPPING` forever if it fails | **fixed** |
| 13 | monitor.c:461,831,1617,1623,852 | style | cppcheck `constVariablePointer` | **fixed** |
| 14 | — | style | cppcheck `staticFunction`/`unusedFunction` (12+1) | **left (explained)** |
| 15 | monitor.c:535,724,1108 (SEIZE on init) | detection | permanent `PTRACE_SEIZE` of pid 1 — upstream #415 | **assessed, not changed** (see §Detection) |
| 16 | monitor.c:1184, 1254-1255, 1298-1300, 1315, 1372 | risk | several `ptrace`/`kill`/`waitpid` returns unchecked in the hot path | **left (explained)** |

`cppcheck` before/after: real-defect count = **0** both times (findings were `missingIncludeSystem` info, plus the style notes in #13/#14). #13 cleared; #14 intentionally left. Artifacts: `cppcheck-before*.txt`, `cppcheck-after*.txt`, and the full applied diff in `ptracer-core.patch`, all in this directory.

---

## Fixed issues (detail)

### 1. `main.c` — missing `<signal.h>` **(bug)**
`main()` calls `kill(pid, SIGKILL)` in the `trace` branch. Neither `kill` nor `SIGKILL` is declared by the included headers. gcc confirms `implicit declaration of function 'kill'` / `'SIGKILL' undeclared`. It builds today only because some other header happens to pull `signal.h` in transitively on the real toolchain — fragile. **Fix:** `#include <signal.h>` (also `<errno.h>`, `<limits.h>` for #3).

### 2. `main.c` — `ctl` out-of-bounds `argv[2]` **(bug)**
```c
} else if (argc >= 2 && strcmp(argv[1], "ctl") == 0) {
  if (strcmp(argv[2], "start") == 0) ...
```
Entered on `argc>=2` but immediately reads `argv[2]`. A bare `ctl` has `argc==2`, so `argv[2]` is `argv[argc]` which is `NULL` → `strcmp(NULL, ...)` is UB (segfault). **Fix:** require `argc >= 3`.

### 3. `main.c` — unvalidated pid before `kill` **(risk)**
`long pid = strtol(argv[2], 0, 0);` then on trace failure `kill(pid, SIGKILL)`. A non-numeric arg yields `0` → `kill(0, SIGKILL)` signals **the whole process group**; a negative arg can signal a group or (`-1`) every process the uid may signal. **Fix:** `strtol` with full `endptr`/`errno` validation, reject `pid <= 1` and `> INT_MAX`, cast to `int` for `trace_zygote`.

### 4. `main.c` — uninitialized `rezygisk_info` **(bug)**
`rezygiskd_get_info()` (see `loader/src/common/daemon.c:130`) returns early without setting `pid`/`root_impl` when the daemon socket can't be reached or a read fails (it only sets `running=false`). `info` is a plain stack struct, so `printf("...PID: %d", info.pid)` and the `root_impl` switch then read indeterminate values. **Fix:** zero-init `info`, and bail with a clear message + `free_rezygisk_info` when `!info.running`.

### 5. `monitor.c` — `waitpid` error fall-through + busy-spin **(bug, most serious correctness bug)**
```c
while ((pid = waitpid(-1, &sigchld_status, __WALL | WNOHANG)) != 0) {
  if (pid == -1) {
    if (tracing_state == STOPPED && errno == ECHILD) break;
    PLOGE("waitpid");          // <-- then FALLS THROUGH
  }
  if (pid == 1) { ... }        // pid is -1 here, but sigchld_status is STALE
```
On any `waitpid` error other than ECHILD-while-STOPPED (e.g. `EINTR`, or ECHILD while still TRACING), execution continues into the body with `pid == -1` and the **previous** iteration's `sigchld_status`. The `STOPPED_WITH(...)` macros then re-evaluate stale status against a bogus pid. Worse, with `WNOHANG` a persistent error returns `-1 != 0` every time, so the outer `while` **spins forever at 100% CPU** inside the epoll callback, which also starves the whole event loop (the monitor stops servicing init fork events → init hangs on its next trace-stop). **Fix:** on `-1`, `continue` for `EINTR`, otherwise log (unless the clean STOPPED/ECHILD case) and `break` out of the drain loop.

### 6. `monitor.c` — socket fd leak on bind failure **(bug/leak)**
`rezygiskd_listener_init()` returns `false` on `bind()` failure without closing `monitor_sock_fd`. On hot-reload retries this leaks a descriptor each time. **Fix:** `close` + reset to `-1` before returning false.

### 7. `monitor.c` — ignored init-path return values **(risk)**
`init_monitor()` ignored the results of `monitor_events_init()` and both `monitor_events_register_event()` calls. If epoll creation or a registration failed, the monitor still ran `monitor_events_loop()` having already `PTRACE_SEIZE`d init — but with no SIGCHLD handler registered, so every init `PTRACE_EVENT_FORK`/trap stop would leave init **stopped indefinitely** (a boot hang). **Fix:** check each; on failure, tear down what was set up and `exit(1)` (kernel auto-detaches init on tracer death).

### 8 & 9. `monitor.c` — forked-child `exit()` and unbounded string ops **(risk)**
- `ensure_daemon_created`: child did `char daemon_name[PATH_MAX] = "..."; strcat(...)` then `exit(1)` on exec failure. `exit()` in a `fork()` child runs `atexit`/stdio flush on buffers **inherited from the monitor**, duplicating pending output. **Fix:** `snprintf` for the name, `_exit(1)`.
- The tracer-exec child similarly used `sprintf(pid_str,...)` and `exit(1)`. **Fix:** `snprintf`, `_exit(1)`. (These are small, mechanical, unambiguously correct.)

### 10. `monitor.c` — SET_INFO module-list state hazards **(risk)**
Two problems in the `DAEMON*_SET_INFO` handler:
- `malloc(info->modules_count * sizeof(char *))` — `modules_count` is a `uint32_t` straight off the socket; the multiply can overflow on 32-bit. **Fix:** `calloc(count, size)` (checked multiply, and zero-fills so a partial failure leaves NULL slots).
- On the alloc-failure path and the `set_info_modules_cleanup` path, `environment_information->modules` is freed/NULLed but `modules_len` is left at the old/expected count. Later `update_status()` and shutdown loops iterate `modules_len` over a NULL or partially-populated array → NULL deref / use of freed/garbage pointers. **Fix:** reset `modules_len = 0` on both paths.

### 11. `monitor.c` — `START`: unchecked `PTRACE_SEIZE` **(risk + detection-adjacent)**
The `START` command did `ptrace(PTRACE_SEIZE,1,...)` and unconditionally set `tracing_state = TRACING`. If the seize fails (EPERM, another tracer already attached), the module advertises a green "Monitor: ✅" while init is **not** traced, so zygote restarts are silently missed. **Fix:** only transition to TRACING when the seize succeeds; otherwise log and leave state unchanged.

### 12. `monitor.c` — `STOP`: unchecked `PTRACE_INTERRUPT` **(bug)**
`STOP` set `tracing_state = STOPPING` then issued `PTRACE_INTERRUPT`. Detach happens **only** when init's `PTRACE_EVENT_STOP` arrives in the sigchld loop. If the interrupt fails, that stop never comes and the monitor is stuck in `STOPPING` indefinitely (never detaches, never resumes cleanly). **Fix:** issue the interrupt first; only enter `STOPPING` if it succeeded.

### 13. `monitor.c` — cppcheck `constVariablePointer` **(style)**
`de`, `end`, `injected64`, `injected32`, `raw_modules` made `const`-qualified. Cleared.

---

## Left unfixed (and why)

### 14. `staticFunction` / `unusedFunction` (style) — **left**
cppcheck suggests `static` linkage for `monitor_events_*`, `rezygiskd_listener_*`, `sigchld_listener_*`, `should_stop_inject{32,64}`, and flags `parse_ptrace_event` (in `utils.h`) unused. These are **false positives of single-TU analysis**: the functions are the module's public surface and are legitimately defined non-static even though no *other* in-repo TU references them, and `parse_ptrace_event` is a shared inline header helper. Adding `static` is plausibly correct but is a cross-cutting API decision and risks surprising other devs mid-refactor; `utils.h` is **out of my edit scope** anyway. Left deliberately; no behavioural impact.

### 16. Unchecked `ptrace`/`kill`/`waitpid` in the SIGCHLD hot path — **left**
Several calls in `sigchld_listener_callback` ignore their return: `PTRACE_GETEVENTMSG` (1184), `PTRACE_SETOPTIONS`+`PTRACE_CONT` (1254-1255), the stop/cont/waitpid trio around injection (1298-1300), and the trailing `PTRACE_DETACH`s (1315, 1372). These are *defensible* as-is: the tracee may have already died (EXEC race, kill-too-much path), so failures are often expected and benign, and the surrounding logic re-derives state on the next event. Adding hard error handling here changes timing-sensitive, detector-relevant behaviour and risks regressing zygote capture. I flag them for a maintainer who can test on-device, but I did **not** touch them — this is exactly the "risky without a device" boundary the brief draws.

---

## Detection assessment: permanent `PTRACE_SEIZE` of init (issue #15)

**The signal.** `claim_init_tracer()` does `PTRACE_SEIZE(1, PTRACE_O_TRACEFORK)` at startup and the monitor stays attached to pid 1 for its whole lifetime, detaching only on `STOP`/`EXIT`. A detector reading `/proc/1/status` sees `TracerPid:` ≠ 0 (and can infer ptrace via `State: t (tracing stop)` transients). This is the Duck-Detector "init ptrace evidence" signal and the acknowledged-unsolved upstream issue #415. Nothing about the surrounding fixes changes this.

**Can the trace window be shortened without breaking zygote capture?**

The mechanism the monitor relies on is: `PTRACE_O_TRACEFORK` on init makes every `fork()` by init trap in the tracer, which is how a **restarted** zygote (after a crash, or on soft-reboot) is caught and re-injected. The reason init is traced *at all* is to catch those restarts — the initial zygotes could in principle be caught another way, but restarts fundamentally require being attached to their parent (init) at the moment of the fork.

Good news: **the fork already has partial support for this.** There is an opt-in `AUTO_DETACH_INIT_TOGGLE` (`/data/adb/rezygisk_auto_detach_init`, surfaced in the WebUI settings). When set, `maybe_auto_detach_init()` detaches init once all expected zygotes are injected (and zygote_next cleanup, if enabled, is done), via `PTRACE_INTERRUPT` → `STOPPING` → detach on EVENT_STOP, leaving `monitor_stop_reason = "auto-detached"`. Re-attach on the *next* restart is handled by `handle_zygote_exit()`: while auto-detached, the monitor still watches each live zygote through a **pidfd** (or a 1s timerfd fallback), and when a watched zygote dies it calls `PTRACE_SEIZE(1, ...)` again and re-enters TRACING. So the "detach when both caught, re-SEIZE on next zygote restart" design the brief describes **already exists** and is the right shape.

**So why is it off by default, and should the window be shortened further?** Two concrete race windows make aggressive/default detaching unsafe, and I did **not** change the default or the logic:

1. **Death-detection gap.** Re-seize is driven by noticing the watched zygote *exited* (pidfd EPOLLIN, or a ≤1s `kill(pid,0)==ESRCH` poll). Between a zygote's death and init re-forking its replacement, the monitor must (a) notice the death, (b) re-SEIZE init, (c) catch the fork. With the timerfd fallback this detection can lag up to ~1s; init can fork the replacement zygote inside that gap and it is **missed** (uninjected zygote = no module code in apps). The pidfd path is faster but the `PTRACE_SEIZE`→fork ordering is still a genuine race — which is exactly why `schedule_soft_reboot_nudge()`/`find_init_child_by_cmdline()` exist as a 2s mop-up that SIGKILLs a missed zygote to force another restart. That mop-up is a visible, heavyweight workaround, not a guarantee.

2. **Soft-reboot / multi-zygote timing.** On a soft reboot init may refork zygote(s) nearly simultaneously; detaching the instant the first pair is injected can miss a subsequent re-exec. The existing code couples detach to "all *expected* ABIs injected" plus the nudge timer specifically to paper over this.

**Honest conclusion.** The trace window *can* be shortened — the fork already implements detach-after-inject + re-seize-on-restart behind a toggle — but it **cannot be made the safe default purely in `monitor.c`/`main.c`** without accepting a real risk of missing zygote restarts in the death-detection and soft-reboot race windows above. Making it robust needs a more reliable "init is about to re-fork a zygote" trigger than death-polling (e.g. kernel-side notification, or keeping a *very* short re-seize path), which is outside these two files and outside what can be validated without a device. I therefore **left the default behaviour unchanged** and did not weaken the existing nudges. The honest statement for #415 remains: this fork mitigates the signal with an opt-in auto-detach, but does not defeat the detector, and I am not claiming it does.

A minimal, *low-risk* improvement that stays within scope and does not touch timing: issue #11's fix already stops the module from falsely reporting ✅ when a (re-)seize fails, so an operator using the auto-detach toggle gets truthful status about whether init is actually traced at any moment. No further `monitor.c` change is safe to apply blind.

---

## Verification performed

- `gcc -std=gnu11/gnu2x -Wall -Wextra -fsyntax-only` on both files (Android-only headers stubbed; the Bionic-vs-glibc `sigabbrev_np` redecl and daemon.h `pid_t`/`uint32_t` noise are toolchain artifacts, not code defects). Both compile clean after fixes.
- `cppcheck --enable=all --inconclusive --std=c11` (and an `--check-level=exhaustive` pass with `-I` include paths). Zero real defects before or after; the 4 `constVariablePointer` style notes were cleared, the `staticFunction`/`unusedFunction` notes left as explained.
- **Not done (no device/NDK):** no Bionic compile, no link, no runtime/on-device test, no detector run. No such results are claimed anywhere in this report.

Artifacts in this directory: `cppcheck-before.txt`, `cppcheck-before-deep.txt`, `cppcheck-after.txt`, `cppcheck-after-deep.txt`, `ptracer-core.patch` (full applied diff).

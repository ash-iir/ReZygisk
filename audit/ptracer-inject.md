# ptracer / remote injection audit

Scope: `loader/src/ptracer/ptracer.c`, `utils.c`, `remote_csoloader.c` (+ `utils.h`, `remote_csoloader.h`).
I read all three files in full. Line numbers are **post-edit** unless marked "orig".

**Verification limits.** There is no NDK and no device here, so nothing was built for Android or run. What was done:
- `cppcheck 2.17.1 --enable=all --inconclusive --std=c11` before and after: a raw run, plus a configured run per arch (aarch64/arm/x86_64/i386, with `ElfW`/`LP_SELECT` defined).
- `gcc -std=gnu11 -fsyntax-only -Wall -Wextra` on the host, which is **aarch64 glibc** (same ISA as the main target). It used a stub `android/log.h` and a prelude that stands in for bionic's transitive includes. There are no cross compilers, so the arm32/x86 `#if` branches were checked by cppcheck only, not by gcc.

Artifacts: `work/dev-reports/ptracer-cppcheck/` (`run.sh`, `gcc_check.sh`, `raw_{before,after}.txt`, `configured_{before,after}.txt`, `gcc_{before,after}.txt`, `applied.diff`, `stub/`).

## Static-analysis results

| Run | Before | After |
|---|---|---|
| cppcheck raw | 2× `unknownMacro ElfW` **aborts analysis** of utils.c and remote_csoloader.c; plus 1 constVariablePointer, 1 staticFunction, 3 unusedFunction (cross-TU noise) | identical (line shifts only) |
| cppcheck configured (4 archs) | 10 style only: knownConditionTrueFalse `!name` (remote_csoloader.c:481), unreadVariable/unreachableCode in REL `#else` fallback (arch-config artifacts, not real), constParameterPointer `args`, staticFunction ×5, constVariablePointer `lib_path` | identical set (line shifts only). **No new findings** |
| gcc aarch64 -Wall -Wextra | 0 diagnostics | 0 diagnostics |

cppcheck flagged none of the real bugs below. They come from manual review.

## Findings

### Fixed (applied, each marked `FIX(ptracer-audit Fn)`)

| ID | file:line | Sev | Issue | Fix |
|---|---|---|---|---|
| F1 | remote_csoloader.c:39 (helper); reserve mmap check 916; segment/bss mmap checks 1057/1112/1147/1176 | **bug** | `remote_syscall()` returns the raw kernel value. A failed mmap is `-errno` (e.g. `-ENOMEM` = 0x…fff4), **not** `MAP_FAILED` (-1). The checks `!x \|\| x == MAP_FAILED` missed it. On LP64 a `-ENOMEM` reserve also passes `remote_base < min_addr` (it's huge), so the loader then did **`MAP_FIXED` mmaps at a garbage `load_bias` inside zygote**. | Added `remote_syscall_failed(ret)`, which is true when `ret == 0 \|\| ret >= (uintptr_t)-4095`. Used it for the reserve and all file/bss mmaps. The anon path already compares `== seg_page`, which is correct. |
| F2 | remote_csoloader.c ~1061, 1084, 1116, 1151, 1180 | **bug** (leak) | Four mmap-failure paths (writable file seg, writable bss, RO file seg, RO bss) closed the remote fd but **never munmapped the `map_size` PROT_NONE reservation**, leaking it in zygote. Other error paths already did this. The tail-zero failure path leaked both the reservation and the remote fd. | Added `SYS_munmap(remote_base, map_size)` before the close on all 5 paths, plus the missing `SYS_close` on the tail-zero path. Same pattern as the existing invalid-segment path. |
| F3 | remote_csoloader.c:31-37 + all 11 read sites | **bug** | `read_loop_offset()` returns `ssize_t`: -1 on error, a short count at EOF. All callers used it as a bool (`!read_loop_offset(...)`), so **-1 and truncated reads counted as success**, leaving `Ehdr`/`Phdr`/`Dyn`/`Sym`/`Rel(a)` partly uninitialised. It could also loop on error in the GNU-hash chain walk. | Added `read_exact()`, which requires `== (ssize_t)len`, and switched every call in this file to it. Note: another agent, in `common/socket_utils.c`, made `read_loop_offset` always `pread` (it used `read()` when offset==0). That's compatible, and both changes are needed. |
| F4 | remote_csoloader.c:80-86 | risk→bug | `compute_load_layout` checked only the ELF magic. A wrong-bitness lib (e.g. lib vs lib64 mixup) or odd `e_phentsize` was parsed as native `ElfW(Phdr)`, and `e_phnum==0` meant `malloc(0)`. | Now rejects when `EI_CLASS != LP_SELECT(ELFCLASS32, ELFCLASS64)`, `e_phnum == 0`, or `e_phentsize != sizeof(ElfW(Phdr))`. |
| F5 | utils.c:361-368, loop ~420 | bug (x86 only) | `find_syscall_gadget` stepped by `insn_size` (2) on x86_64/i386. x86 code is byte-aligned, so a `0F 05`/`CD 80` at an odd offset was never found. That can fail injection on x86 emulators even though the vDSO has `syscall`. Jumping straight to any matching byte pair executes it correctly. | Added `scan_step`: 1 on x86, 4 on aarch64 (unchanged). ARM/Thumb loops untouched. |
| F6 | utils.c:295-301 | risk | `remote_call` ignored the `PTRACE_CONT` result. On failure it went on to `waitpid` and read a stale stop as the call result. | Checks the result, logs, and returns 0. That's the same failure value callers already handle. |
| F7 | ptracer.c:87-99 | **bug** | If `find_module_return_addr(map,"libc.so")` returned NULL, `remote_call` used return address 0. A crash at PC 0 inside the injector entry then gave `regs.REG_IP == libc_return_addr` (0 == 0), so **a failed injection was reported as success**. | Fails early: frees both maps, restores IP to `__libc_init` like the other failure paths, returns false. |

### Left alone (risky or needs device validation): proposed changes

| ID | file:line | Sev | Issue | Proposed fix |
|---|---|---|---|---|
| P1 | utils.c:776-797 `ptrace_poke_uintptr` | bug (latent) | The unaligned fallback patches only one word. A pointer spanning two words loses the high bytes (`value << shift` is truncated). GOT slots are always pointer-aligned, so this path is effectively dead. | Do a peek/patch/poke of both words, or just reject unaligned `addr` with an error (diff below). |
| P2 | ptracer.c:104-112, 226-232 | risk | When `remote_csoloader_load_and_resolve_entry` fails, regs are **not** reset to `__libc_init`. The F7 path and the later failure paths do reset them. `trace_zygote` then returns false without `PTRACE_DETACH`. With `PTRACE_O_EXITKILL`, zygote is killed if the tracer exits, otherwise it stays stopped at the fault. That may be intended ("fail closed → zygote restart"), so it was left as is. | `backup.REG_IP = libc_init_target; set_regs(pid,&backup);` on that path, and `ptrace(PTRACE_DETACH,pid,0,0)` after `inject_on_main` fails in `trace_zygote`. Needs a device test that zygote resumes cleanly without zygisk. |
| P3 | remote_csoloader.c:961, 1203 | risk | `segs[64]` silently drops PT_LOAD segments past 64. Those stay `PROT_READ\|PROT_WRITE` (W+X policy violation / detection surface) instead of getting their final protections. | Treat overflow as a hard error (munmap + cleanup), or size `segs` from `e_phnum` with calloc. |
| P4 | remote_csoloader.c:367-419 | risk | `nsyms` comes only from `DT_GNU_HASH`. A library linked `--hash-style=sysv` gets `nsyms = 0`, so `find_dynsym_value("entry")` always fails. `resolve_symbol_addr` also doesn't bound `sym_idx` by `nsyms`. | Fall back to `DT_HASH` (`nchain` = header[1]). Bound-check `sym_idx`. |
| P5 | ptracer.c:209-213, 226 | risk | `kill(SIGCONT)`, `PTRACE_SYSCALL`, and `wait_for_ptrace_syscall_stop(&dummy)` results are ignored. `STOPPED_WITH(SIGSTOP, PTRACE_EVENT_STOP)` at 226 checks `status` from the **initial** post-SEIZE wait, not the current stop. It looks intentional but is fragile. | Check the PTRACE_SYSCALL/wait results and bail with a detach. Document or rename the status the 226 check relies on. Needs a device test, since the stop sequence varies by kernel. |
| P6 | utils.c:702-716 / 728 | risk | `wait_linker_ready` has no "found" flag: if no `app_process` mapping matches, it reads GOT address 0 (fails with a misleading message). If several match, the last one wins. The poll loop is unbounded (it only ends when the GOT changes or the wait fails). | Add a `found` flag and `break` on the first match. Consider an iteration cap. |
| P7 | utils.c:715 | risk | GOT slot = `m->start - min_vaddr + got_off` assumes `min_vaddr` is page-aligned. `m->start` is page-aligned. | Use `page_start(min_vaddr)` as bias (same as remote_csoloader's `compute_load_layout`). |
| P8 | utils.c:398-418 | risk (arm32) | In the non-vDSO pass, ARM `EF000000` and Thumb `DF00` byte matches can hit literal-pool data inside exec segments. Executing them in the chosen mode is still `svc 0`, so this is mostly benign, but Thumb is only tried after no ARM match exists anywhere in the region. | Acceptable. Optionally prefer vDSO Thumb before a non-vDSO ARM match. |
| P9 | utils.h:1-20, misc.h:30 | style/portability | `utils.h` uses `struct user_regs_struct`, `NSIG`, and `sys_signame` without including `<sys/user.h>`/`<signal.h>`. `misc.h` uses `dev_t`/`ino_t` without `<sys/types.h>`. It works only through bionic's transitive includes (confirmed by the glibc syntax check). | Add the explicit includes. Not applied: misc.h is out of scope, and touching utils.h includes can't be verified against bionic here. |
| P10 | utils.c:78 / 107 | style | On aarch64 the fallback `ptrace(12/13 = GETREGS/SETREGS)` doesn't exist (EIO). It's harmless but logs twice. `get_regs` doesn't check `iov.iov_len` after GETREGSET. | Limit the fallback to `__arm__`. |
| P11 | utils.c:988/995 `tracee_skip_syscall` | style | Calls `exit(1)` from a helper. The tracer dies instead of returning an error. | Return bool and let `wait_for_trace` decide. |
| P12 | remote_csoloader.c:481 | style | `!name` is always false (it's `&strtab[x]`). cppcheck flags this. | Drop `!name \|\|`. |
| P13 | remote_csoloader.c:852 | style | `regs->REG_SP = remote_path` has no effect: every `remote_syscall` ends with `*regs = saved_regs` (the tracee's real regs). The comment about protecting the string from `remote_call` is misleading. The string is zeroed right after `openat`, so it's harmless. | Remove the line or fix the comment. |

Checked and found OK: the register ABI in `remote_call` (x86_64 SysV: 16-byte alignment then push of return address gives SP≡8 mod 16 at entry; i386 cdecl; AAPCS64 x0-x7 + LR; AAPCS r0-r3 + LR + CPSR.T from bit 0). `remote_syscall` arg registers (x8/r7/rax+orig_rax/eax; x86_64 4th arg in r10). aarch64 BTYPE clearing. mmap2 page-unit offset on LP32. `break_addr` thumb-bit preservation. Every fd/heap free on host-side error paths in remote_csoloader (all were balanced except the remote-side leaks fixed in F2).

### Proposed diff for P1 (not applied)
```diff
 bool ptrace_poke_uintptr(pid_t pid, uintptr_t addr, uintptr_t value) {
   ...
-  /* Handle unaligned fallback if address is not word-aligned */
-  uintptr_t shift = (addr & word_mask) * 8;
-  ... single-word peek/patch/poke ...
+  /* A pointer-sized store at an unaligned address spans two words; the old
+     single-word patch dropped the high bytes. GOT slots are always aligned. */
+  LOGE("unaligned ptrace_poke_uintptr at 0x%" PRIxPTR " not supported", addr);
+  return false;
 }
```

### Proposed diff for P3 (not applied)
```diff
-    if (segs_count < (sizeof(segs) / sizeof(segs[0]))) {
-      segs[segs_count].addr = seg_page;
-      ...
-    }
+    if (segs_count >= (sizeof(segs) / sizeof(segs[0]))) {
+      LOGE("Too many PT_LOAD segments (>%zu)", sizeof(segs) / sizeof(segs[0]));
+      /* munmap(remote_base,map_size); close remote_fd; free(phdr); close(fd); */
+      return false;
+    }
+    segs[segs_count].addr = seg_page; ... segs_count++;
```

## Summary
- **Found:** 20 items. 7 fixed (5 bugs: F1, F2, F3, F5, F7; 2 risks: F4, F6). 13 left (P1-P13: 1 latent bug, 7 risks, 5 style).
- **Most important:** F1. A raw-syscall `-errno` from mmap was treated as a valid address, which could lead to `MAP_FIXED` mappings at garbage addresses in zygote. Also F7 (failed injection reported as success) and F3 (failed/short ELF reads treated as success).
- **Diff of applied edits:** `work/dev-reports/ptracer-cppcheck/applied.diff` (ptracer/ only). cppcheck: no new findings. gcc aarch64 `-Wall -Wextra`: clean before and after.
- **Not verified:** runtime behaviour on any device, and the arm32/x86 branches with a real compiler.

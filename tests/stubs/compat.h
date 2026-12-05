/* Host compat shim, force-included (-include) when compiling project sources
 * on glibc. Bridges bionic-only spellings; does not change any project logic.
 * Test/compile-check only -- never part of a shipped build. */
#ifndef TEST_HOST_COMPAT_H
#define TEST_HOST_COMPAT_H

#include <limits.h>
#include <linux/limits.h>   /* PATH_MAX: bionic pulls it in transitively */
#include <link.h>
#include <stddef.h>         /* offsetof: bionic gets it transitively */

#ifndef ELF_ST_TYPE         /* bionic <elf.h> macro; glibc only has ELF32/64_ */
  #if defined(__LP64__) || defined(_LP64)
    #define ELF_ST_TYPE(x) ELF64_ST_TYPE(x)
  #else
    #define ELF_ST_TYPE(x) ELF32_ST_TYPE(x)
  #endif
#endif

/* loader/src/ptracer/utils.h defines `static inline sigabbrev_np()` on top of
 * bionic's sys_signame[]. glibc already declares a non-static sigabbrev_np()
 * and has no sys_signame, so the project's definition collides. Rename it out
 * of the way and supply the array so the ptracer TUs can be compiled on a host
 * for syntax/type checking only. Nothing in the tests calls these. */
#ifdef RZ_HOST_PTRACER_SHIM
  #include <signal.h>
  #include <string.h>   /* glibc's own sigabbrev_np decl, seen BEFORE the rename */
  #define sigabbrev_np rz_host_sigabbrev_np
  static const char *const sys_signame[NSIG] = { [0 ... NSIG - 1] = "sig" };
#endif

#endif /* TEST_HOST_COMPAT_H */

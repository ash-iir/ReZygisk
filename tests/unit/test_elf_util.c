/* Unit tests for loader/src/common/elf_util.c against a REAL local .so.
 *
 * Ground truth comes from the system dynamic linker: for each exported symbol
 * we compare ElfImg's result to dlsym()/dladdr(). elf_util parses the mapped
 * file and resolves symbols through .gnu.hash, .hash and a linear .symtab
 * scan; the fixture is built in three hash flavours (gnu/sysv/both) so each
 * path is taken.
 *
 * Links against the REAL elf_util.o. ElfImg_create(path, base) is given the
 * dlopen base, matching how the ptracer uses it (pre-fetched base).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dlfcn.h>
#include <link.h>

#include "test.h"
#include "elf_util.h"

/* Find the load base of an already-dlopen'd object (what the ptracer passes). */
static void *base_of(void *handle, const char *any_sym) {
  void *p = dlsym(handle, any_sym);
  if (!p) return NULL;
  Dl_info info;
  if (dladdr(p, &info) == 0) return NULL;
  return info.dli_fbase;
}

static void run_against(const char *so_path, const char *flavour) {
  printf("    flavour: %s (%s)\n", flavour, so_path);

  void *h = dlopen(so_path, RTLD_NOW | RTLD_LOCAL);
  CHECK(h != NULL);
  if (!h) { fprintf(stderr, "    dlopen failed: %s\n", dlerror()); return; }

  void *base = base_of(h, "rz_exported_add");
  CHECK(base != NULL);

  ElfImg *img = ElfImg_create(so_path, base);
  CHECK(img != NULL);
  if (!img) { dlclose(h); return; }

  /* Exported functions: ElfImg address must equal dlsym. */
  const char *syms[] = { "rz_exported_add", "rz_exported_mul",
                         "rz_uses_hidden", "rz_keep_prefix_alive",
                         "rz_exported_counter", "rz_exported_tag" };
  for (size_t i = 0; i < sizeof(syms) / sizeof(syms[0]); i++) {
    void *truth = dlsym(h, syms[i]);
    ElfW(Addr) got = getSymbAddress(img, syms[i]);
    CHECK(truth != NULL);
    CHECK(got != 0);
    if (truth && got) {
      if ((uintptr_t)truth != (uintptr_t)got)
        fprintf(stderr, "    MISMATCH %s: dlsym=%p elfimg=%p\n", syms[i], truth, (void *)got);
      CHECK_EQ_INT((uintptr_t)got, (uintptr_t)truth);
    }
  }

  /* Exported data actually readable at the resolved address. */
  ElfW(Addr) counter = getSymbAddress(img, "rz_exported_counter");
  if (counter) CHECK_EQ_INT(*(int *)counter, 41);
  ElfW(Addr) tag = getSymbAddress(img, "rz_exported_tag");
  if (tag) CHECK_EQ_STR((const char *)tag, "rezygisk-fixture");

  /* Resolved function is callable and returns the right value. */
  ElfW(Addr) add = getSymbAddress(img, "rz_exported_add");
  if (add) { int (*fn)(int, int) = (int (*)(int, int))add; CHECK_EQ_INT(fn(20, 22), 42); }

  /* Unknown symbol -> 0. */
  CHECK_EQ_INT(getSymbAddress(img, "rz_symbol_that_does_not_exist"), 0);

  /* Hidden symbols are NOT in .dynsym (dlsym can't see them); elf_util must
   * find them via the linear .symtab scan. Verify by calling them. */
  CHECK(dlsym(h, "rz_hidden_helper") == NULL);
  ElfW(Addr) hid = getSymbAddress(img, "rz_hidden_helper");
  CHECK(hid != 0);
  if (hid) { int (*f)(int) = (int (*)(int))hid; CHECK_EQ_INT(f(5), 15); }

  /* Prefix lookup over .symtab (how hook.c locates mangled ART symbols). */
  ElfW(Addr) pfx = getSymbAddressByPrefix(img, "_ZN3art9rz_prefix_target");
  CHECK(pfx != 0);
  if (pfx) { int (*f)(int) = (int (*)(int))pfx; CHECK_EQ_INT(f(7), 7); }
  CHECK_EQ_INT(getSymbAddressByPrefix(img, "_ZN3art_no_such_prefix"), 0);
  CHECK_EQ_INT(getSymbAddressByPrefix(img, ""), 0);   /* empty prefix rejected */

  /* GNU ifunc: getSymbAddress must invoke the resolver and hand back the impl,
   * which equals what the PLT calls (verified by actually calling it). */
  ElfW(Addr) ifn = getSymbAddress(img, "rz_ifunc");
  if (ifn) { int (*f)(void) = (int (*)(void))ifn; CHECK_EQ_INT(f(), 1234); }

  ElfImg_destroy(img);
  dlclose(h);
}

static void test_gnu_hash(void)  { run_against("./libfixture_gnu.so",  "gnu.hash"); }
static void test_sysv_hash(void) { run_against("./libfixture_sysv.so", ".hash");    }
static void test_both_hash(void) { run_against("./libfixture_both.so", "both");     }

/* Stripped (.symtab removed): exported lookup still works via hash tables,
 * hidden symbols become unresolvable and that must be a clean 0, not a crash. */
static void test_stripped(void) {
  void *h = dlopen("./libfixture_stripped.so", RTLD_NOW | RTLD_LOCAL);
  CHECK(h != NULL);
  if (!h) return;
  ElfImg *img = ElfImg_create("./libfixture_stripped.so", base_of(h, "rz_exported_add"));
  CHECK(img != NULL);
  if (img) {
    CHECK_EQ_INT((uintptr_t)getSymbAddress(img, "rz_exported_mul"), (uintptr_t)dlsym(h, "rz_exported_mul"));
    CHECK_EQ_INT(getSymbAddress(img, "rz_hidden_helper"), 0);
    CHECK_EQ_INT(getSymbAddressByPrefix(img, "_ZN3art9rz_prefix"), 0);
    ElfImg_destroy(img);
  }
  dlclose(h);
}

/* Real-world object: the host libc. Compare a few exports to dlsym. */
static void test_host_libc(void) {
  void *h = dlopen("libc.so.6", RTLD_NOW | RTLD_NOLOAD);
  CHECK(h != NULL);
  if (!h) return;
  Dl_info info;
  CHECK(dladdr(dlsym(h, "strlen"), &info) != 0);
  ElfImg *img = ElfImg_create(info.dli_fname, info.dli_fbase);
  CHECK(img != NULL);
  if (img) {
    printf("    libc: %s\n", info.dli_fname);
    const char *syms[] = { "getpid", "fopen", "dl_iterate_phdr", "socketpair" };
    for (size_t i = 0; i < sizeof(syms) / sizeof(syms[0]); i++) {
      ElfW(Addr) got = getSymbAddress(img, syms[i]);
      void *truth = dlsym(h, syms[i]);
      if ((uintptr_t)got != (uintptr_t)truth)
        fprintf(stderr, "    MISMATCH %s: dlsym=%p elfimg=%p\n", syms[i], truth, (void *)got);
      CHECK_EQ_INT((uintptr_t)got, (uintptr_t)truth);
    }
    /* strlen is an IFUNC on x86_64 glibc: resolver path must yield a working fn */
    ElfW(Addr) sl = getSymbAddress(img, "strlen");
    CHECK(sl != 0);
    if (sl) { size_t (*f)(const char *) = (size_t (*)(const char *))sl; CHECK_EQ_INT(f("rezygisk"), 8); }
    ElfImg_destroy(img);
  }
  dlclose(h);
}

/* NULL base: ElfImg_create must locate the base itself via dl_iterate_phdr. */
static void test_auto_base(void) {
  void *h = dlopen("./libfixture_both.so", RTLD_NOW | RTLD_LOCAL);
  CHECK(h != NULL);
  if (!h) return;
  ElfImg *img = ElfImg_create("./libfixture_both.so", NULL);
  CHECK(img != NULL);
  if (img) {
    CHECK_EQ_INT((uintptr_t)getSymbAddress(img, "rz_exported_add"), (uintptr_t)dlsym(h, "rz_exported_add"));
    ElfImg_destroy(img);
  }
  dlclose(h);
}

/* elf_util must not crash on a non-ELF / truncated file. */
static void test_bad_elf(void) {
  FILE *f = fopen("/tmp/rz_not_elf", "w");
  if (f) { fputs("not an elf file at all, just text", f); fclose(f); }
  ElfImg *img = ElfImg_create("/tmp/rz_not_elf", (void *)0x1000);
  CHECK(img == NULL);        /* bad magic -> create returns NULL, no crash */
  remove("/tmp/rz_not_elf");
}

int main(void) {
  RUN(test_gnu_hash);
  RUN(test_sysv_hash);
  RUN(test_both_hash);
  RUN(test_stripped);
  RUN(test_host_libc);
  RUN(test_auto_base);
  RUN(test_bad_elf);
  TEST_END("elf_util");
}

/* Fixture shared object for test_elf_util. Built by the Makefile in several
 * hash-table flavours (gnu / sysv / both) so every lookup path is exercised. */
int rz_exported_counter = 41;
const char rz_exported_tag[] = "rezygisk-fixture";

int rz_exported_add(int a, int b) { return a + b; }
int rz_exported_mul(int a, int b) { return a * b; }

/* Hidden: absent from .dynsym, present in .symtab (unstripped build) only.
 * Only LinearLookup over .symtab can find it. */
__attribute__((visibility("hidden"))) int rz_hidden_helper(int x) { return x * 3; }
int rz_uses_hidden(int x) { return rz_hidden_helper(x) + 1; }

/* Prefix lookup target, mirrors how hook.c finds mangled ART symbols. */
__attribute__((visibility("hidden"))) int _ZN3art9rz_prefix_target_v1Ei(int x) { return x; }
int rz_keep_prefix_alive(int x) { return _ZN3art9rz_prefix_target_v1Ei(x); }

/* GNU indirect function: getSymbAddress must call the resolver. */
static int rz_ifunc_impl(void) { return 1234; }
static void *rz_ifunc_resolver(void) { return (void *)rz_ifunc_impl; }
int rz_ifunc(void) __attribute__((ifunc("rz_ifunc_resolver")));

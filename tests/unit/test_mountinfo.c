/* Unit tests for the parsing/classification logic in zygiskd/src/utils.c:
 *   - parse_mountinfo()  (fed real fixture files)
 *   - free_mounts()
 *   - zd_strndup()       (the project's own static helper)
 *   - stringify_root_impl_name()
 * (umount_root's selection is covered by tests/mock/test_mock_umount.c.)
 *
 * parse_mountinfo builds "/proc/%s/mountinfo", so a pid of "../tmp/rzmnt/X"
 * resolves to "/tmp/rzmnt/X/mountinfo" (/proc/.. is /). The run.sh stages the
 * tests/fixtures/mnt_<name> dirs there, letting the REAL parser read real file content
 * with no source change and no root.
 *
 * These helpers are `static`, so the REAL zygiskd/src/utils.c is #included
 * into this TU (unmodified).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysmacros.h>
#include <sys/types.h>

#include "test.h"
#include "utils.h"

/* The parsing/classification helpers are `static` in the current source, so we
 * compile the translation unit straight into this test. The real functions and
 * their real struct definitions are used; nothing is mirrored or re-declared. */
#include "../../zygiskd/src/utils.c"

/* ---- strndup ------------------------------------------------------------ */
static void test_strndup(void) {
  char *a = zd_strndup("hello world", 5);
  CHECK(a != NULL);
  if (a) { CHECK_EQ_STR(a, "hello"); free(a); }

  char *b = zd_strndup("abc", 0);
  CHECK(b != NULL);
  if (b) { CHECK_EQ_STR(b, ""); free(b); }
}

/* ---- parse_mountinfo: KSU-style fixture --------------------------------- */
static void test_parse_mountinfo_ksu(void) {
  struct mountinfos m = { 0 };
  CHECK(parse_mountinfo("../tmp/rzmnt/ksu", &m));
  CHECK_EQ_INT(m.length, 7);
  if (m.length < 7) { if (m.mounts) free_mounts(&m); return; }

  /* line 0: "22 28 0:21 / /proc ... - proc proc rw" */
  CHECK_EQ_INT(m.mounts[0].id, 22);
  CHECK_EQ_INT(m.mounts[0].parent, 28);
  CHECK_EQ_INT(major(m.mounts[0].device), 0);
  CHECK_EQ_INT(minor(m.mounts[0].device), 21);
  CHECK_EQ_STR(m.mounts[0].root, "/");
  CHECK_EQ_STR(m.mounts[0].target, "/proc");
  CHECK_EQ_STR(m.mounts[0].type, "proc");
  CHECK_EQ_STR(m.mounts[0].source, "proc");
  CHECK_EQ_INT(m.mounts[0].optional.shared, 5);
  CHECK_EQ_INT(m.mounts[0].optional.master, 0);

  /* line 4: the /data/adb/modules bind, which umount_root must catch */
  CHECK_EQ_INT(m.mounts[4].id, 312);
  CHECK_EQ_STR(m.mounts[4].root, "/adb/modules");
  CHECK_EQ_STR(m.mounts[4].target, "/data/adb/modules");
  CHECK_EQ_STR(m.mounts[4].type, "ext4");
  CHECK_EQ_INT(m.mounts[4].optional.shared, 200);

  /* line 5: overlay with master: set and /data/adb in fs options */
  CHECK_EQ_STR(m.mounts[5].type, "overlay");
  CHECK_EQ_STR(m.mounts[5].source, "overlay");
  CHECK_EQ_INT(m.mounts[5].optional.master, 9);
  CHECK_EQ_INT(m.mounts[5].optional.shared, 210);
  CHECK(strstr(m.mounts[5].fs_option, "/data/adb") != NULL);

  /* line 6: source "KSU" — the marker the KSU unmount path keys on.
     This line has NO optional field before the " - " separator. */
  CHECK_EQ_STR(m.mounts[6].source, "KSU");
  CHECK_EQ_STR(m.mounts[6].target, "/system_ext");
  CHECK_EQ_STR(m.mounts[6].type, "overlay");

  free_mounts(&m);
}

/* NOTE: umount_root()'s selection logic is tested against the REAL function
 * in tests/mock/test_mock_umount.c (fopen/umount2 intercepted via --wrap). */

/* ---- robustness: missing file and malformed lines ----------------------- */
static void test_parse_mountinfo_missing(void) {
  struct mountinfos m = { 0 };
  CHECK(!parse_mountinfo("../tmp/rzmnt/does_not_exist", &m));
}

static void test_parse_mountinfo_malformed(void) {
  struct mountinfos m = { 0 };
  bool ok = parse_mountinfo("../tmp/rzmnt/malformed", &m);
  CHECK(ok);
  if (!ok) return;

  /* The current source skips lines whose fixed fields don't parse
   * (`if (parsed < 4) continue;`), so only the 1 valid line is kept.
   * This regression-guards that fix. */
  CHECK_EQ_INT(m.length, 1);

  if (m.mounts) free_mounts(&m);
}

/* Parsing the host's real /proc/self/mountinfo must not crash or leak. */
static void test_parse_mountinfo_self(void) {
  struct mountinfos m = { 0 };
  CHECK(parse_mountinfo("self", &m));
  CHECK(m.length > 0);
  for (size_t i = 0; i < m.length; i++) {
    CHECK(m.mounts[i].root != NULL);
    CHECK(m.mounts[i].target != NULL);
    CHECK(m.mounts[i].type != NULL);
    CHECK(m.mounts[i].source != NULL);
    CHECK(m.mounts[i].fs_option != NULL);
  }
  free_mounts(&m);
}

/* ---- stringify_root_impl_name ------------------------------------------- */
static void test_stringify_root_impl(void) {
  char out[64];
  struct root_impl impl;

  impl = (struct root_impl){ .impl = None, .variant = 0 };
  stringify_root_impl_name(impl, out);
  CHECK_EQ_STR(out, "None");

  impl = (struct root_impl){ .impl = Multiple, .variant = 0 };
  stringify_root_impl_name(impl, out);
  CHECK_EQ_STR(out, "Multiple");

  impl = (struct root_impl){ .impl = KernelSU, .variant = KOfficial };
  stringify_root_impl_name(impl, out);
  CHECK_EQ_STR(out, "KernelSU");

  impl = (struct root_impl){ .impl = KernelSU, .variant = KNext };
  stringify_root_impl_name(impl, out);
  CHECK_EQ_STR(out, "KernelSU Next");

  impl = (struct root_impl){ .impl = APatch, .variant = 0 };
  stringify_root_impl_name(impl, out);
  CHECK_EQ_STR(out, "APatch");

  impl = (struct root_impl){ .impl = Magisk, .variant = 0 };
  stringify_root_impl_name(impl, out);
  CHECK_EQ_STR(out, "Magisk");

  /* every name must fit the buffer callers size with LONGEST_ROOT_IMPL_NAME */
  CHECK(strlen("KernelSU Next") + 1 <= LONGEST_ROOT_IMPL_NAME);
}

int main(void) {
  RUN(test_strndup);
  RUN(test_parse_mountinfo_ksu);
  RUN(test_parse_mountinfo_missing);
  RUN(test_parse_mountinfo_malformed);
  RUN(test_parse_mountinfo_self);
  RUN(test_stringify_root_impl);
  TEST_END("mountinfo/zygiskd-utils");
}

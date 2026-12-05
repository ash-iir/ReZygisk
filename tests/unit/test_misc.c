/* Unit tests for loader/src/common/misc.c
 *   - parse_int: pure integer parser (no syscalls)
 *   - parse_maps / free_maps: parses /proc/<pid>/maps. We drive it against a
 *     fixture by passing a relative "pid" that makes the code's
 *     snprintf("/proc/%s/maps", pid) resolve to our fixture file via a symlink
 *     tree we build at runtime, so NO source change is needed.
 *
 * Links directly against the REAL misc.o (compiled from the unmodified source).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/mman.h>

#include "test.h"
#include "misc.h"

/* ---- parse_int: pure logic ---------------------------------------------- */
static void test_parse_int(void) {
  CHECK_EQ_INT(parse_int("0"), 0);
  CHECK_EQ_INT(parse_int("7"), 7);
  CHECK_EQ_INT(parse_int("12345"), 12345);
  CHECK_EQ_INT(parse_int(""), 0);            /* empty -> loop body never runs */
  CHECK_EQ_INT(parse_int("12a"), -1);        /* trailing junk -> -1 */
  CHECK_EQ_INT(parse_int("-5"), -1);         /* '-' is not a digit -> -1 */
  CHECK_EQ_INT(parse_int(" 5"), -1);         /* leading space rejected */
  /* NOTE: parse_int has no overflow guard ("9999999999" is signed-int UB).
     Used for /proc/self/fd entry names, so values stay small in practice.
     Reported as a finding, deliberately not exercised (UB). */
}

/* ---- parse_maps: against a fixture --------------------------------------
 * misc.c builds "/proc/%s/maps" into a 21-byte buffer sized for a <=10-char
 * pid. Passing pid = "../tmp/rz" (9 chars) yields "/proc/../tmp/rz/maps"
 * == "/tmp/rz/maps" (/proc/.. is /), so the real parser reads our fixture
 * with no source change and no root.
 */
static char g_mapsdir[256];

static int write_fixture_maps(void) {
  snprintf(g_mapsdir, sizeof(g_mapsdir), "/tmp/rz");
  char cmd[512];
  snprintf(cmd, sizeof(cmd), "mkdir -p '%s'", g_mapsdir);
  if (system(cmd) != 0) return -1;
  char path[320];
  snprintf(path, sizeof(path), "%s/maps", g_mapsdir);
  FILE *f = fopen(path, "w");
  if (!f) return -1;
  /* Real-shaped /proc/pid/maps lines */
  fputs("55a1b2c3d000-55a1b2c3e000 r-xp 00001000 fd:00 1234567 /system/bin/app_process64\n", f);
  fputs("7f8800000000-7f8800021000 rw-p 00000000 00:00 0 \n", f);           /* anon, empty path */
  fputs("7f8810000000-7f8810100000 r--p 00000000 fd:03 98765 /apex/com.android.art/lib64/libart.so\n", f);
  fputs("7fffffffe000-7ffffffff000 rwxp 00000000 00:00 0 [stack]\n", f);
  fclose(f);
  return 0;
}

static void cleanup_fixture_maps(void) {
  (void)!system("rm -rf /tmp/rz");
}

static void test_parse_maps(void) {
  if (write_fixture_maps() != 0) { fprintf(stderr, "  (skip: could not write fixture)\n"); return; }

  struct maps_info *mi = parse_maps("../tmp/rz");
  CHECK(mi != NULL);
  if (mi) {
    CHECK_EQ_INT(mi->length, 4);

    /* entry 0: executable code mapping of app_process64 */
    CHECK_EQ_INT(mi->maps[0].start, 0x55a1b2c3d000UL);
    CHECK_EQ_INT(mi->maps[0].end,   0x55a1b2c3e000UL);
    CHECK(mi->maps[0].perms & PROT_READ);
    CHECK(mi->maps[0].perms & PROT_EXEC);
    CHECK(!(mi->maps[0].perms & PROT_WRITE));
    CHECK(mi->maps[0].is_private);          /* 'p' */
    CHECK_EQ_INT(mi->maps[0].offset, 0x1000);
    CHECK_EQ_STR(mi->maps[0].path, "/system/bin/app_process64");

    /* entry 1: anonymous rw mapping, empty path */
    CHECK(mi->maps[1].perms & PROT_READ);
    CHECK(mi->maps[1].perms & PROT_WRITE);
    CHECK(!(mi->maps[1].perms & PROT_EXEC));
    CHECK_EQ_STR(mi->maps[1].path, "");

    /* entry 2: libart */
    CHECK_EQ_STR(mi->maps[2].path, "/apex/com.android.art/lib64/libart.so");

    /* entry 3: [stack], rwx */
    CHECK(mi->maps[3].perms & PROT_EXEC);
    CHECK_EQ_STR(mi->maps[3].path, "[stack]");

    free_maps(mi);
  }

  /* nonexistent pid path -> NULL, and an error is logged */
  g_log_count = 0;
  struct maps_info *bad = parse_maps("../tmp/zq");
  CHECK(bad == NULL);
  CHECK(g_log_count > 0);

  cleanup_fixture_maps();
}

/* Real kernel-produced input: /proc/self/maps of this test binary. */
static void test_parse_maps_self(void) {
  struct maps_info *mi = parse_maps("self");
  CHECK(mi != NULL);
  if (!mi) return;
  CHECK(mi->length > 5);
  int found_exec = 0, found_stack = 0;
  for (size_t i = 0; i < mi->length; i++) {
    CHECK(mi->maps[i].start < mi->maps[i].end);
    CHECK(mi->maps[i].path != NULL);
    if (mi->maps[i].path && strstr(mi->maps[i].path, "test_misc") && (mi->maps[i].perms & PROT_EXEC)) found_exec = 1;
    if (mi->maps[i].path && strcmp(mi->maps[i].path, "[stack]") == 0) found_stack = 1;
  }
  CHECK(found_exec);
  CHECK(found_stack);
  free_maps(mi);
}

int main(void) {
  RUN(test_parse_int);
  RUN(test_parse_maps);
  RUN(test_parse_maps_self);
  TEST_END("misc");
}

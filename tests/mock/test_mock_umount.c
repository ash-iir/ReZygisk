/* MOCK HARNESS for the mount-namespace logic in zygiskd/src/utils.c.
 *
 * umount_root() and save_mns_fd() end in privileged syscalls (umount2, setns,
 * unshare, mount) that need CAP_SYS_ADMIN and a real Android mount namespace.
 * We run the REAL compiled functions and intercept those calls at link time
 * with GNU ld --wrap (see Makefile), so no source is edited:
 *
 *   fopen    -> "/proc/self/mountinfo" is redirected to a fixture file
 *   umount2  -> recorded (target + flags), returns success; nothing unmounted
 *   setns / unshare / mount -> return success without touching the kernel
 *
 * What this proves: which targets umount_root() selects and in what ORDER,
 * per root implementation, and the fork/socket handshake + fd caching in
 * save_mns_fd(). What it does NOT prove: that the kernel actually detaches
 * those mounts, or that the resulting namespace hides root from a detector.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mount.h>

#include "test.h"

/* umount_root / hash_root_mounts are `static`: include the REAL source. */
#include "../../zygiskd/src/utils.c"

/* ---- --wrap interceptors ------------------------------------------------ */
static const char *g_mountinfo_fixture = NULL;

FILE *__real_fopen(const char *path, const char *mode);
FILE *__wrap_fopen(const char *path, const char *mode) {
  if (g_mountinfo_fixture && strcmp(path, "/proc/self/mountinfo") == 0)
    return __real_fopen(g_mountinfo_fixture, mode);
  return __real_fopen(path, mode);
}

#define MAX_UMOUNTS 32
static char g_umounted[MAX_UMOUNTS][256];
static int  g_umount_flags[MAX_UMOUNTS];
static int  g_umount_n = 0;

int __wrap_umount2(const char *target, int flags) {
  if (g_umount_n < MAX_UMOUNTS) {
    snprintf(g_umounted[g_umount_n], sizeof(g_umounted[0]), "%s", target);
    g_umount_flags[g_umount_n] = flags;
    g_umount_n++;
  }
  return 0;
}

int __wrap_setns(int fd, int nstype)          { (void)fd; (void)nstype; return 0; }
int __wrap_unshare(int flags)                 { (void)flags; return 0; }
int __wrap_mount(const char *s, const char *t, const char *f, unsigned long fl, const void *d) {
  (void)s; (void)t; (void)f; (void)fl; (void)d; return 0;
}

static void reset(const char *fixture) {
  g_mountinfo_fixture = fixture;
  g_umount_n = 0;
}

/* ---- umount_root: real function, fixture input -------------------------- */
static void test_umount_root_ksu(void) {
  reset("/tmp/rzmnt/ksu/mountinfo");
  struct root_impl impl = { .impl = KernelSU, .variant = KOfficial };
  CHECK(umount_root(impl));

  /* Selected: /data/adb/modules (target+root), /data/adb/modules/mymod
   * (target + overlay on /data/adb), /system_ext (source KSU).
   * umount_root walks the list BACKWARDS so children go before parents. */
  CHECK_EQ_INT(g_umount_n, 3);
  if (g_umount_n == 3) {
    CHECK_EQ_STR(g_umounted[0], "/system_ext");
    CHECK_EQ_STR(g_umounted[1], "/data/adb/modules/mymod");
    CHECK_EQ_STR(g_umounted[2], "/data/adb/modules");
  }
  for (int i = 0; i < g_umount_n; i++) CHECK_EQ_INT(g_umount_flags[i], MNT_DETACH);

  /* never touches /proc, /dev, /data itself */
  for (int i = 0; i < g_umount_n; i++) {
    CHECK(strcmp(g_umounted[i], "/proc") != 0);
    CHECK(strcmp(g_umounted[i], "/data") != 0);
  }
}

static void test_umount_root_magisk(void) {
  reset("/tmp/rzmnt/magisk/mountinfo");
  struct root_impl impl = { .impl = Magisk, .variant = 0 };
  CHECK(umount_root(impl));

  /* source magisk, source worker, root /adb/magisk — reversed */
  CHECK_EQ_INT(g_umount_n, 3);
  if (g_umount_n == 3) {
    CHECK_EQ_STR(g_umounted[0], "/sbin");
    CHECK_EQ_STR(g_umounted[1], "/debug_ramdisk");
    CHECK_EQ_STR(g_umounted[2], "/system/bin/su");
  }
}

/* "worker" is a Magisk-only marker: under KSU it must be left alone. */
static void test_umount_root_worker_only_for_magisk(void) {
  reset("/tmp/rzmnt/magisk/mountinfo");
  struct root_impl impl = { .impl = KernelSU, .variant = KOfficial };
  CHECK(umount_root(impl));
  for (int i = 0; i < g_umount_n; i++) {
    CHECK(strcmp(g_umounted[i], "/debug_ramdisk") != 0);
    CHECK(strcmp(g_umounted[i], "/system/bin/su") != 0);  /* source "magisk" != "KSU" */
  }
  /* only the /adb/ root bind remains selectable */
  CHECK_EQ_INT(g_umount_n, 1);
  if (g_umount_n == 1) CHECK_EQ_STR(g_umounted[0], "/sbin");
}

static void test_umount_root_clean(void) {
  reset("/tmp/rzmnt/clean/mountinfo");
  struct root_impl impl = { .impl = APatch, .variant = 0 };
  CHECK(umount_root(impl));
  CHECK_EQ_INT(g_umount_n, 0);
}

static void test_umount_root_missing_mountinfo(void) {
  reset("/tmp/rzmnt/does_not_exist/mountinfo");
  struct root_impl impl = { .impl = KernelSU, .variant = KOfficial };
  CHECK(!umount_root(impl));
  CHECK_EQ_INT(g_umount_n, 0);
}

/* ---- save_mns_fd: real fork/socket handshake, syscalls stubbed ---------- */
static void test_save_mns_fd_mounted(void) {
  reset(NULL);
  struct root_impl impl = { .impl = KernelSU, .variant = KOfficial };

  int fd1 = save_mns_fd(getpid(), Mounted, impl);
  CHECK(fd1 >= 0);
  if (fd1 >= 0) {
    /* a real /proc/<child>/ns/mnt handle */
    char link[128] = { 0 }, path[64];
    snprintf(path, sizeof(path), "/proc/self/fd/%d", fd1);
    ssize_t n = readlink(path, link, sizeof(link) - 1);
    CHECK(n > 0);
    CHECK(strncmp(link, "mnt:[", 5) == 0);
  }

  /* second call must hit the cache and return the same descriptor */
  int fd2 = save_mns_fd(getpid(), Mounted, impl);
  CHECK_EQ_INT(fd2, fd1);
}

static void test_save_mns_fd_clean(void) {
  /* child calls umount_root() -> fopen is wrapped, umount2 is wrapped */
  reset("/tmp/rzmnt/ksu/mountinfo");
  struct root_impl impl = { .impl = KernelSU, .variant = KOfficial };

  int fd1 = save_mns_fd(getpid(), Clean, impl);
  CHECK(fd1 >= 0);

  /* Mount table unchanged -> cached fd reused (poll()==0 / same hash). */
  int fd2 = save_mns_fd(getpid(), Clean, impl);
  CHECK_EQ_INT(fd2, fd1);
}

int main(void) {
  RUN(test_umount_root_ksu);
  RUN(test_umount_root_magisk);
  RUN(test_umount_root_worker_only_for_magisk);
  RUN(test_umount_root_clean);
  RUN(test_umount_root_missing_mountinfo);
  RUN(test_save_mns_fd_mounted);
  RUN(test_save_mns_fd_clean);
  TEST_END("mock: umount_root / save_mns_fd");
}

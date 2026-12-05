/* Unit tests for loader/src/common/socket_utils.c over a real AF_UNIX
 * socketpair / pipe. Exercises the write/read loops, the length-prefixed
 * string protocol, the SCM_RIGHTS fd passing, and the typed helpers.
 *
 * Links against the REAL socket_utils.o (unmodified source).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <signal.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>

#include "test.h"
#include "socket_utils.h"

static void mkpair(int sv[2]) {
  if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == -1) { perror("socketpair"); exit(2); }
}

/* ---- write_loop / read_loop round-trip ---------------------------------- */
static void test_loop_roundtrip(void) {
  int sv[2];
  mkpair(sv);

  const char msg[] = "ReZygisk-loop-payload";
  CHECK_EQ_INT(write_loop(sv[0], msg, sizeof(msg)), (ssize_t)sizeof(msg));

  char buf[sizeof(msg)];
  memset(buf, 0, sizeof(buf));
  CHECK_EQ_INT(read_loop(sv[1], buf, sizeof(msg)), (ssize_t)sizeof(msg));
  CHECK_EQ_STR(buf, msg);

  close(sv[0]);
  close(sv[1]);
}

/* A payload larger than the socket buffer forces the loop to iterate. */
static void test_loop_large_payload(void) {
  int sv[2];
  mkpair(sv);

  const size_t N = 1u << 20;   /* 1 MiB, far beyond the default sndbuf */
  unsigned char *out = malloc(N), *in = calloc(1, N);
  CHECK(out && in);
  if (!out || !in) { free(out); free(in); close(sv[0]); close(sv[1]); return; }
  for (size_t i = 0; i < N; i++) out[i] = (unsigned char)(i * 31 + 7);

  pid_t pid = fork();
  if (pid == 0) {                       /* child drains so the parent can't block */
    close(sv[0]);
    ssize_t got = read_loop(sv[1], in, N);
    if (got != (ssize_t)N) _exit(1);
    for (size_t i = 0; i < N; i++) if (in[i] != (unsigned char)(i * 31 + 7)) _exit(2);
    _exit(0);
  }
  close(sv[1]);
  CHECK_EQ_INT(write_loop(sv[0], out, N), (ssize_t)N);
  close(sv[0]);

  int st = 0;
  waitpid(pid, &st, 0);
  CHECK(WIFEXITED(st));
  CHECK_EQ_INT(WEXITSTATUS(st), 0);     /* child saw all N bytes */

  free(out);
  free(in);
}

/* Short read: peer closes early -> read_loop returns the partial count. */
static void test_loop_short_read(void) {
  int sv[2];
  mkpair(sv);

  CHECK_EQ_INT(write_loop(sv[0], "abc", 3), 3);
  close(sv[0]);                          /* EOF after 3 bytes */

  char buf[16] = { 0 };
  ssize_t got = read_loop(sv[1], buf, 10);   /* ask for more than exists */
  CHECK_EQ_INT(got, 3);                      /* ret==0 path returns read_bytes */
  CHECK_EQ_INT(memcmp(buf, "abc", 3), 0);

  close(sv[1]);
}

/* write_loop onto a closed peer -> -1 (EPIPE), and it logs. */
static void test_write_closed_peer(void) {
  int sv[2];
  mkpair(sv);
  close(sv[1]);
  signal(SIGPIPE, SIG_IGN);              /* get EPIPE instead of dying */
  g_log_count = 0;
  ssize_t r = write_loop(sv[0], "xyz", 3);
  CHECK_EQ_INT(r, -1);
  CHECK(g_log_count > 0);
  close(sv[0]);
}

/* ---- read_loop_offset against a regular file (pread path) --------------- */
static void test_read_loop_offset(void) {
  char tmpl[] = "/tmp/rezy_off_XXXXXX";
  int fd = mkstemp(tmpl);
  CHECK(fd >= 0);
  if (fd < 0) return;

  const char data[] = "0123456789ABCDEF";
  CHECK_EQ_INT(write(fd, data, 16), 16);

  char buf[8] = { 0 };
  /* offset 8 -> "89ABCDEF" */
  CHECK_EQ_INT(read_loop_offset(fd, buf, 8, 8), 8);
  CHECK_EQ_INT(memcmp(buf, "89ABCDEF", 8), 0);

  /* offset 0 takes the read() branch, which uses the file position (at EOF) */
  memset(buf, 0, sizeof(buf));
  lseek(fd, 0, SEEK_SET);
  CHECK_EQ_INT(read_loop_offset(fd, buf, 8, 0), 8);
  CHECK_EQ_INT(memcmp(buf, "01234567", 8), 0);

  close(fd);
  unlink(tmpl);
}

/* ---- length-prefixed strings -------------------------------------------- */
static void test_string_roundtrip(void) {
  int sv[2];
  mkpair(sv);

  const char *s = "com.android.settings";
  CHECK_EQ_INT(write_string(sv[0], s), (ssize_t)strlen(s));
  char *got = read_string(sv[1]);
  CHECK(got != NULL);
  if (got) { CHECK_EQ_STR(got, s); free(got); }

  /* empty string: writes an 8-byte length of 0, then nothing */
  CHECK_EQ_INT(write_string(sv[0], ""), 0);
  char *empty = read_string(sv[1]);
  CHECK(empty != NULL);
  if (empty) { CHECK_EQ_STR(empty, ""); free(empty); }

  /* a long string crossing one read */
  size_t big = 100000;
  char *bigstr = malloc(big + 1);
  memset(bigstr, 'A', big);
  bigstr[big] = '\0';

  pid_t pid = fork();
  if (pid == 0) {
    close(sv[1]);
    write_string(sv[0], bigstr);
    _exit(0);
  }
  close(sv[0]);
  char *bigback = read_string(sv[1]);
  CHECK(bigback != NULL);
  if (bigback) { CHECK_EQ_INT(strlen(bigback), big); free(bigback); }
  waitpid(pid, NULL, 0);

  free(bigstr);
  close(sv[1]);
}

/* read_string on a truncated stream must fail cleanly, not hand back junk. */
static void test_string_truncated(void) {
  int sv[2];
  mkpair(sv);

  size_t claimed = 64;
  CHECK_EQ_INT(write_loop(sv[0], &claimed, sizeof(size_t)), (ssize_t)sizeof(size_t));
  CHECK_EQ_INT(write_loop(sv[0], "short", 5), 5);
  close(sv[0]);                      /* promised 64, delivered 5 */

  g_log_count = 0;
  char *got = read_string(sv[1]);
  CHECK(got == NULL);                /* must detect the shortfall */
  CHECK(g_log_count > 0);

  close(sv[1]);
}

/* ---- typed scalar helpers ------------------------------------------------ */
static void test_typed_helpers(void) {
  int sv[2];
  mkpair(sv);

  uint8_t u8 = 0xA5, r8 = 0;
  CHECK_EQ_INT(write_uint8_t(sv[0], u8), (ssize_t)sizeof(uint8_t));
  CHECK_EQ_INT(read_uint8_t(sv[1], &r8), (ssize_t)sizeof(uint8_t));
  CHECK_EQ_INT(r8, 0xA5);

  uint32_t u32 = 0xDEADBEEFu, r32 = 0;
  CHECK_EQ_INT(write_uint32_t(sv[0], u32), (ssize_t)sizeof(uint32_t));
  CHECK_EQ_INT(read_uint32_t(sv[1], &r32), (ssize_t)sizeof(uint32_t));
  CHECK_EQ_INT(r32, 0xDEADBEEFu);

  size_t usz = (size_t)1234567890, rsz = 0;
  CHECK_EQ_INT(write_size_t(sv[0], usz), (ssize_t)sizeof(size_t));
  CHECK_EQ_INT(read_size_t(sv[1], &rsz), (ssize_t)sizeof(size_t));
  CHECK_EQ_INT(rsz, 1234567890);

  close(sv[0]);
  close(sv[1]);
}

/* ---- SCM_RIGHTS fd passing ---------------------------------------------- */
static void test_fd_passing(void) {
  int sv[2];
  mkpair(sv);

  char tmpl[] = "/tmp/rezy_fd_XXXXXX";
  int fd = mkstemp(tmpl);
  CHECK(fd >= 0);
  if (fd < 0) { close(sv[0]); close(sv[1]); return; }
  CHECK_EQ_INT(write(fd, "MARKER42", 8), 8);

  CHECK(write_fd(sv[0], fd) > 0);
  int rfd = read_fd(sv[1]);
  CHECK(rfd >= 0);
  if (rfd >= 0) {
    /* the received descriptor must refer to the same file */
    char buf[8] = { 0 };
    CHECK_EQ_INT(pread(rfd, buf, 8, 0), 8);
    CHECK_EQ_INT(memcmp(buf, "MARKER42", 8), 0);

    struct stat a, b;
    CHECK_EQ_INT(fstat(fd, &a), 0);
    CHECK_EQ_INT(fstat(rfd, &b), 0);
    CHECK_EQ_INT(a.st_ino, b.st_ino);
    CHECK_EQ_INT(a.st_dev, b.st_dev);
    close(rfd);
  }

  close(fd);
  unlink(tmpl);
  close(sv[0]);
  close(sv[1]);
}

/* read_fd when the peer sent plain data and no ancillary fd -> -1 */
static void test_read_fd_no_ancillary(void) {
  int sv[2];
  mkpair(sv);

  CHECK_EQ_INT(write_loop(sv[0], "\x01\x02\x03\x04", 4), 4);
  g_log_count = 0;
  int rfd = read_fd(sv[1]);
  CHECK_EQ_INT(rfd, -1);
  CHECK(g_log_count > 0);

  close(sv[0]);
  close(sv[1]);
}

int main(void) {
  RUN(test_loop_roundtrip);
  RUN(test_loop_large_payload);
  RUN(test_loop_short_read);
  RUN(test_write_closed_peer);
  RUN(test_read_loop_offset);
  RUN(test_string_roundtrip);
  RUN(test_string_truncated);
  RUN(test_typed_helpers);
  RUN(test_fd_passing);
  RUN(test_read_fd_no_ancillary);
  TEST_END("socket_utils");
}

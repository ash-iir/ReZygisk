#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

#include <unistd.h>
#include <sys/socket.h>

#include "logging.h"

#include "socket_utils.h"

/* TODO: Perhaps merge the write and read functions?
           Their signature and a single function changes. */
ssize_t write_loop(int fd, const void *buf, size_t count) {
  size_t written = 0;
  while (written < count) {
    ssize_t ret = TEMP_FAILURE_RETRY(write(fd, (const char *)buf + written, count - written));
    if (ret == -1) {
      if (errno == EAGAIN) {
        LOGW("Got EAGAIN while writing to fd %d, retrying...\n", fd);

        /* INFO: Sleep for 1ms*/
        usleep(1000);

        continue;
      }

      PLOGE("write");

      return -1;
    }

    if (ret == 0) return (ssize_t)written;

    written += (size_t)ret;
  }

  return (ssize_t)written;
}

/* FIX(injector-audit): the old read_loop_offset() silently fell back to read()
     when offset == 0, i.e. it read from the fd's *current position* instead of
     offset 0 (ptracer/remote_csoloader.c reads the ELF header with offset 0).
     read_loop_offset() now always uses pread(); read_loop() keeps using read()
     so it still works on sockets/pipes (pread() fails there with ESPIPE). */
static ssize_t read_loop_impl(int fd, void *buf, size_t count, off_t offset, bool positional) {
  size_t read_bytes = 0;
  while (read_bytes < count) {
    ssize_t ret;
    if (!positional) ret = TEMP_FAILURE_RETRY(read(fd, (char *)buf + read_bytes, count - read_bytes));
    else ret = TEMP_FAILURE_RETRY(pread(fd, (char *)buf + read_bytes, count - read_bytes, offset + (off_t)read_bytes));
    if (ret == -1) {
      if (errno == EAGAIN) {
        LOGW("Got EAGAIN while reading from fd %d, retrying...\n", fd);

        /* INFO: Sleep for 1ms*/
        usleep(1000);

        continue;
      }

      PLOGE("read");

      return -1;
    }

    if (ret == 0) return (ssize_t)read_bytes;

    read_bytes += (size_t)ret;
  }

  return (ssize_t)read_bytes;
}

ssize_t read_loop_offset(int fd, void *buf, size_t count, off_t offset) {
  return read_loop_impl(fd, buf, count, offset, true);
}

ssize_t read_loop(int fd, void *buf, size_t count) {
  return read_loop_impl(fd, buf, count, 0, false);
}

ssize_t write_fd(int fd, int sendfd) {
  char cmsgbuf[CMSG_SPACE(sizeof(int))];
  char buf[1] = { 0 };

  struct iovec iov = {
    .iov_base = buf,
    .iov_len = 1
  };

  struct msghdr msg = {
    .msg_iov = &iov,
    .msg_iovlen = 1,
    .msg_control = cmsgbuf,
    .msg_controllen = sizeof(cmsgbuf)
  };

  struct cmsghdr *cmsg = CMSG_FIRSTHDR(&msg);
  cmsg->cmsg_len = CMSG_LEN(sizeof(int));
  cmsg->cmsg_level = SOL_SOCKET;
  cmsg->cmsg_type = SCM_RIGHTS;

  memcpy(CMSG_DATA(cmsg), &sendfd, sizeof(int));

  /* FIX(injector-audit): retry on EINTR like every other socket call here. */
  ssize_t ret = TEMP_FAILURE_RETRY(sendmsg(fd, &msg, 0));
  if (ret == -1) {
    PLOGE("sendmsg");

    return -1;
  }

  return ret;
}

/* TODO: Standardize how to log errors */
int read_fd(int fd) {
  char cmsgbuf[CMSG_SPACE(sizeof(int))];

  int cnt = 1;
  struct iovec iov = {
    .iov_base = &cnt,
    .iov_len = sizeof(cnt)
  };

  struct msghdr msg = {
    .msg_iov = &iov,
    .msg_iovlen = 1,
    .msg_control = cmsgbuf,
    .msg_controllen = sizeof(cmsgbuf)
  };

  ssize_t ret = TEMP_FAILURE_RETRY(recvmsg(fd, &msg, MSG_WAITALL));
  if (ret == -1) {
    PLOGE("recvmsg");

    return -1;
  }

  struct cmsghdr *cmsg;
  int sendfd = -1;

  for (cmsg = CMSG_FIRSTHDR(&msg); cmsg != NULL; cmsg = CMSG_NXTHDR(&msg, cmsg)) {
    if (cmsg->cmsg_level != SOL_SOCKET || cmsg->cmsg_type != SCM_RIGHTS || cmsg->cmsg_len < CMSG_LEN(sizeof(int))) continue;

    memcpy(&sendfd, CMSG_DATA(cmsg), sizeof(int));

    break;
  }

  if (sendfd == -1) {
    LOGE("Failed to receive fd in read_fd: No valid fd found in control message");

    return -1;
  }

  return sendfd;
}

ssize_t write_string(int fd, const char *str) {
  /* FIX(injector-audit): strlen(NULL) would crash the caller (e.g. a NULL nice_name). */
  if (!str) {
    LOGE("write_string called with NULL string");

    return -1;
  }

  size_t str_len = strlen(str);
  ssize_t write_bytes = write_loop(fd, &str_len, sizeof(size_t));
  if (write_bytes != (ssize_t)sizeof(size_t)) {
    LOGE("Failed to write string length: Not all bytes were written (%zd != %zu).\n", write_bytes, sizeof(size_t));

    return -1;
  }

  write_bytes = write_loop(fd, str, str_len);
  if (write_bytes != (ssize_t)str_len) {
    LOGE("Failed to write string: Promised bytes doesn't exist (%zd != %zu).\n", write_bytes, str_len);

    return -1;
  }

  return write_bytes;
}

char *read_string(int fd) {
  size_t str_len = 0;
  ssize_t read_bytes = read_loop(fd, &str_len, sizeof(size_t));
  if (read_bytes != (ssize_t)sizeof(size_t)) {
    LOGE("Failed to read string length: Not all bytes were read (%zd != %zu).\n", read_bytes, sizeof(size_t));

    return NULL;
  }

  /* FIX(injector-audit): str_len comes from the peer; str_len + 1 must not wrap to 0,
       or malloc(0) would be followed by an unbounded read_loop() into it. */
  if (str_len == SIZE_MAX) {
    LOGE("Failed to read string: invalid length %zu", str_len);

    return NULL;
  }

  char *buf = malloc(str_len + 1);
  if (buf == NULL) {
    PLOGE("allocate memory for string");

    return NULL;
  }

  read_bytes = read_loop(fd, buf, str_len);
  if (read_bytes != (ssize_t)str_len) {
    LOGE("Failed to read string: Promised bytes doesn't exist (%zd != %zu).\n", read_bytes, str_len);

    free(buf);

    return NULL;
  }

  buf[str_len] = '\0';

  return buf;
}

/* FIX(injector-audit): a short read/write (peer closed mid-value) used to be
     returned as a positive byte count, which callers checking only for -1
     (daemon.c safe_read/safe_write) treated as success, leaving the value
     partially or wholly unset. Fixed-size values are now all-or-nothing. */
#define write_func(type)                                     \
  ssize_t write_## type(int fd, type val) {                  \
    ssize_t ret = write_loop(fd, &val, sizeof(type));        \
    return ret == (ssize_t)sizeof(type) ? ret : -1;          \
  }

#define read_func(type)                                      \
  ssize_t read_## type(int fd, type *val) {                  \
    ssize_t ret = read_loop(fd, val, sizeof(type));          \
    return ret == (ssize_t)sizeof(type) ? ret : -1;          \
  }

write_func(uint8_t)
read_func(uint8_t)

write_func(uint32_t)
read_func(uint32_t)

write_func(size_t)
read_func(size_t)

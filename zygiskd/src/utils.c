#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <inttypes.h>

#include <fcntl.h>
#include <poll.h>
#include <sys/mount.h>
#include <sys/socket.h>
#include <sys/sysmacros.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <sys/xattr.h>

#include <linux/limits.h>
#include <sched.h>
#include <unistd.h>

#include "root_impl/common.h"
#include "root_impl/kernelsu.h"

#include "utils.h"

bool switch_mount_namespace(pid_t pid) {
  char path[PATH_MAX];
  snprintf(path, sizeof(path), "/proc/%d/ns/mnt", pid);

  int nsfd = open(path, O_RDONLY | O_CLOEXEC);
  if (nsfd == -1) {
    LOGE("Failed to open nsfd: %s", strerror(errno));

    return false;
  }

  if (setns(nsfd, CLONE_NEWNS) == -1) {
    LOGE("Failed to setns: %s", strerror(errno));

    close(nsfd);

    return false;
  }

  close(nsfd);

  return true;
}

int __system_property_get(const char *, char *);

void get_property(const char *restrict name, char *restrict output) {
  __system_property_get(name, output);
}

void set_socket_create_context(const char *restrict context) {
  FILE *sockcreate = fopen("/proc/thread-self/attr/sockcreate", "w");
  if (sockcreate == NULL) {
    LOGE("Failed to open sockcreate with %d: %s. Retrying with tid.", errno, strerror(errno));

    goto fail;
  }

  if (fwrite(context, 1, strlen(context), sockcreate) != strlen(context)) {
    LOGE("Failed to write to sockcreate with %d: %s. Retrying with tid.", errno, strerror(errno));

    fclose(sockcreate);

    goto fail;
  }

  fclose(sockcreate);

  return;

  fail:
    ;
    char path[PATH_MAX];
    snprintf(path, PATH_MAX, "/proc/self/task/%d/attr/sockcreate", gettid());

    sockcreate = fopen(path, "w");
    if (sockcreate == NULL) {
      LOGE("Failed to open tid sockcreate with %d: %s", errno, strerror(errno));

      return;
    }

    if (fwrite(context, 1, strlen(context), sockcreate) != strlen(context)) {
      LOGE("Failed to write to tid sockcreate with %d: %s", errno, strerror(errno));

      /* FIX: FILE* was leaked on this path */
      fclose(sockcreate);

      return;
    }

    fclose(sockcreate);
}

static bool get_current_attr(char *restrict output, size_t size) {
  FILE *current = fopen("/proc/self/attr/current", "r");
  if (current == NULL) {
    LOGE("fopen: %s", strerror(errno));

    return false;
  }

  /* FIX: read at most size - 1 so output[ret] = '\0' below stays in bounds */
  size_t ret = fread(output, 1, size - 1, current);
  if (ferror(current)) {
    LOGE("fread: %s", strerror(errno));

    fclose(current);

    return false;
  }

  output[ret] = '\0';

  fclose(current);

  return true;
}

void unix_datagram_sendto(const char *restrict path, const void *restrict buf, size_t len) {
  char current_attr[PATH_MAX];
  if (!get_current_attr(current_attr, sizeof(current_attr))) {
    LOGE("Failed to get current attribute");

    return;
  }

  set_socket_create_context(current_attr);

  struct sockaddr_un addr = {
    .sun_family = AF_UNIX
  };
  strncpy(addr.sun_path, path, sizeof(addr.sun_path) - 1);

  int socket_fd = socket(AF_UNIX, SOCK_DGRAM, 0);
  if (socket_fd == -1) {
    LOGE("socket: %s", strerror(errno));

    set_socket_create_context("u:r:zygote:s0");

    return;
  }

  if (connect(socket_fd, (struct sockaddr *)&addr, sizeof(addr)) == -1) {
    LOGE("connect: %s", strerror(errno));

    close(socket_fd);

    set_socket_create_context("u:r:zygote:s0");

    return;
  }

  if (sendto(socket_fd, buf, len, 0, (struct sockaddr *)&addr, sizeof(addr)) == -1) {
    LOGE("sendto: %s", strerror(errno));

    close(socket_fd);

    set_socket_create_context("u:r:zygote:s0");

    return;
  }

  set_socket_create_context("u:r:zygote:s0");

  close(socket_fd);
}

/* FIX: static, only used in this TU (cppcheck staticFunction) */
static int chcon(const char *restrict path, const char *context) {
  return lsetxattr(path, "security.selinux", context, strlen(context) + 1, 0);
}

int unix_listener_from_path(const char *restrict path) {
  if (remove(path) == -1 && errno != ENOENT) {
    LOGE("remove: %s", strerror(errno));

    return -1;
  }

  /* FIX: SOCK_CLOEXEC so the listener is not inherited by exec'd companions / magisk / apd */
  int socket_fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (socket_fd == -1) {
    LOGE("socket: %s", strerror(errno));

    return -1;
  }

  struct sockaddr_un addr = {
    .sun_family = AF_UNIX
  };
  strncpy(addr.sun_path, path, sizeof(addr.sun_path) - 1);

  if (bind(socket_fd, (struct sockaddr *)&addr, sizeof(struct sockaddr_un)) == -1) {
    LOGE("bind: %s", strerror(errno));

    close(socket_fd);

    return -1;
  }

  if (listen(socket_fd, 2) == -1) {
    LOGE("listen: %s", strerror(errno));

    close(socket_fd);

    return -1;
  }

  if (chcon(path, "u:object_r:zygisk_file:s0") == -1)
    LOGW("chcon (non-fatal): %s", strerror(errno));

  return socket_fd;
}

ssize_t write_fd(int fd, int sendfd) {
  char cmsgbuf[CMSG_SPACE(sizeof(int))];
  char buf[1] = { 0 };

  struct iovec iov = {
    .iov_base = buf,
    .iov_len = sizeof(buf)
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

  ssize_t ret = sendmsg(fd, &msg, 0);
  if (ret == -1) {
    LOGE("sendmsg: %s", strerror(errno));

    return -1;
  }

  return ret;
}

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

  ssize_t ret = recvmsg(fd, &msg, MSG_WAITALL);
  if (ret == -1) {
    LOGE("recvmsg: %s", strerror(errno));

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
    LOGE("Failed to receive fd: No valid fd found in ancillary data.");

    return -1;
  }

  return sendfd;
}

#define write_func(type)                    \
  ssize_t write_## type(int fd, type val) { \
    return write(fd, &val, sizeof(type));   \
  }

#define read_func(type)                     \
  ssize_t read_## type(int fd, type *val) { \
    return read(fd, val, sizeof(type));     \
  }

write_func(size_t)
read_func(size_t)

write_func(uint32_t)
read_func(uint32_t)

write_func(uint8_t)
read_func(uint8_t)

ssize_t write_string(int fd, const char *restrict str) {
  size_t str_len = strlen(str);
  ssize_t written_bytes = write(fd, &str_len, sizeof(size_t));
  if (written_bytes != sizeof(size_t)) {
    LOGE("Failed to write string length: Not all bytes were written (%zd != %zu).", written_bytes, sizeof(size_t));

    return -1;
  }

  written_bytes = write(fd, str, str_len);
  if ((size_t)written_bytes != str_len) {
    LOGE("Failed to write string: Not all bytes were written.");

    return -1;
  }

  return written_bytes;
}

ssize_t read_string(int fd, char *restrict buf, size_t buf_size) {
  size_t str_len = 0;
  ssize_t read_bytes = read(fd, &str_len, sizeof(size_t));
  if (read_bytes != (ssize_t)sizeof(size_t)) {
    LOGE("Failed to read string length: Not all bytes were read (%zd != %zu).", read_bytes, sizeof(size_t));

    return -1;
  }

  if (buf_size == 0 || str_len > buf_size - 1) {
    LOGE("Failed to read string: Buffer is too small (%zu > %zu - 1).", str_len, buf_size);

    return -1;
  }

  read_bytes = read(fd, buf, str_len);
  if (read_bytes != (ssize_t)str_len) {
    LOGE("Failed to read string: Promised bytes doesn't exist (%zd != %zu).", read_bytes, str_len);

    return -1;
  }

  /* FIX: always terminate; a zero-length string previously left buf uninitialized */
  buf[str_len] = '\0';

  return read_bytes;
}

/* INFO: Cannot use restrict here as execv does not have restrict */
bool exec_command(char *restrict buf, size_t len, const char *restrict file, const char *const argv[]) {
  int link[2];
  pid_t pid;

  if (pipe(link) == -1) {
    LOGE("pipe: %s", strerror(errno));

    return false;
  }

  if ((pid = fork()) == -1) {
    LOGE("fork: %s", strerror(errno));

    close(link[0]);
    close(link[1]);

    return false;
  }

  if (pid == 0) {
    dup2(link[1], STDOUT_FILENO);
    close(link[0]);
    close(link[1]);

    /* NOTE: Sonarlint complains about a const qualifier drop here (c:S859),
               but this cast is deliberate and unavoidable.
    */
    execv(file, (char *const *)argv);

    LOGE("execv failed: %s", strerror(errno));
    _exit(1);
  } else {
    close(link[1]);

    ssize_t nbytes = read(link[0], buf, len);
    if (nbytes > 0) buf[nbytes - 1] = '\0';
    /* INFO: If something went wrong, at least we must ensure it is NULL-terminated */
    else buf[0] = '\0';

    /* FIX: reap only our own child, not an arbitrary one */
    waitpid(pid, NULL, 0);

    close(link[0]);
  }

  return true;
}

bool check_unix_socket(int fd, bool block) {
  struct pollfd pfd = {
    .fd = fd,
    .events = POLLIN,
    .revents = 0
  };

  int timeout = block ? -1 : 0;
  if (poll(&pfd, 1, timeout) == -1) {
    LOGE("poll: %s", strerror(errno));

    return false;
  }

  /* FIX: clarifyCalculation; same semantics: healthy iff no event other than POLLIN */
  return (pfd.revents & ~POLLIN) == 0;
}

/* INFO: Cannot use restrict here as execv does not have restrict */
int non_blocking_execv(const char *restrict file, char *const argv[]) {
  int link[2];
  pid_t pid;

  if (pipe(link) == -1) {
    LOGE("pipe: %s", strerror(errno));

    return -1;
  }

  if ((pid = fork()) == -1) {
    LOGE("fork: %s", strerror(errno));

    close(link[0]);
    close(link[1]);

    return -1;
  }

  if (pid == 0) {
    dup2(link[1], STDOUT_FILENO);
    close(link[0]);
    close(link[1]);

    execv(file, argv);

    _exit(1);
  } else {
    close(link[1]);

    return link[0];
  }

  return -1;
}

void stringify_root_impl_name(struct root_impl impl, char *restrict output) {
  switch (impl.impl) {
    case None: {
      strcpy(output, "None");

      break;
    }
    case Multiple: {
      strcpy(output, "Multiple");

      break;
    }
    case KernelSU: {
      if (impl.variant == KOfficial) strcpy(output, "KernelSU");
      else strcpy(output, "KernelSU Next");

      break;
    }
    case APatch: {
      strcpy(output, "APatch");

      break;
    }
    case Magisk: {
      strcpy(output, "Magisk");

      break;
    }
  }
}

struct mountinfo {
  unsigned int id;
  unsigned int parent;
  dev_t device;
  char *root;
  char *target;
  char *vfs_option;
  struct {
      unsigned int shared;
      unsigned int master;
      unsigned int propagate_from;
  } optional;
  char *type;
  char *source;
  char *fs_option;
};

struct mountinfos {
  struct mountinfo *mounts;
  size_t length;
};

/* FIX: static + renamed; a global strndup interposed libc's symbol (cppcheck staticFunction) */
static char *zd_strndup(const char *restrict str, size_t length) {
  char *restrict copy = malloc(length + 1);
  if (copy == NULL) return NULL;

  memcpy(copy, str, length);
  copy[length] = '\0';

  return copy;
}

static void free_mounts(struct mountinfos *restrict mounts) {
  for (size_t i = 0; i < mounts->length; i++) {
    free(mounts->mounts[i].root);
    free(mounts->mounts[i].target);
    free(mounts->mounts[i].vfs_option);
    free(mounts->mounts[i].type);
    free(mounts->mounts[i].source);
    free(mounts->mounts[i].fs_option);
  }

  free(mounts->mounts);
}

/* mountinfo escapes spaces, tabs, newlines and backslashes in path fields as
   \040, \011, \012 and \134. Without decoding them, prefix comparisons fail and
   umount2() is handed a path that does not exist, so those mounts leaked. */
static char *unescape_mountinfo_field(const char *restrict s, size_t len) {
  char *out = malloc(len + 1);
  if (out == NULL) return NULL;

  size_t o = 0;
  for (size_t i = 0; i < len; i++) {
    if (s[i] == '\\' && i + 3 < len &&
        s[i + 1] >= '0' && s[i + 1] <= '7' &&
        s[i + 2] >= '0' && s[i + 2] <= '7' &&
        s[i + 3] >= '0' && s[i + 3] <= '7') {
      out[o++] = (char)(((s[i + 1] - '0') << 6) |
                        ((s[i + 2] - '0') << 3) |
                        (s[i + 3] - '0'));
      i += 3;
    } else {
      out[o++] = s[i];
    }
  }

  out[o] = '\0';

  return out;
}

static bool parse_mountinfo(const char *restrict pid, struct mountinfos *restrict mounts) {
  char path[PATH_MAX];
  snprintf(path, PATH_MAX, "/proc/%s/mountinfo", pid);

  FILE *mountinfo = fopen(path, "r");
  if (mountinfo == NULL) {
    LOGE("fopen: %s", strerror(errno));

    return false;
  }

  char line[PATH_MAX];
  size_t i = 0;

  mounts->mounts = NULL;
  mounts->length = 0;

  while (fgets(line, sizeof(line), mountinfo) != NULL) {
    int root_start = 0, root_end = 0;
    int target_start = 0, target_end = 0;
    int vfs_option_start = 0, vfs_option_end = 0;
    int type_start = 0, type_end = 0;
    int source_start = 0, source_end = 0;
    int fs_option_start = 0, fs_option_end = 0;
    int optional_start = 0, optional_end = 0;
    /* FIX: initialized; on a failed parse they were read uninitialized */
    unsigned int id = 0, parent = 0, maj = 0, min = 0;

    /* FIX: a line longer than the buffer (e.g. overlay with many lowerdirs) was
            split by fgets and its tail parsed as a bogus mount; drain the tail. */
    size_t line_len = strlen(line);
    if (line_len == sizeof(line) - 1 && line[line_len - 1] != '\n') {
      int ch;
      while ((ch = fgetc(mountinfo)) != '\n' && ch != EOF) {}
    }

    int parsed = sscanf(line,
      "%u "           /* INFO: id */
      "%u "           /* INFO: parent id */
      "%u:%u "        /* INFO: maj:min */
      "%n%*s%n "      /* INFO: mountroot */
      "%n%*s%n "      /* INFO:target */
      "%n%*s%n"       /* INFO: vfs options (fs-independent) */
      "%n%*[^-]%n - " /* INFO: optional fields */
      "%n%*s%n "      /* INFO: FS type */
      "%n%*s%n "      /* INFO: source */
      "%n%*s%n",      /* INFO: fs options (fs specific) */
      &id, &parent, &maj, &min, &root_start, &root_end, &target_start,
      &target_end, &vfs_option_start, &vfs_option_end,
      &optional_start, &optional_end, &type_start, &type_end,
      &source_start, &source_end, &fs_option_start, &fs_option_end);

    /* FIX: skip lines whose fixed fields did not parse */
    if (parsed < 4) {
      LOGW("Skipping unparsable mountinfo line");

      continue;
    }

    struct mountinfo *tmp_mounts = (struct mountinfo *)realloc(mounts->mounts, (i + 1) * sizeof(struct mountinfo));
    if (!tmp_mounts) {
      LOGE("Failed to allocate memory for mounts->mounts");

      goto cleanup_mount_allocs;
    }
    mounts->mounts = tmp_mounts;

    unsigned int shared = 0;
    unsigned int master = 0;
    unsigned int propagate_from = 0;
    if (strstr(line + optional_start, "shared:")) {
      shared = (unsigned int)atoi(strstr(line + optional_start, "shared:") + 7);
    }

    if (strstr(line + optional_start, "master:")) {
      master = (unsigned int)atoi(strstr(line + optional_start, "master:") + 7);
    }

    if (strstr(line + optional_start, "propagate_from:")) {
      propagate_from = (unsigned int)atoi(strstr(line + optional_start, "propagate_from:") + 15);
    }

    mounts->mounts[i].id = id;
    mounts->mounts[i].parent = parent;
    mounts->mounts[i].device = (dev_t)(makedev(maj, min));
    mounts->mounts[i].root = unescape_mountinfo_field(line + root_start, (size_t)(root_end - root_start));
    if (mounts->mounts[i].root == NULL) {
      LOGE("Failed to allocate memory for root");

      goto cleanup_mount_allocs;
    }
    mounts->mounts[i].target = unescape_mountinfo_field(line + target_start, (size_t)(target_end - target_start));
    if (mounts->mounts[i].target == NULL) {
      LOGE("Failed to allocate memory for target");

      goto cleanup_root;
    }
    mounts->mounts[i].vfs_option = zd_strndup(line + vfs_option_start, (size_t)(vfs_option_end - vfs_option_start));
    if (mounts->mounts[i].vfs_option == NULL) {
      LOGE("Failed to allocate memory for vfs_option");

      goto cleanup_target;
    }
    mounts->mounts[i].optional.shared = shared;
    mounts->mounts[i].optional.master = master;
    mounts->mounts[i].optional.propagate_from = propagate_from;
    mounts->mounts[i].type = zd_strndup(line + type_start, (size_t)(type_end - type_start));
    if (mounts->mounts[i].type == NULL) {
      LOGE("Failed to allocate memory for type");

      goto cleanup_vfs_option;
    }
    mounts->mounts[i].source = unescape_mountinfo_field(line + source_start, (size_t)(source_end - source_start));
    if (mounts->mounts[i].source == NULL) {
      LOGE("Failed to allocate memory for source");

      goto cleanup_type;
    }
    mounts->mounts[i].fs_option = unescape_mountinfo_field(line + fs_option_start, (size_t)(fs_option_end - fs_option_start));
    if (mounts->mounts[i].fs_option == NULL) {
      LOGE("Failed to allocate memory for fs_option");

      goto cleanup_source;
    }

    i++;

    continue;

    cleanup_source:
      free(mounts->mounts[i].source);
    cleanup_type:
      free(mounts->mounts[i].type);
    cleanup_vfs_option:
      free(mounts->mounts[i].vfs_option);
    cleanup_target:
      free(mounts->mounts[i].target);
    cleanup_root:
      free(mounts->mounts[i].root);
    cleanup_mount_allocs:
      fclose(mountinfo);

      mounts->length = i;
      free_mounts(mounts);

      return false;
  }

  fclose(mountinfo);

  mounts->length = i;

  return true;
}

static bool umount_root(struct root_impl impl) {
  /* INFO: We are already in the target pid mount namespace, so actually,
             when we use self here, we meant its pid.
  */
  struct mountinfos mounts;
  if (!parse_mountinfo("self", &mounts)) {
    LOGE("Failed to parse mountinfo");

    return false;
  }

  const char *source_name = "magisk";
  if (impl.impl == KernelSU) source_name = "KSU";
  else if (impl.impl == APatch) source_name = "APatch";

  LOGI("[%s] Unmounting root", source_name);

  char **targets_to_unmount = NULL;
  size_t num_targets = 0;

  for (size_t i = 0; i < mounts.length; i++) {
    struct mountinfo mount = mounts.mounts[i];

    bool should_unmount = false;
    if (strcmp(mount.source, source_name) == 0 || (impl.impl == Magisk && strcmp(mount.source, "worker") == 0)) should_unmount = true;
    if (strncmp(mount.target, "/data/adb/modules", strlen("/data/adb/modules")) == 0) should_unmount = true;
    if (strncmp(mount.root, "/adb/", strlen("/adb/")) == 0) should_unmount = true;
    if (strcmp(mount.type, "overlay") == 0 &&
        (strstr(mount.fs_option, "/data/adb") != NULL || strstr(mount.fs_option, "/adb/") != NULL)) {
      should_unmount = true;
    }

    if (!should_unmount) continue;

    char **tmp_targets = realloc(targets_to_unmount, (num_targets + 1) * sizeof(char*));
    if (tmp_targets == NULL) {
      LOGE("[%s] Failed to allocate memory for targets_to_unmount", source_name);

      free(targets_to_unmount);

      free_mounts(&mounts);

      return false;
    }
    targets_to_unmount = tmp_targets;

    num_targets++;

    targets_to_unmount[num_targets - 1] = mount.target;
  }

  bool all_unmounted = true;
  for (size_t i = num_targets; i > 0; i--) {
    const char *target = targets_to_unmount[i - 1];
    if (umount2(target, MNT_DETACH) == -1) {
      LOGE("[%s] Failed to unmount %s: %s", source_name, target, strerror(errno));

      all_unmounted = false;

      continue;
    }

    LOGI("[%s] Unmounted %s", source_name, target);
  }

  free(targets_to_unmount);

  free_mounts(&mounts);

  return all_unmounted;
}

/* Some detectors estimate the number of peer groups as `max_id - count`.
   A peer-group ID that was allocated and released during boot leaves a gap at
   the top of the range, which those detectors report as "missing master IDs"
   even though every remaining mount is accounted for.

   Making the tail mounts private removes their shared:/master: tag without
   unmounting anything, so the mount itself (and its contents) stays intact.
   Only IDs above the highest contiguous prefix are touched; lower IDs are
   preserved because detectors compare them against the init namespace. */
static void privatize_peer_group_tail(void) {
  struct mountinfos mounts;
  if (!parse_mountinfo("self", &mounts)) {
    LOGW("Failed to parse mountinfo for peer group tail");

    return;
  }

  unsigned int max_id = 0;
  for (size_t i = 0; i < mounts.length; i++) {
    if (mounts.mounts[i].optional.shared > max_id)
      max_id = mounts.mounts[i].optional.shared;

    if (mounts.mounts[i].optional.master > max_id)
      max_id = mounts.mounts[i].optional.master;
  }

  if (max_id == 0) {
    free_mounts(&mounts);

    return;
  }

  bool *present = calloc((size_t)max_id + 1, sizeof(bool));
  if (present == NULL) {
    LOGE("Failed to allocate peer group set");

    free_mounts(&mounts);

    return;
  }

  for (size_t i = 0; i < mounts.length; i++) {
    unsigned int shared = mounts.mounts[i].optional.shared;
    unsigned int master = mounts.mounts[i].optional.master;
    if (shared <= max_id) present[shared] = true;
    if (master <= max_id) present[master] = true;
  }

  unsigned int prefix = 0;
  while (prefix < max_id && present[prefix + 1]) prefix++;

  free(present);

  if (prefix == 0 || prefix == max_id) {
    /* Nothing contiguous to anchor on, or no gap at the top. */
    free_mounts(&mounts);

    return;
  }

  LOGI("Privatizing peer group tail above %u (max %u)", prefix, max_id);

  for (size_t i = mounts.length; i > 0; i--) {
    struct mountinfo *entry = &mounts.mounts[i - 1];
    unsigned int shared = entry->optional.shared;
    unsigned int master = entry->optional.master;

    if (shared <= prefix && master <= prefix) continue;

    /* mount(2) only addresses the topmost mount at a path. Skip duplicate
       targets instead of accidentally privatizing the wrong mount. */
    bool duplicate_target = false;
    for (size_t j = 0; j < mounts.length; j++) {
      if (j != i - 1 && strcmp(mounts.mounts[j].target, entry->target) == 0) {
        duplicate_target = true;

        break;
      }
    }

    if (duplicate_target || strcmp(entry->target, "/") == 0) {
      LOGW("Not privatizing peer group %u/%u at %s (ambiguous target)", shared, master, entry->target);

      continue;
    }

    if (mount(NULL, entry->target, NULL, MS_PRIVATE, NULL) == -1) {
      LOGW("Failed to privatize peer group %u/%u at %s: %s", shared, master, entry->target, strerror(errno));

      continue;
    }

    LOGI("Privatized peer group %u/%u at %s", shared, master, entry->target);
  }

  free_mounts(&mounts);
}

static uint64_t hash_root_mounts(int mountinfo_fd) {
  FILE *fp = NULL;
  if (mountinfo_fd >= 0) {
    if (lseek(mountinfo_fd, 0, SEEK_SET) != (off_t)-1) {
      int dup_fd = fcntl(mountinfo_fd, F_DUPFD_CLOEXEC, 0);
      if (dup_fd >= 0) {
        fp = fdopen(dup_fd, "r");
        if (fp == NULL) close(dup_fd);
      }
    }
  }
  if (fp == NULL) {
    fp = fopen("/proc/self/mountinfo", "r");
    if (fp == NULL) return 0;
  }

  uint64_t hash = 14695981039346656037ULL;
  char line[PATH_MAX];
  while (fgets(line, sizeof(line), fp) != NULL) {
    const char *ovl = strstr(line, " - overlay ");
    bool is_overlay_adb = (ovl != NULL &&
                           (strstr(ovl, "/data/adb") != NULL || strstr(ovl, "/adb/") != NULL));
    if (is_overlay_adb ||
        strstr(line, " /adb/") != NULL ||
        strstr(line, "/data/adb/modules") != NULL ||
        strstr(line, " KSU ") != NULL ||
        strstr(line, " magisk ") != NULL ||
        strstr(line, " APatch ") != NULL ||
        strstr(line, " worker ") != NULL) {
      for (const unsigned char *p = (const unsigned char *)line; *p != '\0'; p++) {
        hash ^= (uint64_t)(*p);
        hash *= 1099511628211ULL;
      }
    }
  }

  fclose(fp);
  return hash;
}

int save_mns_fd(int pid, enum MountNamespaceState mns_state, struct root_impl impl, int app_ns_fd) {
  static int clean_namespace_fd = -1;
  static int mounted_namespace_fd = -1;
  static int mountinfo_fd = -1;
  static uint64_t clean_mns_hash = 0;
  static bool clean_mns_hash_valid = false;
  static bool clean_mns_needs_retry = false;

  uint64_t cur_hash = 0;
  int old_clean_fd = -1;
  if (mns_state == Clean) {
    if (mountinfo_fd == -1) {
      mountinfo_fd = open("/proc/self/mountinfo", O_RDONLY | O_CLOEXEC);
    }

    bool need_hash = (clean_namespace_fd == -1 || !clean_mns_hash_valid ||
                      mountinfo_fd == -1 || clean_mns_needs_retry);
    if (!need_hash) {
      struct pollfd pfd = {
        .fd = mountinfo_fd,
        .events = POLLPRI,
        .revents = 0
      };
      int pret = poll(&pfd, 1, 0);
      if (pret == 0) {
        return clean_namespace_fd;
      }
    }

    cur_hash = hash_root_mounts(mountinfo_fd);
    if (clean_namespace_fd != -1) {
      if (clean_mns_hash_valid && cur_hash == clean_mns_hash) {
        clean_mns_needs_retry = false;
        return clean_namespace_fd;
      }

      LOGI("Refreshing clean mount namespace after root mount change (0x%" PRIx64 " -> 0x%" PRIx64 ")",
           clean_mns_hash, cur_hash);
      clean_mns_needs_retry = true;
      old_clean_fd = clean_namespace_fd;
    }
  }
  if (mns_state == Mounted && mounted_namespace_fd != -1) return mounted_namespace_fd;

  int sockets[2];
  if (socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == -1) {
    LOGE("socketpair: %s", strerror(errno));

    return old_clean_fd;
  }

  int socket_parent = sockets[0];
  int socket_child = sockets[1];

  pid_t fork_pid = fork();
  if (fork_pid < 0) {
    LOGE("fork: %s", strerror(errno));

    close(socket_parent);
    close(socket_child);

    return old_clean_fd;
  }

  if (fork_pid == 0) {
    close(socket_parent);

    if (app_ns_fd >= 0) {
      if (setns(app_ns_fd, CLONE_NEWNS) == -1) {
        LOGE("Failed to setns to app mount namespace: %s", strerror(errno));

        if (write_uint8_t(socket_child, 0) == -1)
          LOGE("Failed to write to socket_child: %s", strerror(errno));

        goto finalize_mns_fork;
      }
    } else if (switch_mount_namespace(pid) == false) {
      LOGE("Failed to switch mount namespace");

      if (write_uint8_t(socket_child, 0) == -1)
        LOGE("Failed to write to socket_child: %s", strerror(errno));

      goto finalize_mns_fork;
    }

    if (mns_state == Clean) {
      if (unshare(CLONE_NEWNS) == -1) {
        LOGE("unshare(CLONE_NEWNS) failed: %s", strerror(errno));

        if (write_uint8_t(socket_child, 0) == -1)
          LOGE("Failed to write to socket_child: %s", strerror(errno));

        goto finalize_mns_fork;
      }

      if (mount(NULL, "/", NULL, MS_REC | MS_SLAVE, NULL) == -1) {
        LOGW("Failed to set root MS_SLAVE: %s", strerror(errno));
      }

      if (!umount_root(impl)) {
        LOGE("Failed to umount root");

        if (write_uint8_t(socket_child, 0) == -1)
          LOGE("Failed to write to socket_child: %s", strerror(errno));

        goto finalize_mns_fork;
      }

      privatize_peer_group_tail();
    }

    if (write_uint8_t(socket_child, 1) == -1) {
      LOGE("Failed to write to socket_child: %s", strerror(errno));

      close(socket_child);

      _exit(1);
    }

    uint8_t has_opened = 0;
    if (read_uint8_t(socket_child, &has_opened) == -1)
      LOGE("Failed to read from socket_child: %s", strerror(errno));

    finalize_mns_fork:
      close(socket_child);

      _exit(0);
  }

  close(socket_child);

  uint8_t has_succeeded = 0;
  if (read_uint8_t(socket_parent, &has_succeeded) == -1) {
    LOGE("Failed to read from socket_parent: %s", strerror(errno));

    close(socket_parent);
    waitpid(fork_pid, NULL, 0);

    return old_clean_fd;
  }

  if (!has_succeeded) {
    LOGE("Failed to umount root");

    close(socket_parent);
    waitpid(fork_pid, NULL, 0);

    return old_clean_fd;
  }

  char ns_path[PATH_MAX];
  snprintf(ns_path, PATH_MAX, "/proc/%d/ns/mnt", fork_pid);

  int ns_fd = open(ns_path, O_RDONLY | O_CLOEXEC);
  if (ns_fd == -1) {
    LOGE("open: %s", strerror(errno));

    close(socket_parent);
    waitpid(fork_pid, NULL, 0);

    return old_clean_fd;
  }

  uint8_t opened_signal = 1;
  if (write_uint8_t(socket_parent, opened_signal) == -1) {
    LOGE("Failed to write to socket_parent: %s", strerror(errno));

    close(ns_fd);
    close(socket_parent);
    waitpid(fork_pid, NULL, 0);

    return old_clean_fd;
  }

  if (close(socket_parent) == -1) {
    LOGE("Failed to close socket_parent: %s", strerror(errno));

    close(ns_fd);
    waitpid(fork_pid, NULL, 0);

    return old_clean_fd;
  }

  if (waitpid(fork_pid, NULL, 0) == -1) {
    LOGE("waitpid: %s", strerror(errno));

    close(ns_fd);

    return old_clean_fd;
  }

  if (mns_state == Clean) {
    clean_namespace_fd = ns_fd;
    clean_mns_hash = cur_hash;
    clean_mns_hash_valid = true;
    clean_mns_needs_retry = false;
    if (old_clean_fd != -1) close(old_clean_fd);
  } else if (mns_state == Mounted) {
    mounted_namespace_fd = ns_fd;
  }

  return ns_fd;
}

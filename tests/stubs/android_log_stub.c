/* Replaces bionic liblog for host tests. Captures the last log line. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#include "android/log.h"

char g_last_log[1024];
int  g_log_count;

int __android_log_print(int prio, const char *tag, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(g_last_log, sizeof(g_last_log), fmt, ap);
  va_end(ap);
  g_log_count++;
  if (getenv("TEST_VERBOSE")) fprintf(stderr, "    [log %d %s] %s\n", prio, tag, g_last_log);
  return 0;
}

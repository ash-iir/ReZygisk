/* Host stub for <android/log.h>. Test-only; never shipped.
 * Real bionic liblog is replaced by tests/stubs/android_log_stub.c which
 * records the last message so tests can assert on error-path logging. */
#ifndef STUB_ANDROID_LOG_H
#define STUB_ANDROID_LOG_H

typedef enum {
  ANDROID_LOG_UNKNOWN = 0,
  ANDROID_LOG_DEFAULT,
  ANDROID_LOG_VERBOSE,
  ANDROID_LOG_DEBUG,
  ANDROID_LOG_INFO,
  ANDROID_LOG_WARN,
  ANDROID_LOG_ERROR,
  ANDROID_LOG_FATAL,
  ANDROID_LOG_SILENT
} android_LogPriority;

int __android_log_print(int prio, const char *tag, const char *fmt, ...)
  __attribute__((format(printf, 3, 4)));

#endif

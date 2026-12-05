/* Minimal assert-style test harness. No external deps. */
#ifndef TEST_H
#define TEST_H

#include <stdio.h>
#include <string.h>

extern char g_last_log[1024];
extern int  g_log_count;

static int t_fail = 0, t_pass = 0;

#define CHECK(cond) do {                                                    \
    if (cond) t_pass++;                                                     \
    else { t_fail++; fprintf(stderr, "  FAIL %s:%d: %s\n",                  \
                             __FILE__, __LINE__, #cond); }                  \
  } while (0)

#define CHECK_EQ_INT(a, b) do {                                             \
    long long _a = (long long)(a), _b = (long long)(b);                     \
    if (_a == _b) t_pass++;                                                 \
    else { t_fail++; fprintf(stderr, "  FAIL %s:%d: %s == %s (%lld != %lld)\n", \
                             __FILE__, __LINE__, #a, #b, _a, _b); }         \
  } while (0)

#define CHECK_EQ_STR(a, b) do {                                             \
    const char *_a = (a), *_b = (b);                                        \
    if (_a && _b && strcmp(_a, _b) == 0) t_pass++;                          \
    else { t_fail++; fprintf(stderr, "  FAIL %s:%d: %s == \"%s\" (got \"%s\")\n", \
                             __FILE__, __LINE__, #a, _b ? _b : "(null)",    \
                             _a ? _a : "(null)"); }                         \
  } while (0)

/* KNOWN_BUG(cond, id): cond is the CORRECT behaviour. If it does not hold we
 * print "XFAIL <id>" (a confirmed, reported defect) without failing the run.
 * If it unexpectedly holds we print "XPASS <id>" so the entry gets removed. */
static int t_xfail = 0, t_xpass = 0;
#define KNOWN_BUG(cond, id) do {                                            \
    if (cond) { t_xpass++; fprintf(stderr, "  XPASS %s (%s:%d) - bug appears fixed\n", id, __FILE__, __LINE__); } \
    else { t_xfail++; fprintf(stderr, "  XFAIL %s (%s:%d): expected %s\n", id, __FILE__, __LINE__, #cond); } \
  } while (0)

#define RUN(fn) do { printf("  - %s\n", #fn); fn(); } while (0)

#define TEST_END(name) do {                                                 \
    printf("[%s] %s: %d passed, %d failed, %d xfail(known bug), %d xpass\n", \
           t_fail ? "FAIL" : "PASS", name, t_pass, t_fail, t_xfail, t_xpass); \
    return t_fail ? 1 : 0;                                                  \
  } while (0)

#endif

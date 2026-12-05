/* Host stubs for bionic-only symbols referenced by zygiskd/src/utils.c. */
#include <string.h>

/* No Android property service on the host: report every property as empty. */
int __system_property_get(const char *name, char *value) {
  (void)name;
  value[0] = '\0';
  return 0;
}

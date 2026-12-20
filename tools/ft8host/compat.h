/* Host build helpers for third_party/ft8_lib on Windows (MIT, ours). */
#ifndef FT8HOST_COMPAT_H
#define FT8HOST_COMPAT_H
#include <string.h>
#ifdef _WIN32
static inline char *ft8host_stpcpy(char *d, const char *s) { size_t n = strlen(s); memcpy(d, s, n + 1); return d + n; }
#define stpcpy ft8host_stpcpy
#endif
#endif

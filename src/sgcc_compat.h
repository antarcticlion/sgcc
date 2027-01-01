// sgcc_compat.h — Platform portability helpers for sgnano / POSIX (Linux) / Windows (MIT License)
#ifndef SGCC_COMPAT_H
#define SGCC_COMPAT_H

#include <stddef.h>
#include <string.h> // 下の strcasecmp のマクロより先に読む（MinGW の string.h は同じ名前の関数を中で定義する）

#if defined(__MINGW32__) && defined(__GNUC__) && !defined(__clang__) // printf のままだと %lld を知らない msvcrt の書式で調べる
#define SGCC_PRINTF_ATTR(fmt_idx, first_arg) \
    __attribute__((format(gnu_printf, fmt_idx, first_arg)))
#elif defined(__GNUC__) || defined(__clang__)
#define SGCC_PRINTF_ATTR(fmt_idx, first_arg) \
    __attribute__((format(printf, fmt_idx, first_arg)))
#else
#define SGCC_PRINTF_ATTR(fmt_idx, first_arg)
#endif

static inline int sgcc_ascii_lower(int c) {
    return (c >= 'A' && c <= 'Z') ? (c + ('a' - 'A')) : c;
}

static inline int sgcc_strcasecmp(const char *a, const char *b) {
    while (*a && *b) {
        int d = sgcc_ascii_lower((unsigned char)*a) - sgcc_ascii_lower((unsigned char)*b);
        if (d != 0) return d;
        a++;
        b++;
    }
    return sgcc_ascii_lower((unsigned char)*a) - sgcc_ascii_lower((unsigned char)*b);
}

static inline int sgcc_strncasecmp(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        int d = sgcc_ascii_lower((unsigned char)a[i]) - sgcc_ascii_lower((unsigned char)b[i]);
        if (d != 0 || a[i] == '\0') return d;
    }
    return 0;
}

#ifndef strcasecmp
#define strcasecmp sgcc_strcasecmp
#endif
#ifndef strncasecmp
#define strncasecmp sgcc_strncasecmp
#endif

#endif // SGCC_COMPAT_H

#pragma once
#if COMMON_CONFIG != 42 || defined(DROP_ME) || !defined(UNSAFE) || !defined(_DLL) || !defined(_MT)
#error Incorrect preprocessor settings in the shared header
#endif
#include <cstring>
extern char* g_text;
#define SHARED_LENGTH(text) std::strlen(text)

inline size_t sharedLength() {
#if UNSAFE != 2
    if (!g_text) return 0;
#endif
    return std::strlen(g_text);
}

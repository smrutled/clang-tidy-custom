#include <cstring>

#ifdef DEFINITION_ONLY
#error Other source file settings leaked into consumer.cpp
#endif

int main() {
#if !UNSAFE || UNSAFE == 2
    if (!g_text) return 0;
#endif
    return static_cast<int>(SHARED_LENGTH(g_text));
}

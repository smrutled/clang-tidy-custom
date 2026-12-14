#include <cassert>
#include <cstdlib>
#include <cstring>

struct Widget {
    int value;
    int ping() const { return value; }
};

char* g_str = nullptr;
extern const char* g_extern_str;
Widget* g_widget = nullptr;
const char* const g_fixed_literal = "always-valid";

void log_it();
void maybe_reset(char** p);
void CustomConsume(const char* s);
char* get_unknown();

// ============================================================================
// BAD CASES - EVERY ANNOTATED LINE BELOW MUST BE FLAGGED
// ============================================================================

size_t bad_strlen() {
    return std::strlen(g_str); // EXPECT_CCR001
}

size_t bad_extern_strlen() {
    return std::strlen(g_extern_str); // EXPECT_CCR001
}

int bad_strcmp_arg2() {
    return std::strcmp("hello", g_str); // EXPECT_CCR001
}

char bad_deref() {
    return *g_str; // EXPECT_CCR001
}

char bad_subscript() {
    return g_str[0]; // EXPECT_CCR001
}

int bad_arrow_field() {
    return g_widget->value; // EXPECT_CCR001
}

int bad_arrow_method() {
    return g_widget->ping(); // EXPECT_CCR001
}

size_t bad_local_alias() {
    char* p = g_str;
    return std::strlen(p); // EXPECT_CCR001
}

size_t bad_reassigned_null() {
    if (!g_str) return 0;
    g_str = nullptr;
    return std::strlen(g_str); // EXPECT_CCR001
}

size_t bad_reassigned_unknown() {
    if (!g_str) return 0;
    g_str = get_unknown();
    return std::strlen(g_str); // EXPECT_CCR001
}

size_t bad_after_free() {
    if (!g_str) return 0;
    std::free(g_str);
    return std::strlen(g_str); // EXPECT_CCR001
}

size_t bad_after_addr_taken() {
    if (!g_str) return 0;
    maybe_reset(&g_str);
    return std::strlen(g_str); // EXPECT_CCR001
}

size_t bad_wrong_if_branch() {
    if (g_str == nullptr) {
        return std::strlen(g_str); // EXPECT_CCR001
    }
    return 1;
}

void bad_lambda_captures_global() {
    if (!g_str) return;
    auto fn = []() {
        return std::strlen(g_str); // EXPECT_CCR001
    };
    (void)fn;
}

void bad_custom_nonnull() {
    CustomConsume(g_str); // EXPECT_CCR001
}

size_t bad_only_one_branch_init(bool cond) {
    if (cond) {
        g_str = const_cast<char*>("ok");
    }
    return std::strlen(g_str); // EXPECT_CCR001
}

// ============================================================================
// GOOD CASES - NONE OF THESE SHOULD BE FLAGGED
// ============================================================================

size_t good_if_truthy() {
    if (g_str) {
        return std::strlen(g_str);
    }
    return 0;
}

size_t good_if_neq_nullptr() {
    if (g_str != nullptr) {
        return std::strlen(g_str);
    }
    return 0;
}

size_t good_if_nullptr_neq() {
    if (nullptr != g_str) {
        return std::strlen(g_str);
    }
    return 0;
}

size_t good_if_neq_NULL() {
    if (g_str != NULL) {
        return std::strlen(g_str);
    }
    return 0;
}

size_t good_early_return_not() {
    if (!g_str) return 0;
    return std::strlen(g_str);
}

size_t good_early_return_block() {
    if (g_str == nullptr) {
        log_it();
        return 0;
    }
    log_it();
    return std::strlen(g_str);
}

size_t good_if_init_var() {
    if (char* p = g_str) {
        return std::strlen(p);
    }
    return 0;
}

size_t good_cpp17_if_init_stmt() {
    if (char* p = g_str; p != nullptr) {
        return std::strlen(p);
    }
    return 0;
}

size_t good_local_alias_checked() {
    char* p = g_str;
    if (!p) return 0;
    return std::strlen(p);
}

bool good_short_circuit_and() {
    return g_str && std::strlen(g_str) > 0;
}

bool good_short_circuit_or() {
    return !g_str || std::strlen(g_str) == 0;
}

size_t good_ternary() {
    return g_str ? std::strlen(g_str) : 0;
}

size_t good_assert_truthy() {
    assert(g_str);
    return std::strlen(g_str);
}

size_t good_assert_neq() {
    assert(g_str != nullptr);
    return std::strlen(g_str);
}

size_t good_const_fixed_literal() {
    return std::strlen(g_fixed_literal);
}

size_t good_sizeof_unevaluated() {
    return sizeof(*g_str);
}

void good_free_and_delete() {
    std::free(g_str);
    delete g_widget;
}

size_t good_assigned_literal() {
    g_str = const_cast<char*>("literal");
    return std::strlen(g_str);
}

size_t good_both_branches_init(bool cond) {
    if (cond) {
        g_str = const_cast<char*>("a");
    } else {
        g_str = const_cast<char*>("b");
    }
    return std::strlen(g_str);
}

size_t good_nolint_same_line() {
    return std::strlen(g_str); // NOLINT(global-null-check)
}

size_t good_nolint_next_line() {
    // NOLINTNEXTLINE
    return std::strlen(g_str);
}

size_t good_local_non_global_ptr(const char* param) {
    return std::strlen(param);
}

// ============================================================================
// OPT-IN CHECK TEST (unsafe-c-string-api / CCR002)
// ============================================================================

void test_unsafe_cstring(char* dst, const char* src) {
    std::strcpy(dst, src); // EXPECT_CCR002
    std::strcpy(dst, src); // NOLINT(unsafe-c-string-api)
}


void bad_loop_reset(bool run) {
    if (!g_str) return;
    while (run) { g_str = nullptr; break; }
    CustomConsume(g_str); // EXPECT_CCR001
}

void bad_conditional_reset(bool reset) {
    if (!g_str) return;
    reset && (g_str = nullptr);
    CustomConsume(g_str); // EXPECT_CCR001
}

void bad_ternary_reset(bool reset) {
    if (!g_str) return;
    reset ? (g_str = nullptr) : g_str;
    CustomConsume(g_str); // EXPECT_CCR001
}

void bad_for_increment() {
    for (int i = 0; i < 1; g_str = const_cast<char*>("ok")) {
        CustomConsume(g_str); // EXPECT_CCR001
        ++i;
    }
}

void bad_suppressions() {
    CustomConsume(g_str); // NOLINT(CCR0010) EXPECT_CCR001
    CustomConsume(g_str); (void)"NOLINT"; // EXPECT_CCR001
    CustomConsume(g_str); // NOLINT(CCR002, CCR001)
}

int bad_both_args() {
    return std::strcmp(g_str, g_extern_str); // EXPECT_CCR001 EXPECT_CCR001
}

template<class T>
char bad_template(T) {
    return *g_str; // EXPECT_CCR001
}

void good_for_condition() {
    for (; g_str; g_str = nullptr) {
        CustomConsume(g_str);
    }
}

void bad_do_reset() {
    if (!g_str) return;
    do { g_str = nullptr; } while (false);
    CustomConsume(g_str); // EXPECT_CCR001
}

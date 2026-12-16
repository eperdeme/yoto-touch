#pragma once
#include <cstdio>
#include <string>

struct TestStats {
    int passed = 0;
    int failed = 0;
};

inline TestStats &test_stats() {
    static TestStats s;
    return s;
}

#define TEST_ASSERT(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "  [FAIL] %s:%d: assertion failed: %s\n", __FILE__, __LINE__, #cond); \
        return false; \
    } \
} while (0)

#define TEST_ASSERT_EQ(a, b) do { \
    auto va__ = (a); \
    auto vb__ = (b); \
    if (!(va__ == vb__)) { \
        fprintf(stderr, "  [FAIL] %s:%d: %s != %s (%lld vs %lld)\n", \
                __FILE__, __LINE__, #a, #b, (long long)va__, (long long)vb__); \
        return false; \
    } \
} while (0)

#define TEST_ASSERT_STR_EQ(a, b) do { \
    std::string sa__ = (a); \
    std::string sb__ = (b); \
    if (sa__ != sb__) { \
        fprintf(stderr, "  [FAIL] %s:%d: \"%s\" != \"%s\"\n", \
                __FILE__, __LINE__, sa__.c_str(), sb__.c_str()); \
        return false; \
    } \
} while (0)

#define RUN_TEST(fn) do { \
    printf("[RUN ] %s\n", #fn); \
    if (fn()) { \
        test_stats().passed++; \
        printf("[PASS] %s\n", #fn); \
    } else { \
        test_stats().failed++; \
        printf("[FAIL] %s\n", #fn); \
    } \
} while (0)

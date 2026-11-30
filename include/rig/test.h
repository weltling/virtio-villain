/* SPDX-License-Identifier: Apache-2.0 */
#ifndef RIG_TEST_H
#define RIG_TEST_H

#include <stdio.h>
#include "rig/catalog.h"

/*
 * A suite using these helpers defines RIG_TAG as a string literal first.
 * Diagnostics are printed as TAG-fail, TAG-skip and so on, distinct from
 * the final verdict records. Functions using these return helpers must
 * leave resource cleanup to their harness.
 */
#define TFAIL(fmt, ...) do { \
    printf(RIG_TAG "-fail %s:%d: " fmt "\n", __FILE__, __LINE__, ##__VA_ARGS__); \
    fflush(stdout); \
    return TEST_FAIL; \
} while (0)

#define TWEDGED(fmt, ...) do { \
    printf(RIG_TAG "-wedged %s:%d: " fmt "\n", __FILE__, __LINE__, ##__VA_ARGS__); \
    fflush(stdout); \
    return TEST_WEDGED; \
} while (0)

#define TREJECT(fmt, ...) do { \
    printf(RIG_TAG "-reject %s:%d: " fmt "\n", __FILE__, __LINE__, ##__VA_ARGS__); \
    fflush(stdout); \
    return TEST_REJECT; \
} while (0)

#define TSKIP(fmt, ...) do { \
    printf(RIG_TAG "-skip %s:%d: " fmt "\n", __FILE__, __LINE__, ##__VA_ARGS__); \
    fflush(stdout); \
    return TEST_SKIP; \
} while (0)

typedef enum {
    TEST_PASS,
    TEST_FAIL,
    TEST_SKIP,
    TEST_WEDGED,
    TEST_REJECT,
    TEST_XFAIL,
    TEST_XPASS
} test_result_t;

static inline const char *rig_result_name(test_result_t result)
{
    switch (result) {
    case TEST_PASS:   return "PASS";
    case TEST_FAIL:   return "FAIL";
    case TEST_SKIP:   return "SKIP";
    case TEST_WEDGED: return "WEDGED";
    case TEST_REJECT: return "REJECT";
    case TEST_XFAIL:  return "XFAIL";
    case TEST_XPASS:  return "XPASS";
    }
    return "????";
}

#define RIG_REGISTRY_ENTRY(registry, alignment) \
    __attribute__((section(#registry), used, aligned(alignment)))

struct rig_test_entry {
    const char *name;
    const char *desc;
    test_result_t (*fn)(void *context);
    const char *spec_version;
    const char *spec_section;
    int expected_failure;
};

#define RIG_REGISTER_TEST_SPEC_FLAGS(registry, name, function, description, specver, sect, xfail) \
    static test_result_t _rig_call_##name(void *context) { return function(context); } \
    RIG_REGISTRY_ENTRY(registry, sizeof(void *)) \
    static const struct rig_test_entry _rig_test_##name = { \
        #name, description, _rig_call_##name, specver, sect, xfail \
    }

#define RIG_REGISTER_TEST_SPEC(registry, name, function, description, specver, sect) \
    RIG_REGISTER_TEST_SPEC_FLAGS(registry, name, function, description, specver, sect, 0)

#define RIG_REGISTER_TEST_SPEC_XFAIL(registry, name, function, description, specver, sect) \
    RIG_REGISTER_TEST_SPEC_FLAGS(registry, name, function, description, specver, sect, 1)

#define RIG_REGISTER_TEST(registry, name, function, description) \
    RIG_REGISTER_TEST_SPEC(registry, name, function, description, "", "")

#endif

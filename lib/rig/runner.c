/* SPDX-License-Identifier: Apache-2.0 */
#define _GNU_SOURCE
#include <stdlib.h>
#include <string.h>
#include "rig/appliance.h"

static int compare_tests(const void *a, const void *b)
{
    const struct rig_test_entry *const *left = a, *const *right = b;
    return strcmp((*left)->name, (*right)->name);
}

void rig_list_tests(const struct rig_appliance *suite)
{
    for (const struct rig_test_entry *t = suite->begin; t < suite->end; ++t) {
        rig_catalog_write(stdout, t->name, t->desc,
                           t->spec_version, t->spec_section);
        putchar('\n');
    }
}

int rig_run_tests(const struct rig_appliance *suite, const char *selection,
                 const char *run_id, int infrastructure_ready)
{
    size_t count = suite->end - suite->begin;
    const struct rig_test_entry **tests = NULL;
    unsigned char *enabled = NULL;
    char *names = NULL;
    unsigned passed = 0, failed = 0, skipped = 0, infra = 0;
    unsigned xfailed = 0, xpassed = 0;
    int status = 2;
    const char *prefix = suite->protocol_prefix, *tag = suite->tag;
    printf("%s-BEGIN %s %s\n", prefix, run_id, suite->contract);
    if (!count || count > 4096) {
        printf("%s-infra invalid registry size: %zu\n", tag, count);
        infra = 1;
        goto summary;
    }
    tests = calloc(count, sizeof(*tests));
    enabled = calloc(count, 1);
    if (!tests || !enabled) {
        printf("%s-infra test registry allocation failed\n", tag);
        infra = 1;
        goto summary;
    }
    for (size_t i = 0; i < count; ++i)
        tests[i] = &suite->begin[i];
    qsort(tests, count, sizeof(*tests), compare_tests);
    for (size_t i = 1; i < count; ++i) {
        if (!strcmp(tests[i - 1]->name, tests[i]->name)) {
            printf("%s-infra duplicate registered test: %s\n", tag, tests[i]->name);
            infra = 1;
            goto summary;
        }
    }
    if (selection) {
        size_t length = strlen(selection);
        if (!length || selection[0] == ',' || selection[length - 1] == ',' ||
            strstr(selection, ",,")) {
            printf("%s-infra malformed empty test selection\n", tag);
            infra = 1;
            goto summary;
        }
        names = strdup(selection);
        if (!names) {
            printf("%s-infra selection allocation failed\n", tag);
            infra = 1;
            goto summary;
        }
        char *save;
        for (char *name = strtok_r(names, ",", &save); name;
             name = strtok_r(NULL, ",", &save)) {
            size_t i;
            for (i = 0; i < count; ++i)
                if (!strcmp(tests[i]->name, name))
                    break;
            if (i == count || enabled[i]) {
                printf("%s-infra unknown or duplicate test selection: %s\n", tag, name);
                infra = 1;
                goto summary;
            }
            enabled[i] = 1;
        }
    } else {
        memset(enabled, 1, count);
    }
    if (!infrastructure_ready || (suite->preflight && suite->preflight() != 0)) {
        printf("%s-infra suite prerequisites failed; no assertions executed\n", tag);
        infra = 1;
        goto summary;
    }
    for (size_t i = 0; i < count; ++i) {
        if (!enabled[i])
            continue;
        void *context = calloc(1, suite->context_size ? suite->context_size : 1);
        if (!context) {
            printf("%s-infra context allocation failed for %s\n", tag, tests[i]->name);
            infra = 1;
            break;
        }
        if (suite->init_context)
            suite->init_context(context);
        printf("%s-RUN %s %s\n", prefix, run_id, tests[i]->name);
        if (tests[i]->spec_version && *tests[i]->spec_version &&
            tests[i]->spec_section && *tests[i]->spec_section)
            printf("%s-spec %s %s %s\n", tag, tests[i]->name,
                   tests[i]->spec_version, tests[i]->spec_section);
        test_result_t result = tests[i]->fn(context);
        if (tests[i]->expected_failure) {
            if (result == TEST_FAIL)
                result = TEST_XFAIL;
            else if (result == TEST_PASS)
                result = TEST_XPASS;
        }
        if (suite->cleanup && suite->cleanup(context) != TEST_PASS)
            result = TEST_FAIL;
        free(context);
        const char *verdict = rig_result_name(result);
        if (result == TEST_PASS) {
            ++passed;
        } else if (result == TEST_SKIP) {
            ++skipped;
        } else if (result == TEST_XFAIL) {
            ++xfailed;
        } else if (result == TEST_XPASS) {
            ++xpassed;
        } else {
            verdict = "FAIL";
            ++failed;
        }
        printf("%s-RESULT %s %s %s\n", prefix, run_id, tests[i]->name, verdict);
    }
    if (!passed && !failed && !xfailed && !xpassed) {
        printf("%s-infra no assertions executed\n", tag);
        infra = 1;
    }
    status = infra ? 2 : (failed || xpassed) ? 1 : 0;
summary:
    if (xfailed || xpassed)
        printf("%s-SUMMARY %s %u %u %u %u %u %u\n",
               prefix, run_id, passed, failed, skipped, infra, xfailed, xpassed);
    else
        printf("%s-SUMMARY %s %u %u %u %u\n", prefix, run_id, passed, failed, skipped, infra);
    printf("%s-END %s %d\n", prefix, run_id, status);
    free(names);
    free(enabled);
    free(tests);
    return status;
}

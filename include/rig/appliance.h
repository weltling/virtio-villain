/* SPDX-License-Identifier: Apache-2.0 */
#ifndef RIG_APPLIANCE_H
#define RIG_APPLIANCE_H

#include <stddef.h>
#include "rig/test.h"

/*
 * tag prefixes diagnostics (TAG-infra), kernel command line options
 * (TAG.run=) and the SMBIOS version (TAG:). protocol_prefix prefixes the
 * verdict records (PREFIX-BEGIN). Both come from the suite.
 */
struct rig_appliance {
    const char *contract;
    const char *tag;
    const char *protocol_prefix;
    const struct rig_test_entry *begin;
    const struct rig_test_entry *end;
    size_t context_size;
    int (*preflight)(void);
    void (*init_context)(void *context);
    test_result_t (*cleanup)(void *context);
};

void rig_list_tests(const struct rig_appliance *suite);
int rig_run_tests(const struct rig_appliance *suite, const char *selection,
                 const char *run_id, int infrastructure_ready);
int rig_appliance_main(int argc, char **argv, const struct rig_appliance *suite);

#endif

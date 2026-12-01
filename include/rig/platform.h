/* SPDX-License-Identifier: Apache-2.0 */
#ifndef RIG_PLATFORM_H
#define RIG_PLATFORM_H

#include <stdint.h>

struct rig_resource {
    uint64_t base;
    uint64_t size;
};

/* Return 0 on success or -1 with errno. ENODEV means no matching resource. */
int rig_platform_resource(const char *device, const char *iomem,
                           struct rig_resource *resource);
int rig_dt_resource(const char *root, const char *node, struct rig_resource *resource);
/* Return 1 for an exact compatible entry, 0 for no match or -1 with errno. */
int rig_dt_compatible(const char *node, const char *compatible);

#endif

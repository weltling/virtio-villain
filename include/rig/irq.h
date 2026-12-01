/* SPDX-License-Identifier: Apache-2.0 */
#ifndef RIG_IRQ_H
#define RIG_IRQ_H

#include <stdint.h>

#define RIG_IRQ_MAX_VECTORS 4
#define RIG_IRQ_UNAVAILABLE 1

struct rig_irq {
    int container;
    int group;
    int device;
    int event[RIG_IRQ_MAX_VECTORS];
    uint64_t count[RIG_IRQ_MAX_VECTORS];
    unsigned vectors;
    int attached;
    int enabled;
    int bound;
    int override_set;
    int noiommu_changed;
    char slot[128];
    char driver[128];
    char override[128];
    char error[256];
};

/*
 * Observe MSI-X vectors of a PCI function through VFIO without an IOMMU.
 * Diagnostics are printed with the RIG_TAG prefix, which the suite defines
 * when it compiles lib/irq.c.
 * Only guest init may change guest VFIO state. Never configure host VFIO.
 */
int rig_irq_open(struct rig_irq *irq, const char *slot, unsigned vectors);
int rig_irq_close(struct rig_irq *irq);
int rig_irq_read(struct rig_irq *irq, unsigned vector, uint64_t *count);

#endif

/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Shared helpers for PCI hot plug tests. The host adds or removes a
 * function and the guest finds it through a sysfs rescan.
 */
#ifndef VV_HOTPLUG_H
#define VV_HOTPLUG_H

#include "virtio/virtio_test.h"
#include "rig/pci.h"

/* Ask the kernel to rescan all PCI buses. Returns 0 on success. */
static inline int trigger_pci_rescan(void)
{
    return pci_rescan();
}

/*
 * Find a virtio PCI function with the given device ID whose BDF
 * directory name differs from skip_bdf (NULL skips nothing). Returns 0
 * and fills slot with its sysfs path on success, -1 if none.
 */
static inline int find_other_dev(uint16_t devid, const char *skip_bdf,
                                 char *slot, size_t len)
{
    return pci_find_device_except(VIRTIO_PCI_VENDOR, devid, skip_bdf, slot, len);
}

/* Return the BDF part of a sysfs slot path. */
static inline const char *bdf_of(const char *slot)
{
    return pci_slot_bdf(slot);
}

#endif /* VV_HOTPLUG_H */

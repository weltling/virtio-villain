/* SPDX-License-Identifier: Apache-2.0 */
/*
 * PCI0056: queue_avail outside guest RAM.
 *
 * Point queue_avail of the enabled queue 0 at 0xFFFFFFFFF0000000,
 * then restore it. The spec defines no device behavior for this, so
 * only liveness is checked.
 *
 * Spec 4.1.4.3.2.
 */
#include "virtio/virtio_test.h"

static test_result_t test_pci_qavail_oob(struct virtio_dev *dev)
{
    uint64_t saved = virtio_load64(&dev->common->queue_avail);
    dev->common->queue_select = 0;
    __sync_synchronize();
    virtio_store64(&dev->common->queue_avail, 0xFFFFFFFFF0000000ULL);
    __sync_synchronize();
    usleep(5000);
    virtio_store64(&dev->common->queue_avail, saved);
    return TEST_PASS;
}

REGISTER_TEST_DEV(PCI0056, 0, test_pci_qavail_oob,
                  "queue_avail outside guest RAM",
                  VIRTIO_SPEC_V1_2, "4.1.4.3.2");

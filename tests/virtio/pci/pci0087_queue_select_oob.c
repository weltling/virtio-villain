/* SPDX-License-Identifier: Apache-2.0 */
/*
 * PCI0087: Select queue beyond device capacity.
 *
 * Spec 4.1.4.3.1: if queue_select presents the out of range value,
 * queue_size must read back as 0, indicating no such queue. A
 * device may instead keep the previous selection. The device must
 * not crash.
 */
#include "virtio/virtio_test.h"

static test_result_t test_pci_queue_select_oob(struct virtio_dev *dev)
{
    volatile struct virtio_pci_common_cfg *cfg = dev->common;

    cfg->queue_select = 0xFFFF;
    __sync_synchronize();

    uint16_t selected = cfg->queue_select;
    uint16_t qsz = cfg->queue_size;

    /* Also try reading other queue fields */
    uint16_t noff = cfg->queue_notify_off;
    (void)noff;

    usleep(100 * 1000);

    if (cfg->device_status == 0)
        TWEDGED("cfg->device_status == 0");
    if (selected == 0xFFFF && qsz != 0)
        TFAIL("queue_size %u for unavailable queue 0xffff, expected 0", qsz);
    return TEST_PASS;
}

REGISTER_TEST_DEV(PCI0087, VIRTIO_PCI_DEVICE_BLK, test_pci_queue_select_oob,
                  "Select non existent queue index 0xFFFF",
                  VIRTIO_SPEC_V1_2, "4.1.4.3.2");

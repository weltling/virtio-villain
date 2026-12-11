/* SPDX-License-Identifier: Apache-2.0 */
/*
 * PCI0076: admin_queue_index_read
 *
 * Read the admin_queue_index and admin_queue_num fields from the
 * PCI common cfg. Spec v1.3 4.1.4.3.1: these fields identify the
 * admin virtqueue(s) when the device supports admin commands.
 */
#include "virtio/virtio_test.h"

static test_result_t test_pci_admin_queue_index(struct virtio_dev *dev)
{
    volatile struct virtio_pci_common_cfg *cfg = dev->common;

    if (!virtio_pci_feature_offered(dev, VIRTIO_F_ADMIN_VQ))
        return TEST_SKIP;

    if (dev->common_length < sizeof(*cfg))
        TFAIL("common_length %u too small for admin queue fields",
              dev->common_length);

    uint16_t num_queues = cfg->num_queues;
    uint16_t admin_idx = cfg->admin_queue_index;
    uint16_t admin_num = cfg->admin_queue_num;

    /* Basic sanity (spec 4.1.4.3.1): admin queues must start at or after
     * num_queues and fit within the 16-bit queue index space. */
    if (admin_num > 0 &&
        (admin_idx < num_queues ||
         (uint32_t)admin_idx + admin_num > 0x10000u))
        TFAIL("invalid admin queue range: idx=%u num=%u num_queues=%u",
              admin_idx, admin_num, num_queues);

    return TEST_PASS;
}

REGISTER_TEST_DEV_REQUIRES(PCI0076, VIRTIO_PCI_DEVICE_BLK, test_pci_admin_queue_index,
                  "Read admin_queue_index and admin_queue_num from common cfg",
                  VIRTIO_SPEC_V1_3, "4.1.4.3.1",
                  (1ULL << VIRTIO_F_ADMIN_VQ), 0);

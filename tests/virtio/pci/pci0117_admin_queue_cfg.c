/* SPDX-License-Identifier: Apache-2.0 */
/*
 * PCI0117: admin virtqueue common-config fields are consistent.
 *
 * Spec 4.1.4.3: when VIRTIO_F_ADMIN_VQ is negotiated the PCI common
 * configuration exposes admin_queue_index and admin_queue_num after
 * queue_reset. num_queues excludes administration virtqueues, so the
 * admin queues occupy indices admin_queue_index .. +admin_queue_num.
 * Verify admin_queue_num is at least one and the admin range starts
 * at or after the regular queues.
 */
#include "virtio/virtio_test.h"

static test_result_t test_pci_admin_queue_cfg(struct virtio_dev *dev)
{
    if (!virtio_pci_feature_offered(dev, VIRTIO_F_ADMIN_VQ))
        return TEST_SKIP;

    volatile struct virtio_pci_common_cfg *cfg = dev->common;

    if (dev->common_length < sizeof(*cfg))
        TFAIL("common_length %u too small for admin queue fields",
              dev->common_length);

    uint16_t num_queues = cfg->num_queues;
    uint16_t admin_index = cfg->admin_queue_index;
    uint16_t admin_num = cfg->admin_queue_num;

    if (admin_num == 0)
        TFAIL("admin_queue_num is 0 despite ADMIN_VQ offered");
    if (admin_index < num_queues)
        TFAIL("admin_queue_index %u overlaps the %u regular queues",
              admin_index, num_queues);
    if ((uint32_t)admin_index + admin_num > 0x10000u)
        TFAIL("admin queue range %u..%u overflows 16-bit index space",
              admin_index, (uint32_t)admin_index + admin_num - 1);

    return TEST_PASS;
}

REGISTER_TEST_DEV_REQUIRES(PCI0117, VIRTIO_PCI_DEVICE_BLK, test_pci_admin_queue_cfg,
                  "Admin virtqueue common-config fields are consistent",
                  VIRTIO_SPEC_V1_4, "4.1.4.3",
                  (1ULL << VIRTIO_F_ADMIN_VQ), 0);

/* SPDX-License-Identifier: Apache-2.0 */
/*
 * PCI0079: admin_queue_packed
 *
 * Set up the admin queue in packed ring mode and submit a command.
 * Spec v1.3 4.1.4.3.1 + 2.8: packed virtqueues are allowed for
 * admin queues when VIRTIO_F_RING_PACKED is negotiated.
 */
#include "virtio/virtio_test.h"

static test_result_t test_pci_admin_packed(struct virtio_dev *dev,
                                           struct vring_packed *vr)
{
    volatile struct virtio_pci_common_cfg *cfg = dev->common;

    (void)vr;

    if (!virtio_pci_feature_offered(dev, VIRTIO_F_ADMIN_VQ))
        return TEST_SKIP;

    if (dev->common_length < sizeof(*cfg))
        TFAIL("common_length %u too small for admin queue fields",
              dev->common_length);

    /* Reinitialize with both RING_PACKED and ADMIN_VQ negotiated so
     * admin_queue_index/admin_queue_num are valid (spec 4.1.4.3). */
    if (virtio_pci_init_features(dev, (1ULL << VIRTIO_F_RING_PACKED) |
                                      (1ULL << VIRTIO_F_ADMIN_VQ)) < 0)
        TFAIL("device reset or packed ADMIN_VQ negotiation failed");

    uint16_t admin_num = cfg->admin_queue_num;
    if (admin_num == 0)
        return TEST_SKIP;
    uint16_t admin_idx = cfg->admin_queue_index;

    cfg->queue_select = admin_idx;
    __sync_synchronize();
    uint16_t max_q = cfg->queue_size;
    if (max_q == 0)
        TFAIL("admin queue %u reported queue_size 0", admin_idx);
    if (max_q < 2)
        return TEST_SKIP;

    struct vring_packed avr;
    uint16_t qsize = max_q < 16 ? max_q : 16;
    if (vring_packed_alloc(&avr, qsize) < 0)
        return TEST_SKIP;
    vring_packed_attach(dev, &avr, admin_idx);

    cfg->device_status |= VIRTIO_STATUS_DRIVER_OK;
    __sync_synchronize();

    struct virtio_admin_cmd *cmd = rig_alloc_pages(1);
    uint8_t *result = rig_alloc_pages(1);

    cmd->opcode = VIRTIO_ADMIN_CMD_LIST_QUERY;
    cmd->group_type = 1;
    cmd->group_member_id = 0;

    struct vring_packed_desc descriptors[2] = {
        {
            .addr = rig_virt_to_phys(cmd),
            .len = sizeof(*cmd),
            .flags = VRING_PACKED_DESC_F_NEXT,
        },
        {
            .addr = rig_virt_to_phys(result),
            .len = 64,
            .flags = VRING_PACKED_DESC_F_WRITE,
        },
    };
    uint16_t a0;
    uint8_t w0;
    if (vring_packed_submit_chain(&avr, descriptors, 2, avr.next_avail,
                                  &a0, &w0) < 0)
        TFAIL("packed admin command submission failed");

    return vv_kick_and_wait_packed(dev, &avr, admin_idx, a0, w0, VV_TIMEOUT_MS);
}

REGISTER_TEST_PACKED(PCI0079, VIRTIO_PCI_DEVICE_BLK, test_pci_admin_packed,
                     "Admin queue with packed ring",
                     VIRTIO_SPEC_V1_3, "4.1.4.3.1");

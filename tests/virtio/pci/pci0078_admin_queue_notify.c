/* SPDX-License-Identifier: Apache-2.0 */
/*
 * PCI0078: admin_queue_notify
 *
 * Set up the admin queue, post a descriptor, and write to the
 * notification register for the admin queue index. Spec v1.3
 * 4.1.4.4: the admin queue uses the same notification mechanism
 * as data queues.
 */
#include "virtio/virtio_test.h"

static test_result_t test_pci_admin_queue_notify(struct virtio_dev *dev)
{
    volatile struct virtio_pci_common_cfg *cfg = dev->common;

    if (!virtio_pci_feature_offered(dev, VIRTIO_F_ADMIN_VQ))
        return TEST_SKIP;

    if (dev->common_length < sizeof(*cfg))
        TFAIL("common_length %u too small for admin queue fields",
              dev->common_length);

    /* Reinitialize with ADMIN_VQ so the admin queue can be attached
     * before DRIVER_OK (spec 3.1.1 / 4.1.4.3). */
    if (virtio_pci_init_features(dev, (1ULL << VIRTIO_F_ADMIN_VQ)) < 0)
        TFAIL("device reset or ADMIN_VQ negotiation failed");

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

    struct vring avr;
    uint16_t qsize = max_q < 16 ? max_q : 16;
    if (vring_alloc(&avr, qsize) < 0)
        return TEST_SKIP;
    vring_attach(dev, &avr, admin_idx);

    cfg->device_status |= VIRTIO_STATUS_DRIVER_OK;
    __sync_synchronize();

    /* Just attempt a LIST_QUERY on the admin queue to exercise
     * the notification path. The device may or may not support
     * admin commands, so we accept any completion. */
    struct virtio_admin_cmd *cmd = rig_alloc_pages(1);
    uint8_t *result = rig_alloc_pages(1);

    cmd->opcode = VIRTIO_ADMIN_CMD_LIST_QUERY;
    cmd->group_type = 1;
    cmd->group_member_id = 0;

    vv_desc(&avr, 0, cmd, sizeof(*cmd), VRING_DESC_F_NEXT, 1);
    vv_desc(&avr, 1, result, 64, VRING_DESC_F_WRITE, 0);

    return vv_submit_and_wait(dev, &avr, 0);
}

REGISTER_TEST_DEV_REQUIRES(PCI0078, VIRTIO_PCI_DEVICE_BLK, test_pci_admin_queue_notify,
                  "Notify admin queue and receive completion",
                  VIRTIO_SPEC_V1_3, "4.1.4.4",
                  (1ULL << VIRTIO_F_ADMIN_VQ), 0);

/* SPDX-License-Identifier: Apache-2.0 */
/* N0108: A valid MQ command is acknowledged while RX queue 2 is reset. */
#include "virtio/host_sync.h"

static test_result_t test_net_mq_during_reset(struct virtio_dev *dev,
                                              struct vring *vr)
{
    if (!virtio_pci_feature_offered(dev, VIRTIO_F_RING_RESET) ||
        !virtio_pci_feature_offered(dev, VIRTIO_NET_F_MQ) ||
        !virtio_pci_feature_offered(dev, VIRTIO_NET_F_CTRL_VQ))
        TSKIP("MQ control and RING_RESET are required");
    if (!dev->device_cfg || dev->device_cfg_length < 10)
        TFAIL("MQ queue pair configuration unavailable");
    uint16_t pairs = rig_mmio_read16((const volatile uint8_t *)dev->device_cfg + 8);
    if (pairs < 2 || dev->common->num_queues < 5 || vr->queue <= 2)
        TSKIP("MQ reset requires two queue pairs and a control queue");
    if (vr->size < 4)
        TSKIP("MQ control requires four descriptors");
    dev->common->queue_select = 2;
    __sync_synchronize();
    if (dev->common->queue_size == 0)
        TFAIL("advertised second RX queue is unavailable");
    if (virtio_pci_queue_reset(dev, 2) < 0)
        TFAIL("second RX queue did not reset");

    struct virtio_net_ctrl_hdr *header = rig_alloc_pages(1);
    struct virtio_net_ctrl_mq_pairs *command = rig_alloc_pages(1);
    uint8_t *status = rig_alloc_pages(1);
    header->class = VIRTIO_NET_CTRL_MQ;
    header->command = VIRTIO_NET_CTRL_MQ_VQ_PAIRS_SET;
    command->virtqueue_pairs = 1;
    *status = 0xff;
    vv_desc(vr, 0, header, sizeof(*header), VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, command, sizeof(*command), VRING_DESC_F_NEXT, 2);
    vv_desc(vr, 2, status, 1, VRING_DESC_F_WRITE, 0);
    uint16_t previous = vr->used->idx;
    vring_submit(vr, 0);
    virtio_pci_kick(dev, vr->queue);
    uint32_t length;
    VV_TRY(vv_wait_used_one(vr, previous, 0, &length, vv_host_timeout_ms()));
    if (length != 1 || *status != VIRTIO_NET_OK)
        TFAIL("MQ acknowledgement length %u status %u", length, *status);
    dev->common->queue_select = 2;
    __sync_synchronize();
    if (dev->common->queue_reset != 0 || dev->common->queue_enable != 0)
        TFAIL("MQ command changed the reset state of RX queue 2");
    return TEST_PASS;
}

REGISTER_TEST_Q_REQUIRES(N0108, VIRTIO_PCI_DEVICE_NET, test_net_mq_during_reset,
                         "MQ command is acknowledged with RX queue 2 reset",
                         VIRTIO_SPEC_V1_3, "5.1.6.5.5", VV_QUEUE_LAST,
                         (1ULL << VIRTIO_F_RING_RESET) |
                         (1ULL << VIRTIO_NET_F_MQ) |
                         (1ULL << VIRTIO_NET_F_CTRL_VQ), 5);

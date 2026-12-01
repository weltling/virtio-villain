/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0077: net_ctrl_mq_pairs
 *
 * Send VIRTIO_NET_CTRL_MQ VQ_PAIRS_SET to configure multi-queue.
 * Spec 5.1.6.5.5: The driver uses this command to set the number
 * of active queue pairs for multiqueue operation.
 */
#include "villain/virtio_test.h"

static test_result_t test_net_ctrl_mq_pairs(struct virtio_dev *dev,
                                            struct vring *vr)
{
    if (!virtio_pci_feature_offered(dev, VIRTIO_NET_F_CTRL_VQ) ||
        !virtio_pci_feature_offered(dev, VIRTIO_NET_F_MQ))
        return TEST_SKIP;

    struct virtio_net_ctrl_hdr *hdr = rig_alloc_pages(1);
    struct virtio_net_ctrl_mq *mq = rig_alloc_pages(1);
    uint8_t *ack = rig_alloc_pages(1);

    hdr->class = VIRTIO_NET_CTRL_MQ;
    hdr->command = VIRTIO_NET_CTRL_MQ_VQ_PAIRS_SET;
    mq->virtqueue_pairs = 1;  /* Set to 1 pair (minimum valid) */
    *ack = 0xFF;

    vv_desc(vr, 0, hdr, sizeof(*hdr), VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, mq, sizeof(*mq), VRING_DESC_F_NEXT, 2);
    vv_desc(vr, 2, ack, 1, VRING_DESC_F_WRITE, 0);

    VV_TRY(vv_submit_and_wait(dev, vr, 0));

    if (*ack != VIRTIO_NET_OK)
        TFAIL("ack %u, expected VIRTIO_NET_OK (0)", *ack);

    return TEST_PASS;
}

REGISTER_TEST_Q_REQUIRES(N0077, VIRTIO_PCI_DEVICE_NET, test_net_ctrl_mq_pairs,
              "Control VQ: set multiqueue pairs",
              VIRTIO_SPEC_V1_2, "5.1.6.5.5", VV_QUEUE_LAST,
              (1ULL << VIRTIO_NET_F_CTRL_VQ) |
              (1ULL << VIRTIO_NET_F_MQ), 0);

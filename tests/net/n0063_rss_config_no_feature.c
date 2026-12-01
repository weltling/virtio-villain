/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0063: CTRL_MQ RSS_CONFIG without VIRTIO_NET_F_RSS
 *
 * Spec 5.1.6.5.7.2: "A driver MUST NOT send the
 * VIRTIO_NET_CTRL_MQ_RSS_CONFIG command if the feature
 * VIRTIO_NET_F_RSS has not been negotiated."
 *
 * Send RSS_CONFIG without negotiating VIRTIO_NET_F_RSS.
 */
#include "villain/virtio_test.h"

static test_result_t test_rss_config_no_feature(struct virtio_dev *dev,
                                                struct vring *vr)
{
    if (!virtio_pci_feature_offered(dev, VIRTIO_NET_F_CTRL_VQ))
        return TEST_SKIP;

    struct virtio_net_ctrl_hdr *ctrl = rig_alloc_pages(1);
    struct virtio_net_rss_config *rss = rig_alloc_pages(1);
    uint8_t *ack = rig_alloc_pages(1);

    ctrl->class = VIRTIO_NET_CTRL_MQ;
    ctrl->command = VIRTIO_NET_CTRL_MQ_RSS_CONFIG;

    rss->hash_types = 0x1; /* some hash type */
    rss->indirection_table_mask = 0;
    rss->unclassified_queue = 0;
    rss->indirection_table[0] = 0;
    rss->max_tx_vq = 0;
    rss->hash_key_length = 40;
    memset(rss->hash_key_data, 0xAB, 40);

    *ack = 0xFF;

    vv_desc(vr, 0, ctrl, sizeof(*ctrl), VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, rss, sizeof(*rss), VRING_DESC_F_NEXT, 2);
    vv_desc(vr, 2, ack, 1, VRING_DESC_F_WRITE, 0);

    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST_Q_REQUIRES(N0063, VIRTIO_PCI_DEVICE_NET, test_rss_config_no_feature,
              "CTRL_MQ RSS_CONFIG without VIRTIO_NET_F_RSS negotiated",
              VIRTIO_SPEC_V1_2, "5.1.6.5.7", VV_QUEUE_LAST,
              (1ULL << VIRTIO_NET_F_CTRL_VQ), 0);

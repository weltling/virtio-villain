/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0072: net_rss_indirection_overflow
 *
 * Submit RSS config with indirection_table_mask pointing beyond table
 * size. Tests that the device rejects invalid RSS configuration.
 */
#include "villain/virtio_test.h"

static test_result_t test_net_rss_overflow(struct virtio_dev *dev)
{
    volatile struct virtio_pci_common_cfg *cfg = dev->common;

    /* Need ctrl queue */
    if (cfg->num_queues < 3)
        return TEST_SKIP;

    struct vring ctrlvr;
    vring_alloc(&ctrlvr, 16);
    vring_attach(dev, &ctrlvr, 2);

    /* Ctrl header */
    struct virtio_net_ctrl_hdr *ctrl = rig_alloc_pages(1);
    ctrl->class = VIRTIO_NET_CTRL_MQ;
    ctrl->command = VIRTIO_NET_CTRL_MQ_RSS_CONFIG;

    /* RSS config with oversized mask */
    struct virtio_net_rss_config *rss = rig_alloc_pages(1);
    rss->hash_types = 0x1; /* some hash type */
    rss->indirection_table_mask = 0xFFFF; /* way beyond table size */
    rss->unclassified_queue = 0;
    rss->indirection_table[0] = 0;
    rss->max_tx_vq = 1;
    rss->hash_key_length = 40;
    memset(rss->hash_key_data, 0x6d, 40);

    uint8_t *ack = rig_alloc_pages(1);
    *ack = 0xFF;

    vv_desc(&ctrlvr, 0, ctrl, sizeof(*ctrl), VRING_DESC_F_NEXT, 1);
    vv_desc(&ctrlvr, 1, rss, sizeof(*rss), VRING_DESC_F_NEXT, 2);
    vv_desc(&ctrlvr, 2, ack, 1, VRING_DESC_F_WRITE, 0);
    vring_raw_set_avail(&ctrlvr, 0, 0);
    vring_raw_set_avail_idx(&ctrlvr, 1);

    return vv_kick_and_wait(dev, &ctrlvr, 2, VV_TIMEOUT_MS);
}

REGISTER_TEST_DEV_REQUIRES(N0072, VIRTIO_PCI_DEVICE_NET, test_net_rss_overflow,
                  "RSS indirection_table_mask beyond table size",
                  VIRTIO_SPEC_V1_2, "5.1.6.5.8",
                  0, 3);

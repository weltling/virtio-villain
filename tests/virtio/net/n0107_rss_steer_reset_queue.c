/* SPDX-License-Identifier: Apache-2.0 */
/* N0107: RSS traffic must not access reclaimed RX queue resources. */
#include "virtio/net_lifecycle_helpers.h"

static test_result_t configure_rss(struct virtio_dev *dev, struct vring *ctrl)
{
    struct virtio_net_ctrl_hdr *header = rig_alloc_pages(1);
    struct virtio_net_rss_config *rss = rig_alloc_pages(1);
    uint8_t *status = rig_alloc_pages(1);
    header->class = VIRTIO_NET_CTRL_MQ;
    header->command = VIRTIO_NET_CTRL_MQ_RSS_CONFIG;
    rss->max_tx_vq = 1;
    rss->hash_key_length = sizeof(rss->hash_key_data);
    memset(rss->hash_key_data, 0x6d, sizeof(rss->hash_key_data));
    *status = 0xff;
    vv_desc(ctrl, 0, header, sizeof(*header), VRING_DESC_F_NEXT, 1);
    vv_desc(ctrl, 1, rss, sizeof(*rss), VRING_DESC_F_NEXT, 2);
    vv_desc(ctrl, 2, status, 1, VRING_DESC_F_WRITE, 0);
    uint16_t previous = ctrl->used->idx;
    vring_submit(ctrl, 0);
    virtio_pci_kick(dev, ctrl->queue);
    uint32_t length;
    VV_TRY(vv_wait_used_one(ctrl, previous, 0, &length, vv_host_timeout_ms()));
    if (length != 1 || *status != VIRTIO_NET_OK)
        TFAIL("RSS acknowledgement length %u status %u", length, *status);
    return TEST_PASS;
}

static test_result_t check(struct virtio_dev *dev, struct vring *ctrl,
                           struct vv_host_sync *sync)
{
    VV_TRY(vv_host_sync_wait(sync, "vv-n0107-start", NULL, NULL));
    dev->common->queue_select = 0;
    __sync_synchronize();
    if (dev->common->queue_size < 4 || ctrl->size < 4)
        TSKIP("RSS reset requires four descriptors per queue");
    if (virtio_pci_queue_reset(dev, 0) < 0)
        TFAIL("RX queue did not reset during setup");
    struct vring rx;
    vring_alloc(&rx, 4);
    vring_attach(dev, &rx, 0);
    VV_TRY(configure_rss(dev, ctrl));

    uint8_t *first = rig_alloc_pages(1);
    uint8_t *pending = rig_alloc_pages(1);
    net_lifecycle_rx_post(dev, &rx, 0, first);
    puts("vv-n0107-first-ready");
    fflush(stdout);
    VV_TRY(net_lifecycle_receive(&rx, 0, 0, first, 1));
    net_lifecycle_rx_post(dev, &rx, 1, pending);
    if (virtio_pci_queue_reset(dev, 0) < 0)
        TFAIL("RSS destination RX queue did not reset");
    memset(first, 0xa5, PAGE_SIZE);
    memset(pending, 0xa5, PAGE_SIZE);
    memset(rx.used, 0xa5, PAGE_SIZE);
    __sync_synchronize();
    puts("vv-n0107-reset-ready");
    fflush(stdout);
    VV_TRY(vv_host_sync_wait(sync, "vv-n0107-injected", NULL, NULL));
    for (int elapsed = 0; elapsed < vv_host_timeout_ms() / 10; elapsed++) {
        VV_TRY(net_lifecycle_reclaimed(first));
        VV_TRY(net_lifecycle_reclaimed(pending));
        VV_TRY(net_lifecycle_reclaimed((const uint8_t *)rx.used));
        usleep(1000);
    }
    puts("vv-n0107-checked");
    fflush(stdout);
    VV_TRY(vv_host_sync_wait(sync, "vv-n0107-verified", NULL, NULL));
    VV_TRY(net_lifecycle_reclaimed(first));
    VV_TRY(net_lifecycle_reclaimed(pending));
    return net_lifecycle_reclaimed((const uint8_t *)rx.used);
}

static test_result_t test_net_rss_reset_queue(struct virtio_dev *dev,
                                              struct vring *ctrl)
{
    if (!virtio_pci_feature_offered(dev, VIRTIO_F_RING_RESET) ||
        !virtio_pci_feature_offered(dev, VIRTIO_NET_F_RSS) ||
        !virtio_pci_feature_offered(dev, VIRTIO_NET_F_CTRL_VQ))
        TSKIP("RSS control and RING_RESET are required");
    struct vv_host_sync sync = {0};
    test_result_t result = vv_host_sync_open(&sync);
    if (result == TEST_PASS)
        result = check(dev, ctrl, &sync);
    test_result_t cleanup = vv_host_sync_close(&sync);
    return result == TEST_PASS ? cleanup : result;
}

REGISTER_TEST_Q_REQUIRES(N0107, VIRTIO_PCI_DEVICE_NET, test_net_rss_reset_queue,
                         "RSS traffic leaves reset RX queue resources untouched",
                         VIRTIO_SPEC_V1_3, "5.1.6.5.7", VV_QUEUE_LAST,
                         (1ULL << VIRTIO_NET_F_CTRL_VQ) |
                         (1ULL << VIRTIO_NET_F_RSS) |
                         (1ULL << VIRTIO_F_RING_RESET), 3);

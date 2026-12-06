/* SPDX-License-Identifier: Apache-2.0 */
/*
 * S0066: A queue re-enabled with a smaller size wraps at the new size.
 * Spec 2.6.1.2.1 requires the device to observe changed queue settings.
 */
#include "virtio/host_sync.h"

static test_result_t test_ring_reset_new_size(struct virtio_dev *dev,
                                              struct vring *vr)
{
    if (!virtio_pci_feature_offered(dev, VIRTIO_F_RING_RESET))
        TSKIP("RING_RESET unavailable");
    if (vr->size < 8)
        TSKIP("queue resize requires eight entries");
    struct vv_host_sync reference = {0};
    VV_TRY(vv_host_sync_use(&reference, dev, NULL, vr));
    VV_TRY(vv_host_sync_read(&reference, 1));

    uint16_t size = vr->size / 2;
    if (virtio_pci_queue_reset(dev, vr->queue) < 0)
        TFAIL("block queue did not reset");
    struct vring resized;
    vring_alloc(&resized, size);
    /* A device that kept the old size would read these invalid heads. */
    for (uint16_t slot = size; slot < vr->size; slot++)
        resized.avail->ring[slot] = 0x7fff;
    vring_attach(dev, &resized, vr->queue);
    dev->common->queue_select = vr->queue;
    __sync_synchronize();
    if (dev->common->queue_size != size || dev->common->queue_enable != 1)
        TFAIL("re-enabled queue size %u enable %u, expected size %u",
              dev->common->queue_size, dev->common->queue_enable, size);

    struct virtio_blk_outhdr *headers[2];
    uint8_t *data[2], *status[2];
    for (uint16_t chain = 0; chain < 2; chain++) {
        uint16_t head = chain * 3;
        headers[chain] = blk_hdr(VIRTIO_BLK_T_IN, 1);
        data[chain] = rig_alloc_pages(1);
        status[chain] = rig_alloc_pages(1);
        vv_desc(&resized, head, headers[chain], sizeof(*headers[chain]),
                VRING_DESC_F_NEXT, head + 1);
        vv_desc(&resized, head + 1, data[chain], 512,
                VRING_DESC_F_NEXT | VRING_DESC_F_WRITE, head + 2);
        vv_desc(&resized, head + 2, status[chain], 1, VRING_DESC_F_WRITE, 0);
    }
    for (uint16_t request = 0; request < 2 * size + 1; request++) {
        uint16_t chain = request % 2;
        uint16_t head = chain * 3;
        memset(data[chain], 0xa5, 512);
        *status[chain] = 0xff;
        resized.used->ring[request % size] =
            (struct vring_used_elem){ .id = 0xffff, .len = 0 };
        vring_submit(&resized, head);
        virtio_pci_kick(dev, resized.queue);
        uint32_t len;
        VV_TRY(vv_wait_used_one(&resized, request, head, &len,
                                vv_host_timeout_ms()));
        if (len != 513 || *status[chain] != VIRTIO_BLK_S_OK)
            TFAIL("request %u length %u status %u", request, len, *status[chain]);
        if (memcmp(data[chain], reference.data, 512))
            TFAIL("request %u returned different sector data", request);
    }
    return TEST_PASS;
}

REGISTER_TEST_REQUIRES(S0066, VIRTIO_PCI_DEVICE_BLK, test_ring_reset_new_size,
                       "queue re-enabled with a smaller size wraps correctly",
                       VIRTIO_SPEC_V1_3, "2.6.1",
                       1ULL << VIRTIO_F_RING_RESET, 1);

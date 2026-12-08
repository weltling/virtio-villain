/* SPDX-License-Identifier: Apache-2.0 */
/*
 * T0075: desc_unmap_after_submit
 *
 * Submit a valid descriptor, then immediately zero out the data
 * buffer's backing memory (simulating an unmap/free while DMA is
 * in-flight). Tests device resilience to early buffer reclamation.
 */
#include "virtio/virtio_test.h"

static test_result_t test_desc_unmap_after_submit(struct virtio_dev *dev,
                                                  struct vring *vr)
{
    struct virtio_blk_outhdr *hdr = blk_hdr(VIRTIO_BLK_T_IN, 0);
    uint8_t *data = rig_alloc_pages(1);
    uint8_t *status = rig_alloc_pages(1);

    *status = 0xFF;

    vv_desc(vr, 0, hdr, sizeof(*hdr), VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, data, 512, VRING_DESC_F_NEXT | VRING_DESC_F_WRITE, 2);
    vv_desc(vr, 2, status, 1, VRING_DESC_F_WRITE, 0);

    /* Capture used->idx baseline before publishing and kicking so fast
     * or synchronous completions are not missed. */
    uint16_t before = vr->used->idx;
    __sync_synchronize();

    vring_submit(vr, 0);

    /* Kick, then immediately poison the data buffer */
    __sync_synchronize();
    virtio_pci_kick(dev, vr->queue);
    memset(data, 0xDE, 4096);  /* simulate unmap / overwrite */
    __sync_synchronize();

    /* Wait for completion */
    int elapsed = 0;
    int step = 10000;
    while (elapsed < VV_TIMEOUT_MS * 1000) {
        usleep(step);
        __sync_synchronize();
        if (vr->used->idx != before)
            return TEST_PASS;
        elapsed += step;
    }
    volatile struct virtio_pci_common_cfg *cfg = dev->common;
    __sync_synchronize();
    uint8_t st = cfg->device_status;
    if (st == 0)
        TWEDGED("st == 0");
    TREJECT("no device response within timeout");
}

REGISTER_TEST(T0075, VIRTIO_PCI_DEVICE_BLK, test_desc_unmap_after_submit,
              "Data buffer zeroed immediately after kick (unmap race)",
              VIRTIO_SPEC_V1_2, "2.7.5");

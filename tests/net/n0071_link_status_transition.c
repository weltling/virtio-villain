/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0071: net_link_status_transition
 *
 * Read VIRTIO_NET_S_LINK_UP from config, then submit TX.
 * Tests that device behavior is consistent with link status -
 * TX should succeed if link is up.
 */
#include "villain/virtio_test.h"

static test_result_t test_net_link_status(struct virtio_dev *dev)
{
    /* Read link status from device config */
    volatile struct virtio_net_config *netcfg =
        (volatile struct virtio_net_config *)dev->device_cfg;

    __sync_synchronize();
    uint16_t status = netcfg->status;

    if (!(status & VIRTIO_NET_S_LINK_UP))
        return TEST_SKIP;

    /* Link is up, submit a TX packet */
    struct vring txvr;
    vring_alloc(&txvr, 16);
    vring_attach(dev, &txvr, 1);

    struct virtio_net_hdr *hdr = rig_alloc_pages(1);
    uint8_t *frame = rig_alloc_pages(1);

    memset(frame, 0xFF, 6);       /* dst broadcast */
    memset(frame + 6, 0x02, 6);   /* src */
    frame[12] = 0x08; frame[13] = 0x00;
    memset(frame + 14, 0x77, 46); /* payload */

    vv_desc(&txvr, 0, hdr, sizeof(*hdr), VRING_DESC_F_NEXT, 1);
    vv_desc(&txvr, 1, frame, 60, 0, 0);
    vring_raw_set_avail(&txvr, 0, 0);
    vring_raw_set_avail_idx(&txvr, 1);

    return vv_kick_and_wait(dev, &txvr, 1, VV_TIMEOUT_MS);
}

REGISTER_TEST_DEV(N0071, VIRTIO_PCI_DEVICE_NET, test_net_link_status,
                  "TX after verifying link status is up",
                  VIRTIO_SPEC_V1_2, "5.1.6");

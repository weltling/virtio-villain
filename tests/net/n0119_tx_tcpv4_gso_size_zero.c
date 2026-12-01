/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0119: TX with GSO_TCPV4 and gso_size = 0.
 *
 * Spec 5.1.6.2.3: gso_size carries the segment size for GSO.
 * Submit a TX packet declaring VIRTIO_NET_HDR_GSO_TCPV4 with
 * gso_size = 0. A zero segment size is invalid and a naive
 * segmenter that divides payload length by gso_size will hit a
 * division by zero. The device must reject the frame rather
 * than crashing.
 */
#include "villain/virtio_test.h"

static test_result_t test_net_tx_tcpv4_gso_zero(struct virtio_dev *dev,
                                                struct vring *vr)
{
    uint8_t *pkt = rig_alloc_pages(1);
    struct virtio_net_hdr_mrg *h = (struct virtio_net_hdr_mrg *)pkt;

    memset(pkt, 0, 4096);
    h->flags    = VIRTIO_NET_HDR_F_NEEDS_CSUM;
    h->gso_type = VIRTIO_NET_HDR_GSO_TCPV4;
    h->hdr_len  = 54;
    h->gso_size = 0;
    h->csum_start  = 34;
    h->csum_offset = 16;

    memset(pkt + sizeof(*h), 0xCC, 2048);

    vv_desc(vr, 0, pkt, sizeof(*h) + 2048, 0, 0);
    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST_Q(N0119, VIRTIO_PCI_DEVICE_NET, test_net_tx_tcpv4_gso_zero,
                "TX GSO_TCPV4 with gso_size = 0",
                VIRTIO_SPEC_V1_2, "5.1.6.2.3", 1);

/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0088: net_tx_uso4_no_feature
 *
 * Submit a TX packet whose virtio_net_hdr advertises a USOv4
 * gso_type (5). The harness never negotiates GUEST_USO4 or
 * HOST_USO. Spec 5.1.6.2 says the host must reject a USO TX
 * frame in this case without crashing.
 */
#include "villain/virtio_test.h"

static test_result_t test_net_tx_uso4_no_feature(struct virtio_dev *dev,
                                                 struct vring *vr)
{
    uint8_t *pkt = rig_alloc_pages(1);
    struct virtio_net_hdr_mrg *h = (void *)pkt;

    h->flags = 0;
    h->gso_type = VIRTIO_NET_HDR_GSO_UDP_L4;
    h->hdr_len = 42;
    h->gso_size = 1400;
    h->csum_start = 0;
    h->csum_offset = 0;
    h->num_buffers = 0;

    memset(pkt + sizeof(*h), 0x77, 60);

    vv_desc(vr, 0, pkt, sizeof(*h) + 60, 0, 0);
    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST_Q(N0088, VIRTIO_PCI_DEVICE_NET, test_net_tx_uso4_no_feature,
                "TX with USOv4 gso_type without USO feature negotiated",
                VIRTIO_SPEC_V1_3, "5.1.6.2", 1);

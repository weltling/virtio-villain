/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0132: net_tx_all_hdr_flags
 *
 * Transmit a packet with all known header flags set simultaneously
 * (NEEDS_CSUM | DATA_VALID | RSC_INFO). This is an illegal combination
 * per spec 5.1.6.2 since NEEDS_CSUM and DATA_VALID are mutually
 * exclusive. The device must handle it gracefully without crashing.
 */
#include "villain/virtio_test.h"

static test_result_t test_net_tx_all_flags(struct virtio_dev *dev,
                                           struct vring *vr)
{
    struct virtio_net_hdr *hdr = rig_alloc_pages(1);
    uint8_t *payload = rig_alloc_pages(1);

    /* Set all known flags (mutually exclusive combo) */
    hdr->flags = VIRTIO_NET_HDR_F_NEEDS_CSUM |
                 VIRTIO_NET_HDR_F_DATA_VALID |
                 VIRTIO_NET_HDR_F_RSC_INFO;
    hdr->gso_type = VIRTIO_NET_HDR_GSO_NONE;
    hdr->hdr_len = 0;
    hdr->gso_size = 0;
    hdr->csum_start = 0;
    hdr->csum_offset = 0;

    /* Minimal Ethernet frame */
    memset(payload, 0xFF, 6);  /* dst MAC broadcast */
    memset(payload + 6, 0x01, 6);  /* src MAC */
    payload[12] = 0x08; payload[13] = 0x00; /* EtherType IPv4 */
    memset(payload + 14, 0, 46); /* pad to minimum frame */

    vv_desc(vr, 0, hdr, sizeof(*hdr), VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, payload, 60, 0, 0);

    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST(N0132, VIRTIO_PCI_DEVICE_NET, test_net_tx_all_flags,
              "TX with all header flags set (illegal combination)",
              VIRTIO_SPEC_V1_2, "5.1.6.2");

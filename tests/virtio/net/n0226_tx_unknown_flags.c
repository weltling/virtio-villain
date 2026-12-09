/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0226: Unknown TX header flags leave the frame unchanged.
 *
 * Spec 5.1.6.2.2: the device MUST ignore flag bits that it does not
 * recognize, and without VIRTIO_NET_HDR_F_NEEDS_CSUM it MUST NOT use
 * csum_start and csum_offset. Set the undefined flag bits 3 to 7 and
 * point the checksum fields into the frame. The host must capture the
 * frame exactly as the guest wrote it.
 */
#include "virtio/net_tx_helpers.h"

static test_result_t check(struct virtio_dev *dev, struct vring *vr,
                           struct vv_host_sync *sync)
{
    struct virtio_net_hdr_mrg header = {
        .flags = 0xf8, .csum_start = 14, .csum_offset = 6,
    };
    return net_tx_with_header(dev, vr, sync, "n0226", &header, 64);
}

static test_result_t test(struct virtio_dev *dev, struct vring *vr)
{
    return net_rx_with_sync(dev, vr, check);
}

REGISTER_TEST_Q_REQUIRES(N0226, VIRTIO_PCI_DEVICE_NET, test,
                         "Unknown TX header flags leave the frame unchanged",
                         VIRTIO_SPEC_V1_3, "5.1.6.2.2", 1,
                         1ULL << VIRTIO_F_VERSION_1, 2);

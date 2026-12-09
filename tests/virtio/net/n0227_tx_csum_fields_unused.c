/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0227: Checksum fields without NEEDS_CSUM leave the frame unchanged.
 *
 * Spec 5.1.6.2.2: if VIRTIO_NET_HDR_F_NEEDS_CSUM is not set, the
 * device MUST NOT use csum_start and csum_offset. Negotiate
 * VIRTIO_NET_F_CSUM, clear the flag and point the fields into the
 * payload. The host must capture the frame exactly as written.
 */
#include "virtio/net_tx_helpers.h"
#include "virtio/feature_subset.h"

#define FEATURES ((1ULL << VIRTIO_F_VERSION_1) | \
                  (1ULL << VIRTIO_NET_F_CSUM))

static test_result_t check(struct virtio_dev *dev, struct vring *vr,
                           struct vv_host_sync *sync)
{
    struct virtio_net_hdr_mrg header = { .csum_start = 24, .csum_offset = 8 };
    return net_tx_with_header(dev, vr, sync, "n0227", &header, 64);
}

static test_result_t test(struct virtio_dev *dev, struct vring *vr)
{
    if ((vv_offered_features(dev) & FEATURES) != FEATURES)
        TSKIP("device does not offer the offload features");
    return net_rx_with_sync(dev, vr, check);
}

REGISTER_TEST_Q_REQUIRES(N0227, VIRTIO_PCI_DEVICE_NET, test,
                         "Checksum fields without NEEDS_CSUM are unused",
                         VIRTIO_SPEC_V1_3, "5.1.6.2.2", 1,
                         FEATURES, 2);

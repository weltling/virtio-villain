/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0228: A wrong hdr_len without GSO leaves the frame unchanged.
 *
 * Spec 5.1.6.2.2: with a segmentation offload negotiated and gso_type
 * VIRTIO_NET_HDR_GSO_NONE, the device MAY use hdr_len only as a hint
 * and MUST NOT rely on it being correct. Negotiate HOST_TSO4, send a
 * frame with hdr_len 0xffff and require the exact frame on the host.
 */
#include "virtio/net_tx_helpers.h"
#include "virtio/feature_subset.h"

#define FEATURES ((1ULL << VIRTIO_F_VERSION_1) | \
                  (1ULL << VIRTIO_NET_F_CSUM) | \
                  (1ULL << VIRTIO_NET_F_HOST_TSO4))

static test_result_t check(struct virtio_dev *dev, struct vring *vr,
                           struct vv_host_sync *sync)
{
    struct virtio_net_hdr_mrg header = { .hdr_len = 0xffff };
    return net_tx_with_header(dev, vr, sync, "n0228", &header, 64);
}

static test_result_t test(struct virtio_dev *dev, struct vring *vr)
{
    if ((vv_offered_features(dev) & FEATURES) != FEATURES)
        TSKIP("device does not offer the offload features");
    return net_rx_with_sync(dev, vr, check);
}

REGISTER_TEST_Q_REQUIRES(N0228, VIRTIO_PCI_DEVICE_NET, test,
                         "Wrong hdr_len without GSO leaves the frame unchanged",
                         VIRTIO_SPEC_V1_3, "5.1.6.2.2", 1,
                         FEATURES, 2);

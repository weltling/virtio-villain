/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0238: Partial UDP checksum is completed on the wire.
 *
 * Negotiate VIRTIO_NET_F_CSUM and send an IPv4 UDP frame with
 * NEEDS_CSUM, the pseudo header sum in the checksum field and
 * csum_start and csum_offset at the UDP checksum. Spec 5.1.6.2: the
 * device places the ones complement checksum from csum_start at
 * csum_offset. The host requires a valid checksum and the payload.
 */
#include "virtio/net_offload_helpers.h"
#include "virtio/feature_subset.h"

#define FEATURES ((1ULL << VIRTIO_F_VERSION_1) | \
                  (1ULL << VIRTIO_NET_F_CSUM))

static test_result_t check(struct virtio_dev *dev, struct vring *vr,
                           struct vv_host_sync *sync)
{
    uint8_t *packet = rig_alloc_pages(2);
    struct virtio_net_hdr_mrg header;
    uint32_t frame = net_offload_frame(packet, 0, 0, 100, &header);
    return net_offload_send(dev, vr, sync, "n0238", packet, &header, frame);
}

static test_result_t test(struct virtio_dev *dev, struct vring *vr)
{
    if ((vv_offered_features(dev) & FEATURES) != FEATURES)
        TSKIP("device does not offer the offload features");
    return net_rx_with_sync(dev, vr, check);
}

REGISTER_TEST_Q_REQUIRES(N0238, VIRTIO_PCI_DEVICE_NET, test,
                         "Partial UDP checksum is completed on the wire",
                         VIRTIO_SPEC_V1_3, "5.1.6.2", 1,
                         FEATURES, 2);

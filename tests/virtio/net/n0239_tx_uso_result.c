/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0239: USO splits a UDP frame into valid datagrams.
 *
 * Negotiate VIRTIO_NET_F_HOST_USO and send a 3000 byte IPv4 UDP payload
 * with gso_type UDP_L4 and gso_size 1000. Spec 5.1.6.2: the metadata
 * tells the device how to replicate the header and cut the packet. The
 * host requires datagrams of at most 1000 bytes with valid headers and
 * checksums that carry the payload in order.
 */
#include "virtio/net_offload_helpers.h"
#include "virtio/feature_subset.h"

#define FEATURES ((1ULL << VIRTIO_F_VERSION_1) | \
                  (1ULL << VIRTIO_NET_F_CSUM) | \
                  (1ULL << VIRTIO_NET_F_HOST_USO))

static test_result_t check(struct virtio_dev *dev, struct vring *vr,
                           struct vv_host_sync *sync)
{
    uint8_t *packet = rig_alloc_pages(2);
    struct virtio_net_hdr_mrg header;
    uint32_t frame = net_offload_frame(packet, 0, 0, 3000, &header);
    header.gso_type = VIRTIO_NET_HDR_GSO_UDP_L4;
    header.gso_size = 1000;
    header.hdr_len = 42;
    return net_offload_send(dev, vr, sync, "n0239", packet, &header, frame);
}

static test_result_t test(struct virtio_dev *dev, struct vring *vr)
{
    if ((vv_offered_features(dev) & FEATURES) != FEATURES)
        TSKIP("device does not offer the offload features");
    return net_rx_with_sync(dev, vr, check);
}

REGISTER_TEST_Q_REQUIRES(N0239, VIRTIO_PCI_DEVICE_NET, test,
                         "USO splits a UDP frame into valid datagrams",
                         VIRTIO_SPEC_V1_3, "5.1.6.2", 1,
                         FEATURES, 2);

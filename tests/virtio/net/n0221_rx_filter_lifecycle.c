/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0221: The device address and receive filter set through the control
 * queue survive a host pause and an actual state restoration. With
 * promiscuous mode off and an empty MAC table, a frame for another
 * unicast address is dropped and a frame for the device address is
 * received. Spec 5.1.6.5.1 and 5.1.6.5.2 define this filtering.
 */
#include "virtio/net_rx_helpers.h"

static const uint8_t address[6] = {0x02, 0x56, 0x56, 0x56, 0x56, 0x01};

static test_result_t command(struct virtio_dev *dev, struct vring *ctrl,
                             uint8_t class, uint8_t code,
                             const void *data, uint32_t length)
{
    struct virtio_net_ctrl_hdr *header = rig_alloc_pages(1);
    uint8_t *payload = rig_alloc_pages(1);
    uint8_t *status = rig_alloc_pages(1);
    header->class = class;
    header->command = code;
    memcpy(payload, data, length);
    *status = 0xff;
    vv_desc(ctrl, 0, header, sizeof(*header), VRING_DESC_F_NEXT, 1);
    vv_desc(ctrl, 1, payload, length, VRING_DESC_F_NEXT, 2);
    vv_desc(ctrl, 2, status, 1, VRING_DESC_F_WRITE, 0);
    uint16_t previous = ctrl->used->idx;
    vring_submit(ctrl, 0);
    virtio_pci_kick(dev, ctrl->queue);
    uint32_t used;
    VV_TRY(vv_wait_used_one(ctrl, previous, 0, &used, vv_host_timeout_ms()));
    if (used != 1 || *status != VIRTIO_NET_OK)
        TFAIL("control class %u command %u length %u status %u",
              class, code, used, *status);
    return TEST_PASS;
}

static test_result_t filter(struct virtio_dev *dev, struct vring *rx,
                            unsigned phase)
{
    static const uint32_t lens[] = {1526};
    struct net_rx_segment segment;
    net_rx_segments_alloc(&segment, lens, 1);
    uint16_t previous = rx->used->idx;
    uint16_t head = previous % rx->size;
    vv_desc(rx, head, segment.page, segment.len, VRING_DESC_F_WRITE, 0);
    vring_submit(rx, head);
    virtio_pci_kick(dev, rx->queue);
    printf("vv-n0221-phase-%u-ready\n", phase);
    fflush(stdout);
    return net_rx_receive_chain(rx, previous, head, &segment, 1, phase, 0);
}

static test_result_t check(struct virtio_dev *dev, struct vring *rx,
                           struct vring *ctrl, struct vv_host_sync *sync)
{
    VV_TRY(vv_host_sync_wait(sync, "vv-n0221-start", NULL, NULL));
    static const uint8_t off = 0;
    static const uint32_t empty[2] = {0, 0};
    VV_TRY(command(dev, ctrl, VIRTIO_NET_CTRL_MAC,
                   VIRTIO_NET_CTRL_MAC_ADDR_SET, address, sizeof(address)));
    VV_TRY(command(dev, ctrl, VIRTIO_NET_CTRL_RX,
                   VIRTIO_NET_CTRL_RX_PROMISC, &off, 1));
    VV_TRY(command(dev, ctrl, VIRTIO_NET_CTRL_RX,
                   VIRTIO_NET_CTRL_RX_ALLMULTI, &off, 1));
    VV_TRY(command(dev, ctrl, VIRTIO_NET_CTRL_MAC,
                   VIRTIO_NET_CTRL_MAC_TABLE_SET, empty, sizeof(empty)));
    VV_TRY(filter(dev, rx, 1));

    puts("vv-n0221-pause-ready");
    fflush(stdout);
    VV_TRY(vv_host_sync_wait(sync, "vv-n0221-resumed", NULL, NULL));
    VV_TRY(filter(dev, rx, 2));

    puts("vv-n0221-restore-ready");
    fflush(stdout);
    unsigned matched;
    VV_TRY(vv_host_sync_wait(sync, "vv-n0221-saved", "vv-n0221-restored",
                             &matched));
    if (matched == 0) {
        puts("vv-n0221-mutated");
        fflush(stdout);
        VV_TRY(vv_host_sync_wait(sync, "vv-n0221-restored", NULL, NULL));
        TFAIL("snapshot load did not restore guest execution state");
    }
    return filter(dev, rx, 3);
}

static test_result_t test(struct virtio_dev *dev, struct vring *rx,
                          struct vring *ctrl)
{
    if (!virtio_pci_feature_offered(dev, VIRTIO_NET_F_CTRL_RX) ||
        !virtio_pci_feature_offered(dev, VIRTIO_NET_F_CTRL_MAC_ADDR))
        TSKIP("receive filter control is unavailable");
    if (rx->queue != 0 || ctrl->size < 3)
        TSKIP("receiveq1 and the control queue are unavailable");
    struct vv_host_sync sync;
    test_result_t result = vv_host_sync_open(&sync);
    if (result == TEST_PASS)
        result = check(dev, rx, ctrl, &sync);
    if (vv_host_sync_close(&sync) != TEST_PASS)
        result = TEST_FAIL;
    return result;
}

REGISTER_TEST_DUAL_Q_REQUIRES(N0221, VIRTIO_PCI_DEVICE_NET, test,
                              "RX filter survives pause and restore",
                              VIRTIO_SPEC_V1_2, "5.1.6.5.1", 0,
                              (1ULL << VIRTIO_F_VERSION_1) |
                              (1ULL << VIRTIO_NET_F_CTRL_VQ) |
                              (1ULL << VIRTIO_NET_F_CTRL_RX) |
                              (1ULL << VIRTIO_NET_F_CTRL_MAC_ADDR), 3);

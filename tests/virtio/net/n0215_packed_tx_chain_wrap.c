/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0215: A packed TX chain crosses the ring end and flips the wrap
 * counter between its descriptors. The header and the frame are split
 * across descriptors. Spec 2.8.6 chains descriptors with the NEXT flag
 * and skips the used position past the whole chain.
 */
#include "virtio/net_tx_helpers.h"

#define FRAME 60

static test_result_t send(struct virtio_dev *dev, struct vring_packed *vr,
                          const uint32_t *lens, unsigned count, uint16_t number)
{
    uint8_t *packet = net_tx_packet(number, FRAME);
    struct vring_packed_desc descriptors[4];
    uint32_t offset = 0;
    for (unsigned i = 0; i < count; i++) {
        descriptors[i] = (struct vring_packed_desc){
            .addr = rig_virt_to_phys(packet + offset),
            .len = lens[i],
            .flags = i + 1 < count ? VRING_PACKED_DESC_F_NEXT : 0,
        };
        offset += lens[i];
    }
    if (offset != NET_TX_HEADER + FRAME)
        TFAIL("TX chain covers %u of %zu bytes", offset, NET_TX_HEADER + FRAME);
    uint16_t head;
    uint8_t wrap;
    if (vring_packed_submit_chain(vr, descriptors, count, number,
                                  &head, &wrap) < 0)
        TFAIL("packed TX chain submission failed");
    virtio_pci_kick(dev, vr->queue);
    int used = 0;
    for (int i = 0; i < vv_host_timeout_ms() && !used; i++) {
        used = vring_packed_desc_is_used(vr, head, wrap);
        if (!used)
            usleep(1000);
    }
    if (!used)
        TFAIL("packed TX chain stalled at slot %u with wrap %u", head, wrap);
    __sync_synchronize();
    if (vr->desc[head].id != number)
        TFAIL("packed TX ID %u, expected %u", vr->desc[head].id, number);
    vring_packed_advance_used(vr, count);
    uint16_t extra;
    if (vring_packed_next_used(vr, &extra, NULL) == 0)
        TFAIL("unexpected packed TX completion ID %u", extra);
    return TEST_PASS;
}

static test_result_t check(struct virtio_dev *dev, struct vring_packed *vr,
                           struct vv_host_sync *sync)
{
    if (vr->size < 5)
        TSKIP("packed TX wrap requires five slots");
    VV_TRY(net_tx_start(sync, "n0215"));
    static const uint32_t whole[] = {NET_TX_HEADER + FRAME};
    uint16_t number = 1;
    while (vr->next_avail != vr->size - 1)
        VV_TRY(send(dev, vr, whole, 1, number++));
    static const uint32_t split[] = {5, 7, 30, 30};
    VV_TRY(send(dev, vr, split, 4, number++));
    if (vr->next_avail != 3 || vr->wrap_counter != 0 ||
        vr->next_used != 3 || vr->used_wrap_counter != 0)
        TFAIL("packed TX chain did not cross the wrap boundary");
    static const uint32_t header_split[] = {11, 1 + FRAME};
    VV_TRY(send(dev, vr, header_split, 2, number));
    return net_tx_verify(sync, "n0215");
}

static test_result_t test(struct virtio_dev *dev, struct vring_packed *vr)
{
    struct vv_host_sync sync;
    test_result_t result = vv_host_sync_open(&sync);
    if (result == TEST_PASS)
        result = check(dev, vr, &sync);
    if (vv_host_sync_close(&sync) != TEST_PASS)
        result = TEST_FAIL;
    return result;
}

REGISTER_TEST_PACKED_Q(N0215, VIRTIO_PCI_DEVICE_NET, test,
                       "packed TX chain crosses the ring wrap",
                       VIRTIO_SPEC_V1_2, "2.8.6", 1);

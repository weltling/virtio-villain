/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0212: A packed RX chain crosses the ring end and flips the wrap
 * counter between its descriptors. The header is split across
 * descriptors. Spec 2.8.6 chains descriptors with the NEXT flag.
 */
#include "virtio/net_rx_helpers.h"

static test_result_t receive(struct virtio_dev *dev, struct vring_packed *vr,
                             const uint32_t *lens, unsigned count,
                             uint16_t number)
{
    struct net_rx_segment segments[3];
    struct vring_packed_desc descriptors[3];
    net_rx_segments_alloc(segments, lens, count);
    for (unsigned i = 0; i < count; i++)
        descriptors[i] = (struct vring_packed_desc){
            .addr = rig_virt_to_phys(segments[i].page),
            .len = lens[i],
            .flags = VRING_PACKED_DESC_F_WRITE |
                     (i + 1 < count ? VRING_PACKED_DESC_F_NEXT : 0),
        };
    if (vr->next_used != vr->next_avail ||
        vr->used_wrap_counter != vr->wrap_counter)
        TFAIL("packed RX has outstanding buffers before packet %u", number);
    uint16_t head;
    uint8_t wrap;
    if (vring_packed_submit_chain(vr, descriptors, count, number,
                                  &head, &wrap) < 0)
        TFAIL("packed RX chain submission failed");
    virtio_pci_kick(dev, vr->queue);
    printf("vv-n0212-packet-%u-ready\n", number);
    fflush(stdout);

    int used = 0;
    for (int i = 0; i < vv_host_timeout_ms() && !used; i++) {
        used = vring_packed_desc_is_used(vr, head, wrap);
        if (!used)
            usleep(1000);
    }
    if (!used)
        TFAIL("packed RX chain stalled at slot %u with wrap %u", head, wrap);
    __sync_synchronize();
    if (vr->desc[head].id != number)
        TFAIL("packed RX ID %u, expected %u", vr->desc[head].id, number);
    uint32_t len = vr->desc[head].len;
    /* The next used slot follows every descriptor of the chain. */
    vring_packed_advance_used(vr, count);
    uint16_t extra;
    if (vring_packed_next_used(vr, &extra, NULL) == 0)
        TFAIL("unexpected packed RX completion ID %u", extra);
    uint8_t *packet = rig_alloc_pages(1);
    VV_TRY(net_rx_gather(segments, count, len, packet));
    return net_rx_check_packet(packet, len, number, 0);
}

static test_result_t check(struct virtio_dev *dev, struct vring_packed *vr,
                           struct vv_host_sync *sync)
{
    if (vr->size < 4)
        TSKIP("packed RX wrap requires four slots");
    VV_TRY(vv_host_sync_wait(sync, "vv-n0212-start", NULL, NULL));
    static const uint32_t single[] = {1526};
    uint16_t number = 1;
    while (vr->next_avail != vr->size - 1)
        VV_TRY(receive(dev, vr, single, 1, number++));

    static const uint32_t split[] = {5, 9, 1512};
    VV_TRY(receive(dev, vr, split, 3, number++));
    if (vr->next_avail != 2 || vr->wrap_counter != 0 ||
        vr->next_used != 2 || vr->used_wrap_counter != 0)
        TFAIL("packed RX chain did not cross the wrap boundary");

    static const uint32_t header_split[] = {11, 1515};
    VV_TRY(receive(dev, vr, header_split, 2, number));
    puts("vv-n0212-done");
    fflush(stdout);
    return TEST_PASS;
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

REGISTER_TEST_PACKED_Q(N0212, VIRTIO_PCI_DEVICE_NET, test,
                       "packed RX chain crosses the ring wrap",
                       VIRTIO_SPEC_V1_2, "2.8.6", 0);

/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0208: packed RX data and wrap phases survive pause and resume.
 * Spec 2.8.1 defines the device and driver wrap counters.
 */
#include "virtio/net_lifecycle_helpers.h"

static test_result_t receive(struct virtio_dev *dev, struct vring_packed *vr,
                             uint8_t *buffer, uint16_t number)
{
    struct vring_packed_desc desc = {
        .addr = rig_virt_to_phys(buffer),
        .len = PAGE_SIZE,
        .flags = VRING_PACKED_DESC_F_WRITE,
    };
    uint16_t head;
    uint8_t wrap;
    if (vring_packed_submit_chain(vr, &desc, 1, number, &head, &wrap) < 0)
        TFAIL("packed RX submission failed");
    virtio_pci_kick(dev, vr->queue);
    printf("vv-net-packed-rx-packet-%u-ready\n", number);
    fflush(stdout);
    uint32_t len;
    VV_TRY(vv_wait_used_one_packed(vr, head, wrap, number, &len,
                                   vv_host_timeout_ms()));
    return net_lifecycle_rx_payload(buffer, len, number);
}

static test_result_t check(struct virtio_dev *dev, struct vring_packed *vr,
                           struct vv_host_sync *sync)
{
    if (vr->size < 2)
        TSKIP("packed RX requires at least two slots");
    VV_TRY(vv_host_sync_wait(sync, "vv-net-packed-rx-start", NULL, NULL));
    uint8_t *old_buffer = rig_alloc_pages(1);
    uint8_t *buffer = rig_alloc_pages(1);
    VV_TRY(receive(dev, vr, old_buffer, 1));
    memset(old_buffer, 0xa5, PAGE_SIZE);
    __sync_synchronize();
    puts("vv-net-packed-rx-first-ready");
    fflush(stdout);
    VV_TRY(vv_host_sync_wait(sync, "vv-net-packed-rx-first-done", NULL, NULL));
    VV_TRY(net_lifecycle_reclaimed(old_buffer));

    uint16_t number = 2;
    for (unsigned i = 0; i < vr->size; i++)
        VV_TRY(receive(dev, vr, buffer, number++));
    VV_TRY(net_lifecycle_reclaimed(old_buffer));
    if (vr->next_avail != 1 || vr->wrap_counter != 0 ||
        vr->next_used != 1 || vr->used_wrap_counter != 0)
        TFAIL("packed RX did not cross the wrap boundary");
    memset(buffer, 0xa5, PAGE_SIZE);
    __sync_synchronize();
    puts("vv-net-packed-rx-second-ready");
    fflush(stdout);
    VV_TRY(vv_host_sync_wait(sync, "vv-net-packed-rx-second-done", NULL, NULL));
    VV_TRY(net_lifecycle_reclaimed(old_buffer));
    VV_TRY(net_lifecycle_reclaimed(buffer));
    VV_TRY(receive(dev, vr, rig_alloc_pages(1), number));
    VV_TRY(net_lifecycle_reclaimed(old_buffer));
    return net_lifecycle_reclaimed(buffer);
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

REGISTER_TEST_PACKED_Q(N0208, VIRTIO_PCI_DEVICE_NET, test,
                       "packed RX data and wrap survive pause and resume",
                       VIRTIO_SPEC_V1_2, "2.8.1", 0);

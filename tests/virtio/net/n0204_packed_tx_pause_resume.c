/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0204: packed TX cursor and wrap phase survive pause and resume.
 * Spec 2.8.1 defines the device and driver wrap counters.
 */
#include "virtio/net_lifecycle_helpers.h"

static test_result_t transmit(struct virtio_dev *dev, struct vring_packed *vr,
                              void *buffer, uint16_t id)
{
    struct vring_packed_desc desc = {
        .addr = rig_virt_to_phys(buffer),
        .len = sizeof(struct virtio_net_hdr_mrg) + 60,
    };
    uint16_t head;
    uint8_t wrap;
    if (vring_packed_submit_chain(vr, &desc, 1, id, &head, &wrap) < 0)
        TFAIL("packed TX submission failed");
    virtio_pci_kick(dev, vr->queue);
    for (int i = 0; i < vv_host_timeout_ms(); i++) {
        if (vring_packed_desc_is_used(vr, head, wrap)) {
            if (vr->desc[head].id != id)
                TFAIL("packed TX ID %u, expected %u", vr->desc[head].id, id);
            vring_packed_advance_used(vr, 1);
            uint16_t extra;
            if (vring_packed_next_used(vr, &extra, NULL) == 0)
                TFAIL("unexpected packed TX completion ID %u", extra);
            return TEST_PASS;
        }
        usleep(1000);
    }
    TFAIL("packed TX stalled at slot %u with wrap %u", head, wrap);
}

static test_result_t check(struct virtio_dev *dev, struct vring_packed *vr,
                           struct vv_host_sync *sync)
{
    if (vr->size < 2)
        TSKIP("packed TX requires at least two slots");
    void *buffer = net_lifecycle_frame(1);
    uint16_t id = 1;
    VV_TRY(transmit(dev, vr, buffer, id++));
    puts("vv-net-packed-first-ready");
    fflush(stdout);
    VV_TRY(vv_host_sync_wait(sync, "vv-net-packed-first-done", NULL, NULL));
    for (unsigned i = 0; i < vr->size; i++)
        VV_TRY(transmit(dev, vr, buffer, id++));
    if (vr->next_avail != 1 || vr->wrap_counter != 0)
        TFAIL("packed TX did not cross the wrap boundary");
    puts("vv-net-packed-second-ready");
    fflush(stdout);
    VV_TRY(vv_host_sync_wait(sync, "vv-net-packed-second-done", NULL, NULL));
    return transmit(dev, vr, buffer, id);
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

REGISTER_TEST_PACKED(N0204, VIRTIO_PCI_DEVICE_NET, test,
                     "packed TX cursor and wrap survive pause and resume",
                     VIRTIO_SPEC_V1_2, "2.8.1");

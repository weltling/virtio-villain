/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0210: packed TX cursor and wrap phases survive actual restoration.
 * Spec 2.8.1 defines the device and driver wrap counters.
 */
#include "virtio/net_lifecycle_helpers.h"

static test_result_t restore_phase(struct virtio_dev *dev,
                                   struct vring_packed *vr,
                                   struct vv_host_sync *sync, void *buffer,
                                   uint16_t id, const char *phase)
{
    char saved[64], restored[64], marker[64];
    snprintf(saved, sizeof(saved), "vv-net-packed-%s-saved", phase);
    snprintf(restored, sizeof(restored), "vv-net-packed-%s-restored", phase);
    printf("vv-net-packed-%s-restore-ready\n", phase);
    fflush(stdout);
    unsigned matched;
    VV_TRY(vv_host_sync_wait(sync, saved, restored, &matched));
    if (matched == 0) {
        VV_TRY(net_lifecycle_transmit_packed(dev, vr, buffer, id));
        snprintf(marker, sizeof(marker), "vv-net-packed-%s-mutated", phase);
        puts(marker);
        fflush(stdout);
        VV_TRY(vv_host_sync_wait(sync, restored, NULL, NULL));
        TFAIL("snapshot load did not restore packed TX execution state");
    }
    return net_lifecycle_transmit_packed(dev, vr, buffer, id);
}

static test_result_t check(struct virtio_dev *dev, struct vring_packed *vr,
                           struct vv_host_sync *sync)
{
    if (vr->size < 2)
        TSKIP("packed TX requires at least two slots");
    void *buffer = net_lifecycle_frame(1);
    uint16_t id = 1;
    VV_TRY(net_lifecycle_transmit_packed(dev, vr, buffer, id++));
    VV_TRY(restore_phase(dev, vr, sync, buffer, id++, "first"));
    for (unsigned i = 1; i < vr->size; i++)
        VV_TRY(net_lifecycle_transmit_packed(dev, vr, buffer, id++));
    if (vr->next_avail != 1 || vr->wrap_counter != 0 ||
        vr->next_used != 1 || vr->used_wrap_counter != 0)
        TFAIL("packed TX did not cross the wrap boundary");
    return restore_phase(dev, vr, sync, buffer, id, "second");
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

REGISTER_TEST_PACKED(N0210, VIRTIO_PCI_DEVICE_NET, test,
                     "packed TX cursor and wrap survive actual restoration",
                     VIRTIO_SPEC_V1_2, "2.8.1");

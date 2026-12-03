/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0204: packed TX cursor and wrap phase survive pause and resume.
 * Spec 2.8.1 defines the device and driver wrap counters.
 */
#include "virtio/net_lifecycle_helpers.h"

static test_result_t check(struct virtio_dev *dev, struct vring_packed *vr,
                           struct vv_host_sync *sync)
{
    if (vr->size < 2)
        TSKIP("packed TX requires at least two slots");
    void *buffer = net_lifecycle_frame(1);
    uint16_t id = 1;
    VV_TRY(net_lifecycle_transmit_packed(dev, vr, buffer, id++));
    puts("vv-net-packed-first-ready");
    fflush(stdout);
    VV_TRY(vv_host_sync_wait(sync, "vv-net-packed-first-done", NULL, NULL));
    for (unsigned i = 0; i < vr->size; i++)
        VV_TRY(net_lifecycle_transmit_packed(dev, vr, buffer, id++));
    if (vr->next_avail != 1 || vr->wrap_counter != 0)
        TFAIL("packed TX did not cross the wrap boundary");
    puts("vv-net-packed-second-ready");
    fflush(stdout);
    VV_TRY(vv_host_sync_wait(sync, "vv-net-packed-second-done", NULL, NULL));
    return net_lifecycle_transmit_packed(dev, vr, buffer, id);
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

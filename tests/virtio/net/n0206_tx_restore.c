/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0206: split TX progress survives actual state restoration.
 * Spec 2.7.8 defines used index progress and completion IDs.
 */
#include "virtio/net_lifecycle_helpers.h"

static test_result_t check(struct virtio_dev *dev, struct vring *vr,
                           struct vv_host_sync *sync)
{
    VV_TRY(net_lifecycle_prime(dev, vr));
    puts("vv-net-restore-ready");
    fflush(stdout);
    unsigned matched;
    VV_TRY(vv_host_sync_wait(sync, "vv-net-saved", "vv-net-restored", &matched));
    if (matched == 0) {
        VV_TRY(net_lifecycle_finish(dev, vr));
        puts("vv-net-restore-mutated");
        fflush(stdout);
        VV_TRY(vv_host_sync_wait(sync, "vv-net-restored", NULL, NULL));
        TFAIL("snapshot load did not restore guest execution state");
    }
    return net_lifecycle_finish(dev, vr);
}

static test_result_t test(struct virtio_dev *dev, struct vring *vr)
{
    struct vv_host_sync sync;
    test_result_t result = vv_host_sync_open(&sync);
    if (result == TEST_PASS)
        result = check(dev, vr, &sync);
    if (vv_host_sync_close(&sync) != TEST_PASS)
        result = TEST_FAIL;
    return result;
}

REGISTER_TEST_REQUIRES(N0206, VIRTIO_PCI_DEVICE_NET, test,
                       "split TX progress survives actual state restoration",
                       VIRTIO_SPEC_V1_2, "2.7.8",
                       1ULL << VIRTIO_F_VERSION_1, 2);

/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0203: split TX progress survives host pause and resume.
 * Spec 2.7.8 defines used index progress and completion IDs.
 */
#include "virtio/net_lifecycle_helpers.h"

static test_result_t check(struct virtio_dev *dev, struct vring *vr,
                           struct vv_host_sync *sync)
{
    VV_TRY(net_lifecycle_prime(dev, vr));
    puts("vv-net-pause-ready");
    fflush(stdout);
    VV_TRY(vv_host_sync_wait(sync, "vv-net-pause-done", NULL, NULL));
    return net_lifecycle_finish(dev, vr);
}

static test_result_t test_net_tx_pause_resume(struct virtio_dev *dev,
                                             struct vring *vr)
{
    struct vv_host_sync sync;
    test_result_t result = vv_host_sync_open(&sync);
    if (result == TEST_PASS)
        result = check(dev, vr, &sync);
    if (vv_host_sync_close(&sync) != TEST_PASS)
        result = TEST_FAIL;
    return result;
}

REGISTER_TEST_REQUIRES(N0203, VIRTIO_PCI_DEVICE_NET, test_net_tx_pause_resume,
                       "split TX queue progress survives host pause and resume",
                       VIRTIO_SPEC_V1_2, "2.7.8",
                       1ULL << VIRTIO_F_VERSION_1, 2);

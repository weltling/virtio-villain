/* SPDX-License-Identifier: Apache-2.0 */
/*
 * RNG0200: virtio-rng device survives a snapshot of the running VM.
 *
 * Spec 2.6 covers save and restore. The sidecar pauses, snapshots,
 * and resumes. The guest watches device_status and asserts the rng
 * device does not raise FAILED or NEEDS_RESET and that DRIVER_OK
 * remains set on exit.
 */
#include "villain/virtio_test.h"
#include "villain/mmio_helpers.h"

static test_result_t test_rng_survives_snapshot(struct virtio_dev *dev,
                                                struct vring *vr)
{
    (void)vr;
    volatile struct virtio_pci_common_cfg *cfg = dev->common;
    if (!(cfg->device_status & VIRTIO_STATUS_DRIVER_OK))
        return TEST_SKIP;
    int waited = 0;
    while (waited < 8000) {
        __sync_synchronize();
        uint8_t st = cfg->device_status;
        if (st & VIRTIO_STATUS_FAILED)
            TFAIL("st & VIRTIO_STATUS_FAILED");
        if (st & VIRTIO_STATUS_NEEDS_RESET)
            TFAIL("st & VIRTIO_STATUS_NEEDS_RESET");
        usleep(100 * 1000);
        waited += 100;
    }
    if (!(cfg->device_status & VIRTIO_STATUS_DRIVER_OK))
        TFAIL("!(cfg->device_status & VIRTIO_STATUS_DRIVER_OK)");
    return TEST_PASS;
}

REGISTER_TEST(RNG0200, VIRTIO_PCI_DEVICE_RNG,
              test_rng_survives_snapshot,
              "virtio-rng survives a host triggered snapshot",
              VIRTIO_SPEC_V1_2, "2.6");

REGISTER_MMIO_VARIANT(RNG0200, 4, mmio_watch_status);

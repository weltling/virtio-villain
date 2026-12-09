/* SPDX-License-Identifier: Apache-2.0 */
/*
 * M0036: MMIO device offers no PCI only or reserved feature bit.
 *
 * Spec 6: VIRTIO_F_ADMIN_VQ is reserved for transports other than
 * PCI, and spec 6.2 says a device that is not a PCI device with an
 * SR-IOV capability MUST NOT offer VIRTIO_F_SR_IOV. Spec 2.2.2: the
 * device MUST NOT offer reserved bits, which include 44 to 49.
 */
#include "virtio/virtio_test.h"

static test_result_t do_test(struct virtio_mmio_dev *dev)
{
    if (virtio_mmio_init(dev) < 0)
        return TEST_SKIP;
    mmio_write32(dev, VIRTIO_MMIO_DEVICE_FEATURES_SEL, 1);
    __sync_synchronize();
    uint32_t hi = mmio_read32(dev, VIRTIO_MMIO_DEVICE_FEATURES);
    if (hi & (1u << (VIRTIO_F_ADMIN_VQ - 32)))
        TFAIL("MMIO device offers VIRTIO_F_ADMIN_VQ");
    if (hi & (1u << (VIRTIO_F_SR_IOV - 32)))
        TFAIL("MMIO device offers VIRTIO_F_SR_IOV");
    if (hi & (0x3fu << (44 - 32)))
        TFAIL("reserved feature bits offered, word 1 mask 0x%08x",
              hi & (0x3fu << (44 - 32)));
    return TEST_PASS;
}

REGISTER_TEST_MMIO(M0036, do_test,
    "MMIO device offers no PCI only or reserved feature bit",
    VIRTIO_SPEC_V1_3, "6");

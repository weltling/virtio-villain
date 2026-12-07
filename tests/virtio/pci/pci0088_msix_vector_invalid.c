/* SPDX-License-Identifier: Apache-2.0 */
/*
 * PCI0088: MSI-X vector set to invalid value.
 *
 * Spec 4.1.5.1.2.1: Set config_msix_vector to 0xFFFE (not
 * VIRTIO_MSI_NO_VECTOR and beyond the largest table size 0x7FF).
 * The mapping cannot succeed, so with MSI-X enabled the device must
 * report the failure by reading back NO_VECTOR. The Function Mask
 * stays set so no interrupt is delivered.
 */
#include "virtio/virtio_test.h"
#include "rig/pci.h"

static test_result_t test_pci_msix_vector_invalid(struct virtio_dev *dev)
{
    volatile struct virtio_pci_common_cfg *cfg = dev->common;
    char error[128];
    int fd = pci_cfg_open(dev->slot);
    if (fd < 0)
        return TEST_SKIP;
    uint8_t cap = pci_find_capability(fd, PCI_CAP_ID_MSIX);
    uint16_t control;
    if (!cap) {
        close(fd);
        return TEST_SKIP;
    }
    if (pci_cfg_read_checked(fd, cap + 2, &control, sizeof(control),
                             error, sizeof(error)) < 0) {
        close(fd);
        TFAIL("%s", error);
    }
    uint16_t enabled = control | 0xC000u;
    if (pci_cfg_write_checked(fd, cap + 2, &enabled, sizeof(enabled),
                              error, sizeof(error)) < 0) {
        close(fd);
        TFAIL("%s", error);
    }

    /* Write an invalid MSI-X vector (neither NO_VECTOR nor allocated) */
    cfg->msix_config = 0xFFFE;
    __sync_synchronize();

    /* Read back; device should return NO_VECTOR on failure */
    uint16_t readback = cfg->msix_config;
    cfg->msix_config = 0xFFFF;
    __sync_synchronize();

    int restored = pci_cfg_write_checked(fd, cap + 2, &control,
                                         sizeof(control), error,
                                         sizeof(error));
    close(fd);
    if (restored < 0)
        TFAIL("%s", error);

    usleep(100 * 1000);

    if (cfg->device_status == 0)
        TWEDGED("cfg->device_status == 0");
    if (readback != 0xFFFF)
        TFAIL("config_msix_vector reads 0x%04x after writing 0xfffe, "
              "expected NO_VECTOR", readback);
    return TEST_PASS;
}

REGISTER_TEST_DEV(PCI0088, VIRTIO_PCI_DEVICE_BLK, test_pci_msix_vector_invalid,
                  "Set config MSI-X vector to invalid value",
                  VIRTIO_SPEC_V1_2, "4.1.4.3.2");

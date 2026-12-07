/* SPDX-License-Identifier: Apache-2.0 */
/*
 * PCI0064: queue_msix_vector outside table.
 *
 * Spec 4.1.5.1.2.1: queue_msix_vector points into the MSI-X table;
 * 0xFFFF means no vector. A vector beyond the largest table size
 * 0x7FF cannot be mapped, so with MSI-X enabled the device must
 * report the failure by reading back NO_VECTOR (0xFFFF). The
 * Function Mask stays set so no interrupt is delivered.
 */
#include "virtio/virtio_test.h"
#include "rig/pci.h"

static test_result_t test_pci_qmsix_oob(struct virtio_dev *dev)
{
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

    dev->common->queue_select = 0;
    __sync_synchronize();
    dev->common->queue_msix_vector = 0xF000;
    __sync_synchronize();
    uint16_t v = dev->common->queue_msix_vector;
    dev->common->queue_msix_vector = 0xFFFF;
    __sync_synchronize();

    int restored = pci_cfg_write_checked(fd, cap + 2, &control,
                                         sizeof(control), error,
                                         sizeof(error));
    close(fd);
    if (restored < 0)
        TFAIL("%s", error);
    if (v != 0xFFFF)
        TFAIL("queue_msix_vector reads 0x%04x after writing 0xf000, "
              "expected NO_VECTOR", v);
    return TEST_PASS;
}

REGISTER_TEST_DEV(PCI0064, 0, test_pci_qmsix_oob,
                  "queue_msix_vector beyond table size",
                  VIRTIO_SPEC_V1_2, "4.1.4.3.2");

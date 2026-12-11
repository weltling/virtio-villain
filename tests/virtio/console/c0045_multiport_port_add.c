/* SPDX-License-Identifier: Apache-2.0 */
/*
 * C0045: MULTIPORT PORT_ADD path is reachable by driver.
 *
 * Spec 5.3.6.1: PORT_ADD is sent by the device; the driver
 * responds with PORT_READY. We exercise the receive side by
 * posting a writable buffer on the control receive queue
 * (idx 2, spec 5.3.2) so the device can deliver a PORT_ADD message.
 */
#include "virtio/virtio_test.h"

static test_result_t test(struct virtio_dev *dev, struct vring *vr)
{
    volatile struct virtio_pci_common_cfg *cfg = dev->common;

    if (!virtio_pci_feature_offered(dev, VIRTIO_CONSOLE_F_MULTIPORT))
        return TEST_SKIP;

    uint8_t *buf = rig_alloc_pages(1);
    vv_desc(vr, 0, buf, 64, VRING_DESC_F_WRITE, 0);
    vring_submit(vr, 0);
    virtio_pci_kick(dev, vr->queue);

    /* Device may or may not push PORT_ADD here; alive check only. */
    if (cfg->device_status == 0)
        TWEDGED("cfg->device_status == 0");
    return TEST_PASS;
}

REGISTER_TEST_Q_REQUIRES(C0045, VIRTIO_PCI_DEVICE_CONSOLE, test,
                         "MULTIPORT PORT_ADD receive buffer posted",
                         VIRTIO_SPEC_V1_4, "5.3.6.1",
                         2, (1ULL << VIRTIO_CONSOLE_F_MULTIPORT), 4);

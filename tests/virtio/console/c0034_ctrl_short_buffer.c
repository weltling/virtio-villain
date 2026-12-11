/* SPDX-License-Identifier: Apache-2.0 */
/*
 * C0034: Control message with truncated buffer on ctrl VQ.
 *
 * Spec 5.3.6.1: A control message is 8 bytes. Send only 2 bytes.
 * The device must detect the short descriptor and not read beyond.
 */
#include "virtio/virtio_test.h"

static test_result_t test_console_ctrl_short(struct virtio_dev *dev,
                                             struct vring *vr)
{
    if (!virtio_pci_feature_offered(dev, VIRTIO_CONSOLE_F_MULTIPORT))
        return TEST_SKIP;

    uint8_t *buf = rig_alloc_pages(1);

    /* Only 2 bytes, way shorter than 8 byte control struct */
    vv_desc(vr, 0, buf, 2, 0, 0);

    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST_Q_REQUIRES(C0034, VIRTIO_PCI_DEVICE_CONSOLE,
                         test_console_ctrl_short,
                         "Truncated control message on ctrl VQ",
                         VIRTIO_SPEC_V1_2, "5.3.6.1",
                         3, (1ULL << VIRTIO_CONSOLE_F_MULTIPORT), 4);

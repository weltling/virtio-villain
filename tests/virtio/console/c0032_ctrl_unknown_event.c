/* SPDX-License-Identifier: Apache-2.0 */
/*
 * C0032: Send unknown control message type on the control VQ.
 *
 * Spec 5.3.6.1: When VIRTIO_CONSOLE_F_MULTIPORT is negotiated,
 * the control transmitq (queue 3) carries control messages. Sending a
 * message with an undefined event type must not crash the device.
 * If MULTIPORT is not offered, skip.
 */
#include "virtio/virtio_test.h"

static test_result_t test_console_ctrl_unknown(struct virtio_dev *dev,
                                               struct vring *vr)
{
    if (!virtio_pci_feature_offered(dev, VIRTIO_CONSOLE_F_MULTIPORT))
        return TEST_SKIP;

    struct virtio_console_control *msg = rig_alloc_pages(1);
    msg->id = 0;
    msg->event = 0xFFFF; /* unknown event */
    msg->value = 1;

    vv_desc(vr, 0, msg, sizeof(*msg), 0, 0);

    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST_Q_REQUIRES(C0032, VIRTIO_PCI_DEVICE_CONSOLE,
                         test_console_ctrl_unknown,
                         "Unknown control message type on ctrl VQ",
                         VIRTIO_SPEC_V1_2, "5.3.6.1",
                         3, (1ULL << VIRTIO_CONSOLE_F_MULTIPORT), 4);

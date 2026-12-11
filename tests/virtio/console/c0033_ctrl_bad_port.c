/* SPDX-License-Identifier: Apache-2.0 */
/*
 * C0033: Send PORT_OPEN for an invalid port id on the control VQ.
 *
 * Spec 5.3.6.1: VIRTIO_CONSOLE_PORT_OPEN with an out of range
 * port id. The device must reject or ignore gracefully.
 */
#include "virtio/virtio_test.h"

static test_result_t test_console_ctrl_bad_port(struct virtio_dev *dev,
                                                struct vring *vr)
{
    if (!virtio_pci_feature_offered(dev, VIRTIO_CONSOLE_F_MULTIPORT))
        return TEST_SKIP;

    struct virtio_console_control *msg = rig_alloc_pages(1);
    msg->id = 0xFFFFFFFF; /* invalid port id */
    msg->event = VIRTIO_CONSOLE_PORT_OPEN;
    msg->value = 1;

    vv_desc(vr, 0, msg, sizeof(*msg), 0, 0);

    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST_Q_REQUIRES(C0033, VIRTIO_PCI_DEVICE_CONSOLE,
                         test_console_ctrl_bad_port,
                         "PORT_OPEN with invalid port id",
                         VIRTIO_SPEC_V1_2, "5.3.6.1",
                         3, (1ULL << VIRTIO_CONSOLE_F_MULTIPORT), 4);

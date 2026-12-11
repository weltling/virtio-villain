/* SPDX-License-Identifier: Apache-2.0 */
/*
 * C0041: Console PORT_OPEN with a reserved value field.
 *
 * Spec 5.3.4: The PORT_OPEN control event uses the value field
 * as a boolean (0 = closed, 1 = open). Submit a PORT_OPEN
 * carrying value=0xFFFF. The device must treat non zero as
 * "open" or reject the message; it must not crash or interpret
 * the high bits as an internal state field.
 */
#include "virtio/virtio_test.h"

static test_result_t test_console_port_open_bad_value(struct virtio_dev *dev,
                                                      struct vring *vr)
{
    if (!virtio_pci_feature_offered(dev, VIRTIO_CONSOLE_F_MULTIPORT))
        return TEST_SKIP;

    struct virtio_console_control *msg = rig_alloc_pages(1);
    msg->id    = 0;
    msg->event = VIRTIO_CONSOLE_PORT_OPEN;
    msg->value = 0xFFFF;

    vv_desc(vr, 0, msg, sizeof(*msg), 0, 0);

    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST_Q_REQUIRES(C0041, VIRTIO_PCI_DEVICE_CONSOLE,
                         test_console_port_open_bad_value,
                         "PORT_OPEN with value field set to 0xFFFF",
                         VIRTIO_SPEC_V1_2, "5.3.4",
                         3, (1ULL << VIRTIO_CONSOLE_F_MULTIPORT), 4);

/* SPDX-License-Identifier: Apache-2.0 */
/*
 * C0040: Driver sends PORT_NAME event on the control queue.
 *
 * Spec 5.3.4: PORT_NAME (event 7) is device-to-driver only. The
 * driver MUST NOT originate PORT_NAME messages. Send one from
 * the driver side; the device must drop the message without
 * updating any port metadata or echoing the unsolicited name.
 */
#include "virtio/virtio_test.h"

static test_result_t test_console_driver_sends_port_name(struct virtio_dev *dev,
                                                         struct vring *vr)
{
    if (!virtio_pci_feature_offered(dev, VIRTIO_CONSOLE_F_MULTIPORT))
        return TEST_SKIP;

    uint8_t *p = rig_alloc_pages(1);
    struct virtio_console_control *msg = (struct virtio_console_control *)p;
    msg->id    = 0;
    msg->event = VIRTIO_CONSOLE_PORT_NAME;
    msg->value = 0;
    memcpy(p + sizeof(*msg), "evil\0", 5);

    vv_desc(vr, 0, p, sizeof(*msg) + 5, 0, 0);

    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST_Q_REQUIRES(C0040, VIRTIO_PCI_DEVICE_CONSOLE,
                         test_console_driver_sends_port_name,
                         "Driver originates PORT_NAME on the control queue",
                         VIRTIO_SPEC_V1_2, "5.3.4",
                         3, (1ULL << VIRTIO_CONSOLE_F_MULTIPORT), 4);

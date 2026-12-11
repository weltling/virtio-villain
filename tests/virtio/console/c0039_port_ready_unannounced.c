/* SPDX-License-Identifier: Apache-2.0 */
/*
 * C0039: Driver sends PORT_READY for a port that was never
 * announced via DEVICE_ADD.
 *
 * Spec 5.3.4: PORT_READY (event 3) acknowledges a prior DEVICE_ADD
 * from the device. Send PORT_READY for a high port_id without
 * having received DEVICE_ADD for it. The device must reject the
 * stray ack without setting up new port state.
 */
#include "virtio/virtio_test.h"

static test_result_t test_console_port_ready_unannounced(struct virtio_dev *dev,
                                                         struct vring *vr)
{
    if (!virtio_pci_feature_offered(dev, VIRTIO_CONSOLE_F_MULTIPORT))
        return TEST_SKIP;

    struct virtio_console_control *msg = rig_alloc_pages(1);
    msg->id    = 7;    /* never received DEVICE_ADD for this id */
    msg->event = VIRTIO_CONSOLE_PORT_READY;
    msg->value = 1;

    vv_desc(vr, 0, msg, sizeof(*msg), 0, 0);

    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST_Q_REQUIRES(C0039, VIRTIO_PCI_DEVICE_CONSOLE,
                         test_console_port_ready_unannounced,
                         "PORT_READY for a port that was never announced",
                         VIRTIO_SPEC_V1_2, "5.3.4",
                         3, (1ULL << VIRTIO_CONSOLE_F_MULTIPORT), 4);

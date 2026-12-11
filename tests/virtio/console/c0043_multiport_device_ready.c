/* SPDX-License-Identifier: Apache-2.0 */
/*
 * C0043: MULTIPORT control queue accepts DEVICE_READY.
 *
 * Spec 5.3.6.1: with VIRTIO_CONSOLE_F_MULTIPORT negotiated,
 * the first control message the driver sends is DEVICE_READY
 * with value 1, telling the device the driver is ready to
 * process port add/remove events. Submit the message and
 * verify the device consumes it.
 */
#include "virtio/virtio_test.h"

static test_result_t test(struct virtio_dev *dev, struct vring *vr)
{
    if (!virtio_pci_feature_offered(dev, VIRTIO_CONSOLE_F_MULTIPORT))
        return TEST_SKIP;

    struct virtio_console_control *m = rig_alloc_pages(1);
    m->id = 0xFFFFFFFFu;
    m->event = VIRTIO_CONSOLE_DEVICE_READY;
    m->value = 1;

    vv_desc(vr, 0, m, sizeof(*m), 0, 0);

    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST_Q_REQUIRES(C0043, VIRTIO_PCI_DEVICE_CONSOLE, test,
                         "MULTIPORT control queue DEVICE_READY",
                         VIRTIO_SPEC_V1_4, "5.3.6.1",
                         3, (1ULL << VIRTIO_CONSOLE_F_MULTIPORT), 4);

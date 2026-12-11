/* SPDX-License-Identifier: Apache-2.0 */
/*
 * C0047: MULTIPORT RESIZE event posted on control queue.
 *
 * Spec 5.3.6.1: the driver informs the device of a console
 * window resize via RESIZE with a payload struct giving rows
 * and cols. Submit a resize for port 0.
 */
#include "virtio/virtio_test.h"

static test_result_t test(struct virtio_dev *dev, struct vring *vr)
{
    if (!virtio_pci_feature_offered(dev, VIRTIO_CONSOLE_F_MULTIPORT))
        return TEST_SKIP;

    uint8_t *p = rig_alloc_pages(1);
    struct virtio_console_control *m = (void *)p;
    struct virtio_console_resize *r = (void *)(p + sizeof(*m));
    m->id = 0; m->event = VIRTIO_CONSOLE_RESIZE; m->value = 0;
    r->rows = 80; r->cols = 24;

    vv_desc(vr, 0, p, (uint32_t)(sizeof(*m) + sizeof(*r)), 0, 0);

    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST_Q_REQUIRES(C0047, VIRTIO_PCI_DEVICE_CONSOLE, test,
                         "MULTIPORT RESIZE event for port 0",
                         VIRTIO_SPEC_V1_4, "5.3.6.1",
                         3, (1ULL << VIRTIO_CONSOLE_F_MULTIPORT), 4);

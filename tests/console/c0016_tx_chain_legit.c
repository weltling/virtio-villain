/* SPDX-License-Identifier: Apache-2.0 */
/*
 * C0016: Console transmit multi-segment chain.
 *
 * Submit a legitimate 3-segment read-only chain on the transmitq.
 * The device must consume the whole chain and advance the used
 * ring once.
 */
#include "villain/virtio_test.h"

static test_result_t test_console_tx_chain_legit(struct virtio_dev *dev,
                                                 struct vring *vr)
{
    char *buf = (char *)rig_alloc_pages(1);
    memcpy(buf, "vv", 2);
    memcpy(buf + 32, "ch", 2);
    memcpy(buf + 64, "ain\n", 4);

    uint64_t buf_phys = rig_virt_to_phys(buf);

    vring_raw_set_desc(vr, 0, buf_phys, 2, VRING_DESC_F_NEXT, 1);
    vring_raw_set_desc(vr, 1, buf_phys + 32, 2, VRING_DESC_F_NEXT, 2);
    vring_raw_set_desc(vr, 2, buf_phys + 64, 4, 0, 0);
    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST_Q(C0016, VIRTIO_PCI_DEVICE_CONSOLE, test_console_tx_chain_legit,
                "Console transmit multi-segment chain",
                VIRTIO_SPEC_V1_2, "5.3", 1);

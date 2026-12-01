/* SPDX-License-Identifier: Apache-2.0 */
/*
 * R0011: Virtio-mem short request.
 *
 * Submit a request descriptor of only 2 bytes, smaller than
 * struct virtio_mem_req. Device must reject the malformed input.
 *
 * Spec 5.15.6.2.
 */
#include "villain/virtio_test.h"

static test_result_t test_mem_short_req(struct virtio_dev *dev,
                                        struct vring *vr)
{
    void *buf = rig_alloc_pages(1);

    vv_desc(vr, 0, buf, 2, VRING_DESC_F_NEXT, 1);
    vring_raw_set_desc(vr, 1, rig_virt_to_phys(buf) + 64,
                       sizeof(struct virtio_mem_resp),
                       VRING_DESC_F_WRITE, 0);
    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST(R0011, VIRTIO_PCI_DEVICE_MEM, test_mem_short_req,
              "Short request descriptor",
              VIRTIO_SPEC_V1_2, "5.15.6.2");

/* SPDX-License-Identifier: Apache-2.0 */
/*
 * E0008: Pmem flush huge response length.
 *
 * Response descriptor len=1 GiB but backed by one page. Device
 * must clamp or reject without overrunning the page.
 *
 * Spec 5.19.6.1.
 */
#include "villain/virtio_test.h"

static test_result_t test_pmem_huge_resp(struct virtio_dev *dev,
                                         struct vring *vr)
{
    struct virtio_pmem_req *req = rig_alloc_pages(1);
    req->type = VIRTIO_PMEM_REQ_TYPE_FLUSH;
    uint64_t r_phys;
    rig_alloc_page_high(&r_phys);

    vv_desc(vr, 0, req, sizeof(*req), VRING_DESC_F_NEXT, 1);
    vring_raw_set_desc(vr, 1, r_phys, 1u << 30,
                       VRING_DESC_F_WRITE, 0);
    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST(E0008, VIRTIO_PCI_DEVICE_PMEM, test_pmem_huge_resp,
              "Flush huge response length",
              VIRTIO_SPEC_V1_2, "5.19.6.1");

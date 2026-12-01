/* SPDX-License-Identifier: Apache-2.0 */
/*
 * A0033: Admin command data buffer pointing at the device's MMIO BAR.
 *
 * Spec 2.13, 2.7.5: Descriptor addr fields name guest physical
 * addresses. Submit a LIST_USE whose data descriptor addr falls
 * inside the device's own virtio configuration BAR rather than
 * RAM. A device that DMAs through the generic memory API
 * without validating the target region can crash when the
 * backing is not regular RAM. The device must reject or handle
 * the non RAM target cleanly.
 */
#include "villain/virtio_test.h"

static test_result_t test_admin_data_in_bar(struct virtio_dev *dev)
{
    struct vring avr;
    vring_alloc(&avr, 16);
    vring_attach(dev, &avr, 0);

    struct virtio_admin_cmd_hdr *cmd = rig_alloc_pages(1);
    uint8_t *result = rig_alloc_pages(1);
    memset(result, 0xFF, 64);

    cmd->opcode     = VIRTIO_ADMIN_CMD_LIST_USE;
    cmd->group_type = 1;

    /* Aim the data buffer at the device's own common config region. */
    uint64_t mmio_phys = dev->common_phys;

    vv_desc(&avr, 0, cmd, sizeof(*cmd), VRING_DESC_F_NEXT, 1);
    vring_raw_set_desc(&avr, 1, mmio_phys, 64,
                       VRING_DESC_F_NEXT, 2);
    vv_desc(&avr, 2, result, 64, VRING_DESC_F_WRITE, 0);
    vring_raw_set_avail(&avr, 0, 0);
    vring_raw_set_avail_idx(&avr, 1);

    return vv_kick_and_wait(dev, &avr, 0, VV_TIMEOUT_MS);
}

REGISTER_TEST_DEV(A0033, VIRTIO_PCI_DEVICE_BLK, test_admin_data_in_bar,
                  "LIST_USE data descriptor points at device MMIO BAR",
                  VIRTIO_SPEC_V1_3, "2.13");

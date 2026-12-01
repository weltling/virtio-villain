/* SPDX-License-Identifier: Apache-2.0 */
/*
 * A0001: admin_cmd_without_list_use
 *
 * Send an admin command on the admin virtqueue without first issuing
 * VIRTIO_ADMIN_CMD_LIST_USE. Spec v1.3 2.12: driver MUST issue
 * LIST_USE and wait for success before using any other admin commands.
 *
 * This test uses queue 0 of a block device to inject an admin command
 * structure. While the device may not have a real admin virtqueue,
 * we exercise the VMM's handling of unexpected admin-like payloads.
 */
#include "villain/virtio_test.h"

/* A fabricated admin command header per v1.3 spec */
static test_result_t test_admin_cmd_without_list_use(struct virtio_dev *dev,
                                                     struct vring *vr)
{
    struct virtio_admin_cmd *cmd = rig_alloc_pages(1);
    uint8_t *result = rig_alloc_pages(1);

    /*
     * Send LIST_QUERY directly (which is allowed) but frame it as
     * a random opcode (0x0005) without prior LIST_USE handshake.
     */
    cmd->opcode = 0x0005; /* arbitrary command, not LIST_QUERY/LIST_USE */
    cmd->group_type = 1;
    cmd->group_member_id = 0;

    /* command header (device-readable) */
    vv_desc(vr, 0, cmd, sizeof(*cmd), VRING_DESC_F_NEXT, 1);
    /* result buffer (device-writable) */
    vv_desc(vr, 1, result, 64, VRING_DESC_F_WRITE, 0);

    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST(A0001, VIRTIO_PCI_DEVICE_BLK, test_admin_cmd_without_list_use,
              "Admin command without prior LIST_USE",
              VIRTIO_SPEC_V1_3, "2.12");

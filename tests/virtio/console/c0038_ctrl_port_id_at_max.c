/* SPDX-License-Identifier: Apache-2.0 */
/*
 * C0038: PORT_OPEN with port_id == max_nr_ports.
 *
 * Spec 5.3.4: max_nr_ports is the highest valid port id plus one.
 * A PORT_OPEN targeting exactly max_nr_ports is off by one and
 * must be rejected without crashing the device.
 */
#include "virtio/virtio_test.h"

static test_result_t test_console_ctrl_port_at_max(struct virtio_dev *dev,
                                                   struct vring *vr)
{
    if (!virtio_pci_feature_offered(dev, VIRTIO_CONSOLE_F_MULTIPORT))
        return TEST_SKIP;

    /* Read max_nr_ports from device cfg (cols:2, rows:2, max_nr_ports:4) */
    if (!dev->device_cfg ||
        dev->device_cfg_length <
            offsetof(struct virtio_console_config, max_nr_ports) +
            sizeof(uint32_t))
        TFAIL("console device_cfg missing or truncated (%u bytes)",
              dev->device_cfg_length);

    uint32_t max_nr_ports = rig_mmio_read32(
        (const volatile uint8_t *)dev->device_cfg +
        offsetof(struct virtio_console_config, max_nr_ports));
    if (max_nr_ports == 0 || max_nr_ports == 0xFFFFFFFFU)
        TFAIL("invalid max_nr_ports 0x%x with MULTIPORT negotiated",
              max_nr_ports);

    struct virtio_console_control *msg = rig_alloc_pages(1);
    msg->id    = max_nr_ports;   /* off by one: valid ids are 0..max-1 */
    msg->event = VIRTIO_CONSOLE_PORT_OPEN;
    msg->value = 1;

    vv_desc(vr, 0, msg, sizeof(*msg), 0, 0);

    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST_Q_REQUIRES(C0038, VIRTIO_PCI_DEVICE_CONSOLE,
                         test_console_ctrl_port_at_max,
                         "PORT_OPEN with port_id equal to max_nr_ports",
                         VIRTIO_SPEC_V1_2, "5.3.4",
                         3, (1ULL << VIRTIO_CONSOLE_F_MULTIPORT), 4);

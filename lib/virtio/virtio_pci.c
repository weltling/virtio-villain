/* SPDX-License-Identifier: Apache-2.0 */
#include "virtio/virtio_pci.h"
#include "virtio/virtio_spec.h"
#include "rig/pci.h"
#include "rig/cmdline.h"
#include "rig/util.h"

#include <fcntl.h>
#include <string.h>
#include <unistd.h>

struct virtio_caps {
    uint8_t  common_bar;
    uint32_t common_offset;
    uint32_t common_length;
    uint8_t  notify_bar;
    uint32_t notify_offset;
    uint32_t notify_length;
    uint32_t notify_off_multiplier;
    uint8_t  device_bar;
    uint32_t device_offset;
    uint32_t device_length;
    uint8_t  isr_bar;
    uint32_t isr_offset;
    uint32_t isr_length;
    uint8_t  pci_cfg_cap_offset; /* for VIRTIO_PCI_CAP_PCI_CFG */
    uint8_t  shared_memory_bar;
    uint8_t  shared_memory_id;
    uint64_t shared_memory_offset;
    uint64_t shared_memory_length;
};

static int parse_caps(const char *slot, struct virtio_caps *caps)
{
    int fd = pci_cfg_open(slot);
    if (fd < 0)
        return -1;

    struct pci_cap_iterator iterator = {0};
    uint8_t cap_id;
    int cap_ptr;
    char error[128];
    memset(caps, 0, sizeof(*caps));

    while ((cap_ptr = pci_cap_next(fd, &iterator, &cap_id, error, sizeof(error))) > 0) {
        /* Vendor specific capability (0x09) for virtio */
        if (cap_id == 0x09) {
            uint8_t cfg_type = pci_cfg_read8(fd, cap_ptr + 3);
            uint8_t bar = pci_cfg_read8(fd, cap_ptr + 4);
            uint32_t offset = pci_cfg_read32(fd, cap_ptr + 8);
            uint32_t length = pci_cfg_read32(fd, cap_ptr + 12);

            if (cfg_type == VIRTIO_PCI_CAP_COMMON_CFG) {
                caps->common_bar = bar;
                caps->common_offset = offset;
                caps->common_length = length;
            } else if (cfg_type == VIRTIO_PCI_CAP_NOTIFY_CFG) {
                caps->notify_bar = bar;
                caps->notify_offset = offset;
                caps->notify_length = length;
                caps->notify_off_multiplier = pci_cfg_read32(fd, cap_ptr + 16);
            } else if (cfg_type == VIRTIO_PCI_CAP_DEVICE_CFG) {
                caps->device_bar = bar;
                caps->device_offset = offset;
                caps->device_length = length;
            } else if (cfg_type == VIRTIO_PCI_CAP_ISR_CFG) {
                caps->isr_bar = bar;
                caps->isr_offset = offset;
                caps->isr_length = length;
            } else if (cfg_type == VIRTIO_PCI_CAP_PCI_CFG) {
                caps->pci_cfg_cap_offset = cap_ptr;
            } else if (cfg_type == VIRTIO_PCI_CAP_SHARED_MEM) {
                caps->shared_memory_bar = bar;
                caps->shared_memory_id = pci_cfg_read8(fd, cap_ptr + 5);
                caps->shared_memory_offset =
                    offset | ((uint64_t)pci_cfg_read32(fd, cap_ptr + 16) << 32);
                caps->shared_memory_length =
                    length | ((uint64_t)pci_cfg_read32(fd, cap_ptr + 20) << 32);
            }
        }
    }
    close(fd);
    if (cap_ptr < 0) {
        fprintf(stderr, RIG_TAG "-pci-capability %s\n", error);
        return -1;
    }
    return (caps->common_length > 0) ? 0 : -1;
}

int virtio_pci_attach(uint16_t device_id, struct virtio_dev *dev)
{
    dev->mmio = NULL;
    dev->device_id = device_id;
    pci_enable(dev->slot);

    struct virtio_caps caps;
    if (parse_caps(dev->slot, &caps) < 0)
        return -1;

    dev->bar = pci_map_bar(dev->slot, caps.common_bar);
    if (!dev->bar)
        return -1;
    dev->bar_phys = pci_bar_phys(dev->slot, caps.common_bar);

    dev->common = (volatile struct virtio_pci_common_cfg *)
        ((char *)dev->bar + caps.common_offset);
    dev->common_phys = dev->bar_phys + caps.common_offset;
    dev->notify_base = (volatile uint16_t *)
        ((char *)dev->bar + caps.notify_offset);
    dev->notify_off_multiplier = caps.notify_off_multiplier;
    dev->notify_length = caps.notify_length;
    dev->common_length = caps.common_length;

    if (caps.device_length > 0) {
        dev->device_cfg = (volatile void *)
            ((char *)dev->bar + caps.device_offset);
        dev->device_cfg_length = caps.device_length;
    } else {
        dev->device_cfg = NULL;
        dev->device_cfg_length = 0;
    }

    if (caps.isr_length > 0) {
        dev->isr = (volatile uint8_t *)
            ((char *)dev->bar + caps.isr_offset);
        dev->isr_length = caps.isr_length;
    } else {
        dev->isr = NULL;
        dev->isr_length = 0;
    }

    dev->pci_cfg_cap_offset = caps.pci_cfg_cap_offset;
    dev->shared_memory_bar = caps.shared_memory_bar;
    dev->shared_memory_id = caps.shared_memory_id;
    dev->shared_memory_offset = caps.shared_memory_offset;
    dev->shared_memory_length = caps.shared_memory_length;

    return 0;
}

int virtio_pci_find_slot(uint16_t device_id, const char *skip_bdf,
                          char *slot, size_t len)
{
    char cmdline[4096], value[4096], boot_bdf[13];
    const char *skipped[] = {skip_bdf, NULL};
    if (!rig_cmdline_read(cmdline, sizeof(cmdline)))
        rig_die("Cannot read complete kernel command line for PCI discovery");
    if (rig_cmdline_value(cmdline, "vv.boot_pci", value, sizeof(value))) {
        unsigned domain, bus, device, function;
        int consumed = 0;
        if (sscanf(value, "%4x:%2x:%2x.%1x%n",
                   &domain, &bus, &device, &function, &consumed) != 4 ||
            value[consumed] || domain > 0xffff || bus > 0xff ||
            device > 31 || function > 7)
            rig_die("Invalid vv.boot_pci value: %s", value);
        snprintf(boot_bdf, sizeof(boot_bdf), "%04x:%02x:%02x.%x",
                 domain, bus, device, function);
        skipped[1] = boot_bdf;
    }
    return pci_find_device_excluding(VIRTIO_PCI_VENDOR, device_id,
                                     skipped, 2, slot, len);
}

/*
 * Device agnostic tests register with device_id 0. Every modern virtio
 * device exposes the common configuration structure those tests
 * exercise, so attach to the first known device type that is present
 * rather than looking for a nonexistent device with ID 0.
 */
static int virtio_pci_find_any(struct virtio_dev *dev)
{
    static const uint16_t ids[] = {
#define X(name) VIRTIO_PCI_DEVICE_##name,
        VIRTIO_PCI_DEVICE_IDS(X)
#undef X
    };
    for (size_t i = 0; i < sizeof(ids) / sizeof(ids[0]); i++) {
        if (virtio_pci_find_slot(ids[i], NULL, dev->slot, sizeof(dev->slot)) == 0)
            return virtio_pci_attach(ids[i], dev);
    }
    return -1;
}

int virtio_pci_find(uint16_t device_id, struct virtio_dev *dev)
{
    if (device_id == 0)
        return virtio_pci_find_any(dev);
    if (virtio_pci_find_slot(device_id, NULL, dev->slot, sizeof(dev->slot)) < 0)
        return -1;
    return virtio_pci_attach(device_id, dev);
}

int virtio_pci_init_features(struct virtio_dev *dev, unsigned __int128 wanted)
{
    volatile struct virtio_pci_common_cfg *cfg = dev->common;

    /* Reset. Per spec 4.1.4.3.1, the driver MUST re-read device_status
     * to ensure the reset has completed before proceeding. The device
     * may take an arbitrary amount of wall time to acknowledge the
     * reset under host CPU contention. */
    cfg->device_status = 0;
    __sync_synchronize();
    for (int i = 0; i < 1000; i++) {
        __sync_synchronize();
        if (cfg->device_status == 0)
            break;
        usleep(1000);
    }
    if (cfg->device_status != 0)
        return -1;

    /* Acknowledge */
    cfg->device_status = VIRTIO_STATUS_ACKNOWLEDGE;
    __sync_synchronize();

    /* Driver */
    cfg->device_status |= VIRTIO_STATUS_DRIVER;
    __sync_synchronize();

    /*
     * Negotiate the requested feature bits, restricted to what the
     * device actually offers. A test that needs a feature the device
     * does not offer will observe its absence and skip. All four
     * 32-bit feature words are read and written so features at bit 64
     * and above (for example RSS_CONTEXT and the tunnel offloads) can
     * be negotiated too.
     */
    unsigned __int128 offered = 0;
    for (unsigned w = 0; w < 4; w++) {
        cfg->device_feature_select = w;
        __sync_synchronize();
        offered |= (unsigned __int128)cfg->device_feature << (32 * w);
    }
    unsigned __int128 neg =
        (wanted | ((uint64_t)virtio_pci_base_features_hi(dev) << 32)) & offered;

    for (unsigned w = 0; w < 4; w++) {
        cfg->driver_feature_select = w;
        cfg->driver_feature = (uint32_t)(neg >> (32 * w));
    }
    cfg->device_status |= VIRTIO_STATUS_FEATURES_OK;
    __sync_synchronize();

    /* Per spec 2.2.2 / 2.1.2, the FEATURES_OK acceptance is signalled
     * by the device leaving the bit set on read back. Under host CPU
     * contention the VMM may not have processed the write before the
     * guest reads. Poll for acceptance instead of failing on the very
     * first read. */
    for (int i = 0; i < 1000; i++) {
        __sync_synchronize();
        if (cfg->device_status & VIRTIO_STATUS_FEATURES_OK)
            return 0;
        usleep(1000);
    }
    return -1;
}

int virtio_pci_init(struct virtio_dev *dev)
{
    return virtio_pci_init_features(dev, 0);
}

void virtio_pci_reset(struct virtio_dev *dev)
{
    volatile struct virtio_pci_common_cfg *cfg = dev->common;

    cfg->device_status = 0;
    __sync_synchronize();
    /* Wait for the device to confirm reset (spec 4.1.4.3.1). */
    for (int i = 0; i < 1000; i++) {
        __sync_synchronize();
        if (cfg->device_status == 0)
            return;
        usleep(1000);
    }
}

int virtio_pci_queue_reset(struct virtio_dev *dev, uint16_t queue)
{
    volatile struct virtio_pci_common_cfg *cfg = dev->common;

    if (dev->common_length < offsetof(struct virtio_pci_common_cfg, queue_reset)
                             + sizeof(cfg->queue_reset))
        return -1;
    cfg->queue_select = queue;
    __sync_synchronize();
    cfg->queue_reset = 1;
    __sync_synchronize();

    /*
     * Spec 4.1.4.3.2 requires queue_reset to clear before the driver
     * considers reset complete. queue_enable can clear earlier.
     */
    for (int i = 0; i < 1000; i++) {
        __sync_synchronize();
        if (cfg->queue_reset == 0 && cfg->queue_enable == 0)
            return 0;
        usleep(1000);
    }
    return -1;
}

void virtio_pci_kick(struct virtio_dev *dev, uint16_t queue)
{
    volatile struct virtio_pci_common_cfg *cfg = dev->common;
    cfg->queue_select = queue;
    __sync_synchronize();
    uint16_t off = cfg->queue_notify_off;
    volatile uint16_t *addr = (volatile uint16_t *)
        ((char *)dev->notify_base + off * dev->notify_off_multiplier);
    *addr = queue;
    __sync_synchronize();
}

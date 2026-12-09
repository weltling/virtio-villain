/* SPDX-License-Identifier: Apache-2.0 */
#ifndef VV_FEATURE_SUBSET_H
#define VV_FEATURE_SUBSET_H

#include "virtio/virtio_test.h"

static inline unsigned __int128 vv_offered_features(struct virtio_dev *dev)
{
    volatile struct virtio_pci_common_cfg *cfg = dev->common;
    unsigned __int128 offered = 0;
    for (unsigned word = 0; word < 4; word++) {
        cfg->device_feature_select = word;
        __sync_synchronize();
        offered |= (unsigned __int128)cfg->device_feature << (32 * word);
    }
    return offered;
}

/* Negotiate features from reset and report whether FEATURES_OK stays. */
static inline int vv_features_accepted(struct virtio_dev *dev,
                                       unsigned __int128 features)
{
    volatile struct virtio_pci_common_cfg *cfg = dev->common;
    virtio_pci_reset(dev);
    cfg->device_status = VIRTIO_STATUS_ACKNOWLEDGE;
    __sync_synchronize();
    cfg->device_status = VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER;
    for (unsigned word = 0; word < 4; word++) {
        cfg->driver_feature_select = word;
        __sync_synchronize();
        cfg->driver_feature = (uint32_t)(features >> (32 * word));
    }
    cfg->device_status = VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER |
                         VIRTIO_STATUS_FEATURES_OK;
    for (int i = 0; i < 100; i++) {
        __sync_synchronize();
        if (cfg->device_status & VIRTIO_STATUS_FEATURES_OK)
            return 1;
        usleep(1000);
    }
    return 0;
}

/*
 * Spec 2.2.2: the device SHOULD accept any valid subset. For each
 * offered feature, drop it and let close() drop the features that
 * depend on it. Features the device MAY require stay accepted.
 */
static inline test_result_t vv_check_feature_subsets(
    struct virtio_dev *dev, unsigned __int128 (*close)(unsigned __int128))
{
    const unsigned __int128 kept =
        ((unsigned __int128)1 << VIRTIO_F_VERSION_1) |
        ((unsigned __int128)1 << VIRTIO_F_ACCESS_PLATFORM) |
        ((unsigned __int128)1 << VIRTIO_F_ORDER_PLATFORM);
    unsigned __int128 offered = vv_offered_features(dev);
    if (close)
        offered = close(offered);
    if (!vv_features_accepted(dev, offered))
        TREJECT("all offered features were refused");
    for (unsigned bit = 0; bit < 128; bit++) {
        unsigned __int128 mask = (unsigned __int128)1 << bit;
        if (!(offered & mask) || (kept & mask))
            continue;
        unsigned __int128 subset = offered & ~mask;
        if (close)
            subset = close(subset);
        if (!vv_features_accepted(dev, subset))
            TREJECT("valid subset without feature %u was refused", bit);
    }
    return TEST_PASS;
}

#endif

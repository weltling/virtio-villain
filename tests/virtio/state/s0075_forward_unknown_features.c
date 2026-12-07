/* SPDX-License-Identifier: Apache-2.0 */
/*
 * S0075: forward_compat_unknown_features
 *
 * Offer feature bits beyond what the device advertises and verify
 * the device handles FEATURES_OK correctly. Spec v1.3 2.2.1: the
 * device must not accept FEATURES_OK for a set that is not a valid
 * subset. Spec 4.1.4.3.1 lets it ignore writes of unoffered bits
 * and present 0 for them, so acceptance fails only when those bits
 * are still presented in driver_feature.
 */
#include "virtio/virtio_test.h"

static test_result_t test_forward_unknown_features(struct virtio_dev *dev)
{
    volatile struct virtio_pci_common_cfg *cfg = dev->common;

    virtio_pci_reset(dev);
    cfg->device_status = VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER;
    __sync_synchronize();

    cfg->device_feature_select = 1;
    __sync_synchronize();
    uint32_t dev_feats1 = cfg->device_feature;

    /* Read device features from page 0 */
    cfg->device_feature_select = 0;
    __sync_synchronize();
    uint32_t dev_feats0 = cfg->device_feature;

    /* Write driver features with extra unknown bits set */
    cfg->driver_feature_select = 0;
    __sync_synchronize();
    cfg->driver_feature = dev_feats0 | 0x80000000;  /* Set bit 31 */

    /* Also set unknown bits in feature page 1 */
    cfg->driver_feature_select = 1;
    __sync_synchronize();
    cfg->driver_feature = 0xFFFF0000;  /* Bits 48-63 unknown */

    /* Attempt to set FEATURES_OK */
    cfg->device_status = VIRTIO_STATUS_ACKNOWLEDGE |
                         VIRTIO_STATUS_DRIVER |
                         VIRTIO_STATUS_FEATURES_OK;
    __sync_synchronize();

    usleep(10000);
    if (!(cfg->device_status & VIRTIO_STATUS_FEATURES_OK))
        return TEST_PASS;

    cfg->driver_feature_select = 0;
    __sync_synchronize();
    uint32_t presented0 = cfg->driver_feature & ~dev_feats0;
    cfg->driver_feature_select = 1;
    __sync_synchronize();
    uint32_t presented1 = cfg->driver_feature & ~dev_feats1;
    if (presented0 || presented1)
        TFAIL("FEATURES_OK accepted with unoffered bits 0x%08x%08x",
              presented1, presented0);
    return TEST_PASS;
}

REGISTER_TEST_DEV(S0075, VIRTIO_PCI_DEVICE_BLK, test_forward_unknown_features,
                  "FEATURES_OK with unknown feature bits set",
                  VIRTIO_SPEC_V1_3, "2.2");

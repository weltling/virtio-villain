/* SPDX-License-Identifier: Apache-2.0 */
/*
 * C0201: Verify emergency write output at the host.
 *
 * Spec 5.3.6.2: the device MUST allow a write to emerg_wr and SHOULD
 * transmit the lower byte written to an appropriate output. Write a
 * marker one byte at a time and let the host compare the console
 * output. Missing output is REJECT and altered output is FAIL.
 */
#include "virtio/host_sync.h"

#define C0201_MESSAGE "vv-c0201-emergency\n"

static test_result_t emergency_write(struct virtio_dev *dev,
                                     struct vv_host_sync *sync)
{
    volatile uint32_t *emerg = (volatile uint32_t *)
        ((volatile uint8_t *)dev->device_cfg +
         offsetof(struct virtio_console_config, emerg_wr));
    for (const char *c = C0201_MESSAGE; *c; c++) {
        *emerg = (uint8_t)*c;
        __sync_synchronize();
    }
    if (dev->common->device_status == 0)
        TWEDGED("device_status reads 0 after the emergency writes");
    puts("vv-c0201-written");
    fflush(stdout);
    unsigned matched;
    VV_TRY(vv_host_sync_wait(sync, "vv-c0201-verified", "vv-c0201-missing",
                             &matched));
    if (matched)
        TREJECT("emergency write output did not reach the host");
    return TEST_PASS;
}

static test_result_t test_console_emergency_output(struct virtio_dev *dev)
{
    if (!dev->device_cfg ||
        dev->device_cfg_length < sizeof(struct virtio_console_config))
        return TEST_SKIP;
    if (!virtio_pci_feature_offered(dev, VIRTIO_CONSOLE_F_EMERG_WRITE))
        return TEST_SKIP;

    struct vv_host_sync sync = {0};
    test_result_t result = vv_host_sync_open(&sync);
    if (result == TEST_PASS)
        result = emergency_write(dev, &sync);
    test_result_t cleanup = vv_host_sync_close(&sync);
    return result == TEST_PASS ? cleanup : result;
}

REGISTER_TEST_DEV(C0201, VIRTIO_PCI_DEVICE_CONSOLE,
                  test_console_emergency_output,
                  "Console peer verifies emergency write output",
                  VIRTIO_SPEC_V1_2, "5.3.6.2");

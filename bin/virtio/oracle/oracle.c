/* SPDX-License-Identifier: Apache-2.0 */
/*
 * CLI entry point and test dispatch for the x86-64 Linux userspace Virtio
 * oracle runner.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "oracle_internal.h"

#include "rig/util.h"
#include "virtio/virtio_mmio.h"
#include "virtio/virtio_pci.h"
#include "virtio/virtio_test.h"
#include "virtio/vring.h"
#include "virtio/vring_packed.h"

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define QUEUE_SIZE    16u
#define VV_MAX_QUEUES 16u

int vv_wait_scale = 1;

static const char *g_oracle_path;
static bool g_singleport;
static bool g_no_emerg;

static uint16_t queue_size_for(struct virtio_dev *dev, uint16_t q)
{
    dev->common->queue_select = q;
    __sync_synchronize();
    uint16_t m = dev->common->queue_size;
    return (m != 0 && QUEUE_SIZE > m) ? m : QUEUE_SIZE;
}

static uint16_t test_queue_for(const struct test_entry *t, uint16_t nq)
{
    if (t->queue_idx == 0xFF)
        return nq - 1;
    if (t->queue_idx > 0)
        return t->queue_idx - 1;
    if (nq > 1 && (t->device_id == VIRTIO_PCI_DEVICE_NET ||
                   t->device_id == VIRTIO_PCI_DEVICE_VSOCK))
        return 1;
    return 0;
}

static test_result_t apply_xfail(const struct test_entry *t, test_result_t r)
{
    if (!(t->flags & TEST_FLAG_XFAIL))
        return r;
    if (r == TEST_PASS)
        return TEST_XPASS;
    if (r == TEST_SKIP)
        return r;
    return TEST_XFAIL;
}

static int run_single_test(struct test_entry *t)
{
    bool is_mmio = (t->flags & TEST_FLAG_MMIO) != 0;
    uint16_t active_dev_id = (is_mmio || t->device_id == 0)
                             ? VIRTIO_PCI_DEVICE_BLK : t->device_id;

    ram_init_arena();
    mmio_bridge_init_traps();
    pci_emu_init(active_dev_id, is_mmio);
    atexit(pci_emu_cleanup);

    dev_client_set_config(g_oracle_path, active_dev_id, is_mmio,
                          g_singleport, g_no_emerg);
    mmio_bridge_start_worker();

    test_result_t r = TEST_FAIL;
    if (is_mmio) {
        struct virtio_mmio_dev dev;
        if (virtio_mmio_find(&dev) < 0) {
            r = TEST_SKIP;
        } else {
            r = ((test_mmio_fn)t->fn)(&dev);
            virtio_mmio_reset(&dev);
        }
    } else if (t->flags & TEST_FLAG_PACKED) {
        struct virtio_dev dev;
        if (virtio_pci_find(t->device_id, &dev) < 0) {
            r = TEST_SKIP;
        } else {
            int init_rc = virtio_pci_init_packed(&dev);
            if (init_rc == -ENOTSUP) {
                r = TEST_SKIP;
            } else if (init_rc < 0) {
                r = TEST_FAIL;
            } else {
                uint16_t nq = dev.common->num_queues ? dev.common->num_queues : 1;
                struct vring_packed qs[VV_MAX_QUEUES];
                for (uint16_t q = 0; q < nq && q < VV_MAX_QUEUES; ++q) {
                    vring_packed_alloc(&qs[q], queue_size_for(&dev, q));
                    vring_packed_attach(&dev, &qs[q], q);
                }
                uint16_t tq = test_queue_for(t, nq);
                if (tq >= nq || tq >= VV_MAX_QUEUES) {
                    r = TEST_SKIP;
                } else {
                    dev.common->device_status |= VIRTIO_STATUS_DRIVER_OK;
                    __sync_synchronize();
                    r = ((test_packed_fn)t->fn)(&dev, &qs[tq]);
                    virtio_pci_reset(&dev);
                }
            }
        }
    } else {
        struct virtio_dev dev;
        if (virtio_pci_find(t->device_id, &dev) < 0) {
            r = TEST_SKIP;
        } else if (virtio_pci_init_features(&dev, t->required_features) < 0) {
            r = TEST_FAIL;
        } else {
            uint16_t nq = dev.common->num_queues ? dev.common->num_queues : 1;
            struct vring qs[VV_MAX_QUEUES];
            for (uint16_t q = 0; q < nq && q < VV_MAX_QUEUES; ++q) {
                vring_alloc(&qs[q], queue_size_for(&dev, q));
                vring_attach(&dev, &qs[q], q);
            }
            uint16_t tq = test_queue_for(t, nq);
            if (tq >= nq || tq >= VV_MAX_QUEUES) {
                r = TEST_SKIP;
            } else {
                dev.common->device_status |= VIRTIO_STATUS_DRIVER_OK;
                __sync_synchronize();
                if (t->flags & TEST_FLAG_CONTROL_Q)
                    r = ((test_dual_q_fn)t->fn)(&dev, &qs[0], &qs[tq]);
                else if (t->flags & TEST_FLAG_DUAL_Q)
                    r = ((test_dual_q_fn)t->fn)(&dev, &qs[tq], &qs[nq - 1]);
                else if (t->flags & TEST_FLAG_DEV_ONLY)
                    r = ((test_dev_fn)t->fn)(&dev);
                else
                    r = ((test_fn)t->fn)(&dev, &qs[tq]);
                virtio_pci_reset(&dev);
            }
        }
    }

    r = apply_xfail(t, r);
    printf("[%s] %s\n", rig_result_name(r), t->name);
    fflush(stdout);

    /*
     * Tear down SIGSEGV trap mappings before stopping the worker thread so
     * no late access can enter mmio_bridge_rpc() after shutdown.
     */
    mmio_bridge_cleanup_traps();
    mmio_bridge_stop_worker();
    pci_emu_cleanup();
    ram_cleanup_arena();
    return (r == TEST_FAIL || r == TEST_WEDGED || r == TEST_XPASS) ? 1 : 0;
}

static void print_usage(FILE *f, const char *prog)
{
    fprintf(f,
            "Usage:\n"
            "  %s --list | --list-tsv\n"
            "  %s [--oracle PATH] [--singleport] [--no-emerg] <TEST>\n"
            "\n"
            "Options:\n"
            "  --list, --list-tsv  Print compiled tests as TSV (id, desc, spec, sec, dev_id, flags)\n"
            "  --oracle PATH       Path to DEV_* oracle binary (overrides LEAN_VIRTIO_ORACLE)\n"
            "  --singleport        Configure console oracle without VIRTIO_CONSOLE_F_MULTIPORT\n"
            "  --no-emerg          Configure console oracle without VIRTIO_CONSOLE_F_EMERG_WRITE\n"
            "  -h, --help          Show this help\n",
            prog, prog);
}

static void list_tests_tsv(void)
{
    for (int j = 0; j < test_count(); ++j) {
        struct test_entry *t = test_get(j);
        printf("%s\t%s\t%u.%u\t%s\t0x%04x\t%u\n",
               t->name, t->desc, t->spec_version >> 8,
               t->spec_version & 0xff, t->spec_section,
               t->device_id, t->flags);
    }
}

int main(int argc, char **argv)
{
    const char *name = NULL;

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            print_usage(stdout, argv[0]);
            return 0;
        }
        if (strcmp(argv[i], "--list") == 0 ||
            strcmp(argv[i], "--list-tsv") == 0) {
            list_tests_tsv();
            return 0;
        }
        if (strcmp(argv[i], "--oracle") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "error: --oracle requires a path\n");
                return 2;
            }
            g_oracle_path = argv[++i];
        } else if (strcmp(argv[i], "--singleport") == 0) {
            g_singleport = true;
        } else if (strcmp(argv[i], "--no-emerg") == 0) {
            g_no_emerg = true;
        } else if (argv[i][0] == '-') {
            fprintf(stderr, "Unknown option: %s\n", argv[i]);
            print_usage(stderr, argv[0]);
            return 2;
        } else if (name) {
            fprintf(stderr, "error: unexpected extra argument: %s\n", argv[i]);
            print_usage(stderr, argv[0]);
            return 2;
        } else {
            name = argv[i];
        }
    }

    if (!name) {
        print_usage(stderr, argv[0]);
        return 2;
    }
    struct test_entry *t = test_find(name);
    if (!t) {
        fprintf(stderr, "Unknown test: %s\n", name);
        return 2;
    }
    return run_single_test(t);
}

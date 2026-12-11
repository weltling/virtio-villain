/* SPDX-License-Identifier: Apache-2.0 */
#include <assert.h>
#include <string.h>
#include <sys/mman.h>

#include "virtio/virtio_test.h"

int vv_wait_scale = 1;

static _Alignas(8) struct virtio_pci_common_cfg cfg;
static struct vring *active_ring;
static uint16_t expected_queue;
static int expect_writable;
static int polling_complete;
static int wedge_on_kick;
static unsigned kicks;
static unsigned attach_calls;
static struct virtio_console_control seen_msgs[4];
static uint32_t seen_lens[4];
static unsigned seen_count;
static uint16_t last_avail_idx;

extern void __real_vring_submit(struct vring *vr, uint16_t head);

ssize_t __wrap_pread(int fd, void *buffer, size_t count, off_t offset)
{
    (void)fd;
    assert(count == sizeof(uint64_t));
    *(uint64_t *)buffer = (1ULL << 63) | ((uint64_t)offset / 8);
    return sizeof(uint64_t);
}

int __wrap_usleep(useconds_t interval)
{
    (void)interval;
    return 0;
}

void __wrap_vring_attach(struct virtio_dev *dev, struct vring *vr,
                         uint16_t queue)
{
    (void)dev;
    (void)vr;
    (void)queue;
    attach_calls++;
}

void __wrap_vring_submit(struct vring *vr, uint16_t head)
{
    __real_vring_submit(vr, head);
    if (polling_complete && vr == active_ring) {
        vr->used->ring[vr->used->idx % vr->size] =
            (struct vring_used_elem){ .id = head, .len = 0 };
        vr->used->idx++;
    }
}

void __wrap_virtio_pci_kick(struct virtio_dev *dev, uint16_t queue)
{
    (void)dev;
    assert(queue == expected_queue);
    assert(active_ring != NULL);
    assert(active_ring->avail->idx == (uint16_t)(last_avail_idx + 1));

    uint16_t head =
        active_ring->avail->ring[last_avail_idx % active_ring->size];
    assert(head < active_ring->size);

    struct vring_desc d = active_ring->desc[head];
    assert((d.flags & (VRING_DESC_F_NEXT | VRING_DESC_F_INDIRECT)) == 0);
    if (expect_writable)
        assert((d.flags & VRING_DESC_F_WRITE) != 0);
    else
        assert((d.flags & VRING_DESC_F_WRITE) == 0);

    if (seen_count < sizeof(seen_lens) / sizeof(seen_lens[0])) {
        seen_lens[seen_count] = d.len;
        if (!expect_writable &&
            d.len >= sizeof(struct virtio_console_control)) {
            memcpy(&seen_msgs[seen_count], (const void *)(uintptr_t)d.addr,
                   sizeof(seen_msgs[0]));
        }
        seen_count++;
    }

    last_avail_idx++;
    kicks++;

    if (wedge_on_kick) {
        cfg.device_status = 0;
        return;
    }

    if (!expect_writable && !polling_complete) {
        active_ring->used->ring[active_ring->used->idx % active_ring->size] =
            (struct vring_used_elem){ .id = head, .len = 0 };
        active_ring->used->idx++;
    }
}

static uint16_t expected_queue_for(const char *name)
{
    return !strcmp(name, "C0045") ? 2 : 3;
}

static void *alloc_guarded_cfg(const void *src, size_t len)
{
    long ps = sysconf(_SC_PAGESIZE);
    assert(ps > 0);
    size_t page_size = (size_t)ps;
    assert(len > 0 && len <= page_size);
    uint8_t *pages = mmap(NULL, 2 * page_size, PROT_READ | PROT_WRITE,
                          MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    assert(pages != MAP_FAILED);
    assert(mprotect(pages + page_size, page_size, PROT_NONE) == 0);
    uint8_t *buf = pages + page_size - len;
    memcpy(buf, src, len);
    return buf;
}

static void check_registry(void)
{
    static const char *const names[] = {
        "C0032", "C0033", "C0034", "C0038", "C0039", "C0040", "C0041",
        "C0043", "C0044", "C0045", "C0046", "C0047", "C0048",
    };
    const unsigned expected_count = sizeof(names) / sizeof(names[0]);

    assert(test_count() == (int)expected_count);
    for (unsigned i = 0; i < expected_count; i++) {
        struct test_entry *entry = test_find(names[i]);
        assert(entry != NULL);
        assert(entry->device_id == VIRTIO_PCI_DEVICE_CONSOLE);
        assert(entry->flags == 0);
        assert(entry->required_features ==
               (1ULL << VIRTIO_CONSOLE_F_MULTIPORT));
        assert(entry->min_queues == 4);
        assert(entry->queue_idx == expected_queue_for(names[i]) + 1);
    }
}

static void check_skip_without_multiport(void)
{
    _Alignas(8) struct virtio_console_config console_cfg = {
        .cols = 80, .rows = 24, .max_nr_ports = 4, .emerg_wr = 0,
    };
    struct virtio_dev dev = {
        .common = &cfg,
        .common_length = sizeof(cfg),
        .device_cfg = &console_cfg,
        .device_cfg_length = sizeof(console_cfg),
    };
    struct vring ring;

    memset(&cfg, 0, sizeof(cfg));
    cfg.device_feature = 0;
    cfg.device_status = VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER |
                        VIRTIO_STATUS_FEATURES_OK | VIRTIO_STATUS_DRIVER_OK;
    cfg.num_queues = 4;
    cfg.queue_size = 4;
    kicks = 0;
    attach_calls = 0;
    vring_alloc(&ring, 4);

    for (int i = 0; i < test_count(); i++) {
        struct test_entry *entry = test_get(i);
        assert(entry->queue_idx > 0);
        ring.queue = entry->queue_idx - 1;
        test_fn fn = (test_fn)entry->fn;
        assert(fn(&dev, &ring) == TEST_SKIP);
    }
    assert(kicks == 0);
    assert(attach_calls == 0);
}

static void run_entry(const char *name, uint16_t ring_size,
                      void *device_cfg, uint32_t device_cfg_length,
                      test_result_t expected_result, unsigned expected_kicks)
{
    struct test_entry *entry = test_find(name);
    assert(entry != NULL);
    assert(entry->queue_idx > 0);
    assert(entry->queue_idx - 1 == expected_queue_for(name));

    memset(&cfg, 0, sizeof(cfg));
    cfg.device_feature = (1u << VIRTIO_CONSOLE_F_MULTIPORT);
    cfg.device_status = VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER |
                        VIRTIO_STATUS_FEATURES_OK | VIRTIO_STATUS_DRIVER_OK;
    cfg.num_queues = 4;
    cfg.queue_size = ring_size;

    kicks = 0;
    attach_calls = 0;
    seen_count = 0;
    last_avail_idx = 0;
    memset(seen_msgs, 0, sizeof(seen_msgs));
    memset(seen_lens, 0, sizeof(seen_lens));

    struct virtio_dev dev = {
        .common = &cfg,
        .common_length = sizeof(cfg),
        .device_cfg = device_cfg,
        .device_cfg_length = device_cfg_length,
    };
    struct vring ring;
    vring_alloc(&ring, ring_size);
    ring.queue = entry->queue_idx - 1;

    active_ring = &ring;
    expected_queue = ring.queue;
    expect_writable = !strcmp(name, "C0045");

    test_fn fn = (test_fn)entry->fn;
    test_result_t result = fn(&dev, &ring);
    active_ring = NULL;

    assert(result == expected_result);
    assert(attach_calls == 0);
    assert(kicks == expected_kicks);
}

static void check_c0048_payloads(void)
{
    assert(seen_count == 2);
    assert(seen_msgs[0].id == 0 &&
           seen_msgs[0].event == VIRTIO_CONSOLE_PORT_OPEN &&
           seen_msgs[0].value == 1);
    assert(seen_msgs[1].id == 0 &&
           seen_msgs[1].event == VIRTIO_CONSOLE_PORT_OPEN &&
           seen_msgs[1].value == 0);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    const char *scenario = argv[1];

    _Alignas(8) struct virtio_console_config console_cfg = {
        .cols = 80, .rows = 24, .max_nr_ports = 4, .emerg_wr = 0,
    };

    if (!strcmp(scenario, "registry")) {
        check_registry();
    } else if (!strcmp(scenario, "skip-no-multiport")) {
        check_skip_without_multiport();
    } else if (!strcmp(scenario, "C0038-no-cfg")) {
        run_entry("C0038", 4, NULL, 0, TEST_FAIL, 0);
    } else if (!strcmp(scenario, "C0038-short-cfg-4")) {
        size_t len = offsetof(struct virtio_console_config, max_nr_ports);
        void *short_cfg = alloc_guarded_cfg(&console_cfg, len);
        run_entry("C0038", 4, short_cfg, (uint32_t)len, TEST_FAIL, 0);
    } else if (!strcmp(scenario, "C0038-short-cfg-7")) {
        size_t len = offsetof(struct virtio_console_config, max_nr_ports) +
                     sizeof(uint32_t) - 1;
        void *short_cfg = alloc_guarded_cfg(&console_cfg, len);
        run_entry("C0038", 4, short_cfg, (uint32_t)len, TEST_FAIL, 0);
    } else if (!strcmp(scenario, "C0038-min-cfg")) {
        size_t len = offsetof(struct virtio_console_config, max_nr_ports) +
                     sizeof(uint32_t);
        void *min_cfg = alloc_guarded_cfg(&console_cfg, len);
        run_entry("C0038", 4, min_cfg, (uint32_t)len, TEST_PASS, 1);
        assert(seen_count == 1);
        assert(seen_msgs[0].id == console_cfg.max_nr_ports &&
               seen_msgs[0].event == VIRTIO_CONSOLE_PORT_OPEN);
    } else if (!strcmp(scenario, "C0038-zero-ports")) {
        _Alignas(8) struct virtio_console_config bad = console_cfg;
        bad.max_nr_ports = 0;
        run_entry("C0038", 4, &bad, sizeof(bad), TEST_FAIL, 0);
    } else if (!strcmp(scenario, "C0038-all-ones-ports")) {
        _Alignas(8) struct virtio_console_config bad = console_cfg;
        bad.max_nr_ports = 0xFFFFFFFFU;
        run_entry("C0038", 4, &bad, sizeof(bad), TEST_FAIL, 0);
    } else if (!strcmp(scenario, "C0043-polling")) {
        polling_complete = 1;
        run_entry("C0043", 4, &console_cfg, sizeof(console_cfg), TEST_PASS, 1);
        assert(seen_count == 1 &&
               seen_msgs[0].event == VIRTIO_CONSOLE_DEVICE_READY);
    } else if (!strcmp(scenario, "C0045-wedged")) {
        wedge_on_kick = 1;
        run_entry("C0045", 4, &console_cfg, sizeof(console_cfg),
                  TEST_WEDGED, 1);
        assert(seen_count == 1 && seen_lens[0] == 64);
    } else if (!strcmp(scenario, "C0048-size1")) {
        run_entry("C0048", 1, &console_cfg, sizeof(console_cfg), TEST_PASS, 2);
        check_c0048_payloads();
    } else if (!strcmp(scenario, "C0038")) {
        run_entry("C0038", 4, &console_cfg, sizeof(console_cfg), TEST_PASS, 1);
        assert(seen_count == 1);
        assert(seen_msgs[0].id == console_cfg.max_nr_ports &&
               seen_msgs[0].event == VIRTIO_CONSOLE_PORT_OPEN);
    } else {
        unsigned want_kicks = !strcmp(scenario, "C0048") ? 2 : 1;
        run_entry(scenario, 4, &console_cfg, sizeof(console_cfg),
                  TEST_PASS, want_kicks);
        if (!strcmp(scenario, "C0034"))
            assert(seen_count == 1 && seen_lens[0] == 2);
        else if (!strcmp(scenario, "C0045"))
            assert(seen_count == 1 && seen_lens[0] == 64);
        else if (!strcmp(scenario, "C0048"))
            check_c0048_payloads();
    }
    return 0;
}

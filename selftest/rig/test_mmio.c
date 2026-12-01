/* SPDX-License-Identifier: Apache-2.0 */
#include "rig/mmio.h"
#include "rig/util.h"

#include <stdio.h>
#include <string.h>

static int tests_run;
static int tests_passed;

#define CHECK(cond, fmt, ...) do { \
    tests_run++; \
    if (!(cond)) { \
        printf("  [FAIL] " fmt "\n", ##__VA_ARGS__); \
    } else { \
        printf("  [PASS] " fmt "\n", ##__VA_ARGS__); \
        tests_passed++; \
    } \
} while (0)

static void test_mmio_accesses(void)
{
    volatile uint8_t bytes[] = { 0x5a, 0, 0xa5 };
    int matches = 1;
    for (unsigned i = 0; i < 256; i++) {
        bytes[1] = (uint8_t)i;
        if (rig_mmio_read8(bytes + 1) != i)
            matches = 0;
        rig_mmio_write8(bytes + 1, (uint8_t)(255 - i));
        if (bytes[1] != 255 - i)
            matches = 0;
    }
    CHECK(matches, "MMIO byte reads and writes preserve all 256 values");
    CHECK(bytes[0] == 0x5a && bytes[2] == 0xa5,
          "MMIO byte writes preserve adjacent bytes");

    volatile uint16_t halves[] = { 0x5aa5, 0, 0xa55a };
    static const uint16_t values16[] = { 0, 1, 0x1234, 0x8000, 0xffff };
    matches = 1;
    for (unsigned i = 0; i < sizeof(values16) / sizeof(values16[0]); i++) {
        halves[1] = values16[i];
        if (rig_mmio_read16(halves + 1) != values16[i])
            matches = 0;
        rig_mmio_write16(halves + 1, values16[i] ^ 0xffff);
        if (halves[1] != (uint16_t)(values16[i] ^ 0xffff))
            matches = 0;
    }
    CHECK(matches, "MMIO 16 bit reads and writes preserve values");
    CHECK(halves[0] == 0x5aa5 && halves[2] == 0xa55a,
          "MMIO 16 bit writes preserve adjacent fields");

    volatile uint32_t words[] = { 0x5aa55aa5, 0, 0xa55aa55a };
    static const uint32_t values32[] = {
        0, 1, 0x12345678, 0x80000000, 0xffffffff,
    };
    matches = 1;
    for (unsigned i = 0; i < sizeof(values32) / sizeof(values32[0]); i++) {
        words[1] = values32[i];
        if (rig_mmio_read32(words + 1) != values32[i])
            matches = 0;
        rig_mmio_write32(words + 1, ~values32[i]);
        if (words[1] != ~values32[i])
            matches = 0;
    }
    CHECK(matches, "MMIO 32 bit reads and writes preserve values");
    CHECK(words[0] == 0x5aa55aa5 && words[2] == 0xa55aa55a,
          "MMIO 32 bit writes preserve adjacent fields");
}

static void test_mmio_read_bytes(void)
{
    volatile uint8_t source[256];
    uint8_t copy[258];

    for (unsigned i = 0; i < sizeof(source); i++)
        source[i] = (uint8_t)i;
    memset(copy, 0xa5, sizeof(copy));
    rig_mmio_read_bytes(copy + 1, source, sizeof(source));

    int matches = 1;
    for (unsigned i = 0; i < sizeof(source); i++) {
        if (copy[i + 1] != (uint8_t)i)
            matches = 0;
    }
    CHECK(matches, "MMIO byte copy preserves all 256 byte values");
    CHECK(copy[0] == 0xa5 && copy[257] == 0xa5,
          "MMIO byte copy preserves destination boundaries");

    source[0] = 0x5a;
    rig_mmio_read_bytes(copy + 1, source, 1);
    CHECK(copy[1] == 0x5a && copy[2] == 1,
          "MMIO byte copy observes an updated value and exact length");
    rig_mmio_read_bytes(copy + 1, source, 0);
    CHECK(copy[1] == 0x5a, "zero length MMIO byte copy leaves output unchanged");
}

static void test_alloc_pages(void)
{
    unsigned char *pages = rig_alloc_pages(2);
    int zeroed = 1;
    for (size_t i = 0; i < 2 * PAGE_SIZE; i++) {
        if (pages[i])
            zeroed = 0;
    }
    CHECK(zeroed && ((uintptr_t)pages % PAGE_SIZE) == 0,
          "page allocation is aligned and zeroed");
}

int main(void)
{
    test_mmio_accesses();
    test_mmio_read_bytes();
    test_alloc_pages();
    printf("guest library: %d/%d passed\n", tests_passed, tests_run);
    return tests_passed == tests_run ? 0 : 1;
}

/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Host unit tests for bin/virtio/oracle/x86_mmio_decode.c.
 * Exercises real PROT_NONE / SIGSEGV traps under -O2 plus direct decoder
 * rejection cases.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#if !defined(__x86_64__) || !defined(__linux__)
#error "test_x86_mmio_decode requires x86-64 Linux"
#endif

#include "x86_mmio_decode.h"
#include "rig/mmio.h"
#include "virtio/virtio_pci.h"

#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

static uint8_t *g_trap_page;
static volatile uint8_t g_backing[4096];
static volatile unsigned g_reads;
static volatile unsigned g_writes;
static volatile uint32_t g_last_read_w;
static volatile uint32_t g_last_write_w;

static int failures;

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL: %s (line %d)\n", (msg), __LINE__); \
        failures++; \
    } \
} while (0)

static uint64_t on_read(uintptr_t addr, uint32_t width, void *ctx)
{
    (void)ctx;
    size_t off = (size_t)(addr - (uintptr_t)g_trap_page);
    uint64_t val = 0;
    for (uint32_t i = 0; i < width; ++i)
        val |= ((uint64_t)g_backing[off + i]) << (8u * i);
    g_reads++;
    g_last_read_w = width;
    return val;
}

static void on_write(uintptr_t addr, uint32_t width, uint64_t val, void *ctx)
{
    (void)ctx;
    size_t off = (size_t)(addr - (uintptr_t)g_trap_page);
    for (uint32_t i = 0; i < width; ++i)
        g_backing[off + i] = (uint8_t)(val >> (8u * i));
    g_writes++;
    g_last_write_w = width;
}

static void segv_handler(int sig, siginfo_t *si, void *uc)
{
    (void)sig;
    uintptr_t a = (uintptr_t)si->si_addr;
    uintptr_t base = (uintptr_t)g_trap_page;
    if (a < base || a >= base + 4096) {
        struct sigaction dfl;
        memset(&dfl, 0, sizeof(dfl));
        dfl.sa_handler = SIG_DFL;
        sigaction(SIGSEGV, &dfl, NULL);
        return;
    }
    if (x86_emulate_mmio_insn((ucontext_t *)uc, a, on_read, on_write, NULL) != 0)
        _exit(99);
}

static void test_trapped_loads_and_stores(void)
{
    volatile uint8_t *p8 = g_trap_page;
    volatile uint16_t *p16 = (volatile uint16_t *)(g_trap_page + 8);
    volatile uint32_t *p32 = (volatile uint32_t *)(g_trap_page + 16);
    volatile uint64_t *p64 = (volatile uint64_t *)(g_trap_page + 24);

    rig_mmio_write8(p8 + 1, 0xA5);
    CHECK(g_backing[1] == 0xA5 && g_last_write_w == 1, "8-bit write");
    CHECK(rig_mmio_read8(p8 + 1) == 0xA5 && g_last_read_w == 1, "8-bit read");

    rig_mmio_write16(p16, 0xBEEF);
    CHECK(rig_mmio_read16(p16) == 0xBEEF && g_last_read_w == 2, "16-bit rw");

    rig_mmio_write32(p32, 0x12345678u);
    CHECK(rig_mmio_read32(p32) == 0x12345678u && g_last_read_w == 4, "32-bit rw");

    *p64 = UINT64_C(0xFEDCBA9876543210);
    CHECK(*p64 == UINT64_C(0xFEDCBA9876543210) && g_last_read_w == 8, "64-bit rw");

    virtio_store64(g_trap_page + 32, UINT64_C(0x0123456789ABCDEF));
    CHECK(virtio_load64(g_trap_page + 32) == UINT64_C(0x0123456789ABCDEF),
          "virtio_store64/load64 split 32-bit access");

    /* Immediate stores */
    *p8 = 0x5Au;
    CHECK(g_backing[0] == 0x5Au, "imm8 store");
    *p16 = 0x1234u;
    CHECK(*p16 == 0x1234u, "imm16 store");
    *p32 = 0xCAFEBABEu;
    CHECK(*p32 == 0xCAFEBABEu, "imm32 store");
    *p64 = UINT64_C(0xFFFFFFFF80000001);
    CHECK(*p64 == UINT64_C(0xFFFFFFFF80000001), "sign-extended imm32->64 store");

    /* Signed loads (movsx / movsxd) */
    *(volatile int8_t *)(g_trap_page + 40) = -7;
    int64_t s8 = *(volatile int8_t *)(g_trap_page + 40);
    CHECK(s8 == -7, "movsx8 load");

    *(volatile int16_t *)(g_trap_page + 42) = -1234;
    int64_t s16 = *(volatile int16_t *)(g_trap_page + 42);
    CHECK(s16 == -1234, "movsx16 load");

    *(volatile int32_t *)(g_trap_page + 44) = -100000;
    int64_t s32 = *(volatile int32_t *)(g_trap_page + 44);
    CHECK(s32 == -100000, "movsxd32 load");
}

static void test_trapped_rmw_and_flags(void)
{
    volatile uint32_t *p32 = (volatile uint32_t *)(g_trap_page + 64);
    volatile uint8_t *p8 = g_trap_page + 80;

    /* Explicit inline asm for RMW ALU, bit tests, flags, and MOVZX */
    *p32 = 0x00000010u;
    __asm__ volatile("orl $0x05, (%0)" : : "r"(p32) : "cc", "memory");
    CHECK(*p32 == 0x00000015u, "asm RMW orl imm8");
    __asm__ volatile("andl $0x0F, (%0)" : : "r"(p32) : "cc", "memory");
    CHECK(*p32 == 0x00000005u, "asm RMW andl imm8");
    __asm__ volatile("addl $10, (%0)" : : "r"(p32) : "cc", "memory");
    CHECK(*p32 == 15u, "asm RMW addl imm8");
    __asm__ volatile("subl $3, (%0)" : : "r"(p32) : "cc", "memory");
    CHECK(*p32 == 12u, "asm RMW subl imm8");
    __asm__ volatile("xorl $0xFF, (%0)" : : "r"(p32) : "cc", "memory");
    CHECK(*p32 == 0xF3u, "asm RMW xorl imm8");

    uint32_t rhs = 0x0F00u;
    __asm__ volatile("orl %1, (%0)" : : "r"(p32), "r"(rhs) : "cc", "memory");
    CHECK(*p32 == 0xFF3u, "asm RMW orl r32");

    uint32_t acc = 0x000Du;
    __asm__ volatile("addl (%1), %0" : "+r"(acc) : "r"(p32) : "cc", "memory");
    CHECK(acc == 0x1000u, "asm ALU addl r, r/m");

    /* CMP and TEST flag updates */
    uint8_t zf = 0;
    uint8_t sf = 0;
    *p32 = 0x80000001u;
    __asm__ volatile("cmpl $0x80000001, (%1)\n\tsete %0"
                     : "=r"(zf) : "r"(p32) : "cc", "memory");
    CHECK(zf == 1, "cmpl imm32 sets ZF");
    __asm__ volatile("testl $0x80000000, (%1)\n\tsets %0"
                     : "=r"(sf) : "r"(p32) : "cc", "memory");
    CHECK(sf == 1, "testl imm32 sets SF");

    /* MOVZX 8->32 and 16->32 */
    *p8 = 0xFEu;
    uint32_t z8 = 0;
    __asm__ volatile("movzbl (%1), %0" : "=r"(z8) : "r"(p8) : "memory");
    CHECK(z8 == 0xFEu, "movzbl zero-extends");

    *(volatile uint16_t *)(g_trap_page + 82) = 0xABCDu;
    uint32_t z16 = 0;
    __asm__ volatile("movzwl (%1), %0"
                     : "=r"(z16) : "r"(g_trap_page + 82) : "memory");
    CHECK(z16 == 0xABCDu, "movzwl zero-extends");

    uint8_t cf = 0;
    *p32 = 0x00000100u;
    __asm__ volatile("btl $8, (%1)\n\tsetc %0"
                     : "=r"(cf) : "r"(p32) : "cc", "memory");
    CHECK(cf == 1, "bt imm8 bit set");

    __asm__ volatile("btl $7, (%1)\n\tsetc %0"
                     : "=r"(cf) : "r"(p32) : "cc", "memory");
    CHECK(cf == 0, "bt imm8 bit clear");

    uint32_t bit_idx = 8;
    __asm__ volatile("btl %2, (%1)\n\tsetc %0"
                     : "=r"(cf) : "r"(p32), "r"(bit_idx) : "cc", "memory");
    CHECK(cf == 1, "bt reg bit set");

    /* INC / DEC preserving CF */
    *p8 = 0xFEu;
    __asm__ volatile("stc\n\tincb (%1)\n\tsetc %0"
                     : "=r"(cf) : "r"(p8) : "cc", "memory");
    CHECK(*p8 == 0xFFu && cf == 1, "incb preserves CF");

    __asm__ volatile("clc\n\tdecb (%1)\n\tsetc %0"
                     : "=r"(cf) : "r"(p8) : "cc", "memory");
    CHECK(*p8 == 0xFEu && cf == 0, "decb preserves CF");

    /* NOT / NEG */
    *p8 = 0x0Fu;
    __asm__ volatile("notb (%0)" : : "r"(p8) : "memory");
    CHECK(*p8 == 0xF0u, "notb");
    __asm__ volatile("negb (%0)" : : "r"(p8) : "cc", "memory");
    CHECK(*p8 == 0x10u, "negb");

    /* XCHG */
    uint32_t xv = 0xAA551234u;
    *p32 = 0x11223344u;
    __asm__ volatile("xchgl %0, (%1)"
                     : "+r"(xv) : "r"(p32) : "memory");
    CHECK(xv == 0x11223344u && *p32 == 0xAA551234u, "xchgl");

    /* CMOVcc (taken and not taken) */
    uint64_t dst = UINT64_C(0x1111111122222222);
    *p32 = 0x33333333u;
    __asm__ volatile("cmp %2, %2\n\tcmovel (%1), %k0"
                     : "+r"(dst) : "r"(p32), "r"(bit_idx) : "cc", "memory");
    CHECK(dst == UINT64_C(0x0000000033333333), "cmovel taken zero-extends");

    dst = UINT64_C(0x1111111122222222);
    __asm__ volatile("cmp %2, %2\n\tcmovnel (%1), %k0"
                     : "+r"(dst) : "r"(p32), "r"(bit_idx) : "cc", "memory");
    CHECK(dst == UINT64_C(0x0000000022222222), "cmovnel not-taken zero-extends");

    /* High-byte register (AH) store/load without REX: pin base to RDI so no REX.B is needed */
    uint64_t rax_val = 0x0000AA00ULL;
    __asm__ volatile("movb %%ah, (%0)" : : "D"(p8), "a"(rax_val) : "memory");
    CHECK(*p8 == 0xAAu, "mov [mem], ah");
    *p8 = 0x55u;
    __asm__ volatile("movb (%1), %%ah" : "+a"(rax_val) : "D"(p8) : "memory");
    CHECK(((rax_val >> 8) & 0xFFu) == 0x55u, "mov ah, [mem]");

    /* Extended register (r12) load/store with REX.R */
    uint64_t r12_in = UINT64_C(0x0102030405060708);
    uint64_t r12_out = 0;
    volatile uint64_t *p64 = (volatile uint64_t *)(g_trap_page + 96);
    __asm__ volatile("movq %1, %%r12\n\tmovq %%r12, (%0)"
                     : : "r"(p64), "r"(r12_in) : "r12", "memory");
    __asm__ volatile("movq (%1), %%r12\n\tmovq %%r12, %0"
                     : "=r"(r12_out) : "r"(p64) : "r12", "memory");
    CHECK(r12_out == r12_in, "REX.R r12 64-bit rw");
}

static void test_decoder_rejects_invalid(void)
{
    ucontext_t uctx;
    memset(&uctx, 0, sizeof(uctx));

    /* Unsupported opcode (0x90 NOP) */
    uint8_t nop_insn[16] = { 0x90 };
    uctx.uc_mcontext.gregs[REG_RIP] = (greg_t)(uintptr_t)nop_insn;
    CHECK(x86_emulate_mmio_insn(&uctx, 0, on_read, on_write, NULL) == -1,
          "rejects unsupported opcode");

    /* Register-register ModRM (mod=3: mov eax, ebx = 89 D8) */
    uint8_t reg_reg[16] = { 0x89, 0xD8 };
    uctx.uc_mcontext.gregs[REG_RIP] = (greg_t)(uintptr_t)reg_reg;
    CHECK(x86_emulate_mmio_insn(&uctx, 0, on_read, on_write, NULL) == -1,
          "rejects mod=3 register-only operand");

    /* Overlong prefix sequence (> 15 bytes) */
    uint8_t long_pfx[16];
    memset(long_pfx, 0x66, sizeof(long_pfx));
    uctx.uc_mcontext.gregs[REG_RIP] = (greg_t)(uintptr_t)long_pfx;
    CHECK(x86_emulate_mmio_insn(&uctx, 0, on_read, on_write, NULL) == -1,
          "rejects overlong prefix stream");

    /* Truncated 15-byte SIB boundary: 13 legacy prefixes + opcode 0x8B + ModRM(mod=0,rm=4) */
    uint8_t sib_oob[16];
    memset(sib_oob, 0x2E, 13);
    sib_oob[13] = 0x8B;
    sib_oob[14] = 0x04; /* mod=0, reg=0, rm=4 (requires SIB at index 15) */
    sib_oob[15] = 0x24;
    uctx.uc_mcontext.gregs[REG_RIP] = (greg_t)(uintptr_t)sib_oob;
    CHECK(x86_emulate_mmio_insn(&uctx, 0, on_read, on_write, NULL) == -1,
          "rejects SIB byte past 15-byte limit");

    /* Unsupported 0x83 /2 (ADC) must reject without triggering on_read() */
    unsigned reads_before = g_reads;
    uint8_t adc_insn[16] = { 0x83, 0x10, 0x01 }; /* adcl $1, (%rax) */
    uctx.uc_mcontext.gregs[REG_RIP] = (greg_t)(uintptr_t)adc_insn;
    CHECK(x86_emulate_mmio_insn(&uctx, (uintptr_t)g_trap_page,
                                on_read, on_write, NULL) == -1 &&
          g_reads == reads_before,
          "rejects unsupported 0x83 /2 without side-effecting read");
}

int main(void)
{
    g_trap_page = mmap(NULL, 4096, PROT_NONE,
                       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (g_trap_page == MAP_FAILED) {
        perror("mmap");
        return 1;
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = segv_handler;
    sa.sa_flags = SA_SIGINFO;
    if (sigaction(SIGSEGV, &sa, NULL) != 0) {
        perror("sigaction");
        return 1;
    }

    test_trapped_loads_and_stores();
    test_trapped_rmw_and_flags();
    test_decoder_rejects_invalid();

    munmap(g_trap_page, 4096);
    if (failures) {
        fprintf(stderr, "x86_mmio_decode selftest failed (%d failures)\n",
                failures);
        return 1;
    }
    printf("x86_mmio_decode selftest passed (reads=%u writes=%u)\n",
           g_reads, g_writes);
    return 0;
}

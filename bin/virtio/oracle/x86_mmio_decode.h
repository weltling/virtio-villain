/* SPDX-License-Identifier: Apache-2.0 */
#ifndef VV_X86_MMIO_DECODE_H
#define VV_X86_MMIO_DECODE_H

#if !defined(__x86_64__) || !defined(__linux__)
#error "x86_mmio_decode requires x86-64 Linux"
#endif

#include <stdbool.h>
#include <stdint.h>
#include <ucontext.h>

typedef uint64_t (*mmio_read_cb)(uintptr_t addr, uint32_t width, void *ctx);
typedef void (*mmio_write_cb)(uintptr_t addr, uint32_t width, uint64_t val,
                              void *ctx);

/*
 * Decode and emulate the single x86-64 memory access instruction at
 * uctx->uc_mcontext.gregs[REG_RIP] faulting on fault_addr. Invokes on_read
 * and/or on_write, updates any destination GPR and RFLAGS, and advances RIP.
 * Returns 0 on success or -1 if the instruction cannot be decoded.
 */
int x86_emulate_mmio_insn(ucontext_t *uctx, uintptr_t fault_addr,
                          mmio_read_cb on_read, mmio_write_cb on_write,
                          void *ctx);

#endif /* VV_X86_MMIO_DECODE_H */

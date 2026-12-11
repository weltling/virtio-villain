/* SPDX-License-Identifier: Apache-2.0 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#if !defined(__x86_64__) || !defined(__linux__)
#error "x86_mmio_decode requires x86-64 Linux"
#endif

#include "x86_mmio_decode.h"

#include <string.h>

#define X86_MAX_INSN_LEN 15

#define RFLAGS_CF (1ULL << 0)
#define RFLAGS_PF (1ULL << 2)
#define RFLAGS_ZF (1ULL << 6)
#define RFLAGS_SF (1ULL << 7)
#define RFLAGS_OF (1ULL << 11)
#define RFLAGS_ARITH_MASK (RFLAGS_CF | RFLAGS_PF | RFLAGS_ZF | RFLAGS_SF | RFLAGS_OF)

/* Map x86-64 architectural register index (0..15) to ucontext gregs[] index. */
static const int g_reg_map[16] = {
    REG_RAX, REG_RCX, REG_RDX, REG_RBX,
    REG_RSP, REG_RBP, REG_RSI, REG_RDI,
    REG_R8,  REG_R9,  REG_R10, REG_R11,
    REG_R12, REG_R13, REG_R14, REG_R15
};

static uint64_t read_gpr(const ucontext_t *uctx, int reg, int width,
                         bool has_rex)
{
    if (width == 1 && !has_rex && reg >= 4 && reg <= 7) {
        uint64_t v = (uint64_t)uctx->uc_mcontext.gregs[g_reg_map[reg - 4]];
        return (v >> 8) & 0xFFu;
    }
    uint64_t v = (uint64_t)uctx->uc_mcontext.gregs[g_reg_map[reg & 15]];
    switch (width) {
    case 1: return v & 0xFFu;
    case 2: return v & 0xFFFFu;
    case 4: return v & 0xFFFFFFFFu;
    default: return v;
    }
}

static void write_gpr(ucontext_t *uctx, int reg, int width, bool has_rex,
                      uint64_t val)
{
    if (width == 1 && !has_rex && reg >= 4 && reg <= 7) {
        greg_t *slot = &uctx->uc_mcontext.gregs[g_reg_map[reg - 4]];
        uint64_t cur = (uint64_t)(*slot);
        cur = (cur & ~0xFF00ULL) | ((val & 0xFFu) << 8);
        *slot = (greg_t)cur;
        return;
    }
    greg_t *slot = &uctx->uc_mcontext.gregs[g_reg_map[reg & 15]];
    uint64_t cur = (uint64_t)(*slot);
    switch (width) {
    case 1: cur = (cur & ~0xFFULL) | (val & 0xFFu); break;
    case 2: cur = (cur & ~0xFFFFULL) | (val & 0xFFFFu); break;
    case 4: cur = val & 0xFFFFFFFFULL; break; /* 32-bit write zero-extends */
    default: cur = val; break;
    }
    *slot = (greg_t)cur;
}

static uint64_t sign_ext(uint64_t v, int from_bytes)
{
    switch (from_bytes) {
    case 1: return (uint64_t)(int64_t)(int8_t)(v & 0xFFu);
    case 2: return (uint64_t)(int64_t)(int16_t)(v & 0xFFFFu);
    case 4: return (uint64_t)(int64_t)(int32_t)(v & 0xFFFFFFFFu);
    default: return v;
    }
}

static uint64_t mask_width(uint64_t v, int w)
{
    switch (w) {
    case 1: return v & 0xFFu;
    case 2: return v & 0xFFFFu;
    case 4: return v & 0xFFFFFFFFu;
    default: return v;
    }
}

static void update_flags_logic(ucontext_t *uctx, uint64_t res, int width)
{
    uint64_t m = mask_width(res, width);
    uint64_t sign_bit = 1ULL << (width * 8 - 1);
    uint64_t fl = (uint64_t)uctx->uc_mcontext.gregs[REG_EFL];
    fl &= ~RFLAGS_ARITH_MASK;
    if (m == 0)
        fl |= RFLAGS_ZF;
    if (m & sign_bit)
        fl |= RFLAGS_SF;
    if ((__builtin_popcount((unsigned)(m & 0xFFu)) & 1) == 0)
        fl |= RFLAGS_PF;
    uctx->uc_mcontext.gregs[REG_EFL] = (greg_t)fl;
}

static void update_flags_sub(ucontext_t *uctx, uint64_t a, uint64_t b,
                             int width, bool keep_cf)
{
    uint64_t ma = mask_width(a, width);
    uint64_t mb = mask_width(b, width);
    uint64_t res = mask_width(ma - mb, width);
    uint64_t sign_bit = 1ULL << (width * 8 - 1);
    uint64_t fl = (uint64_t)uctx->uc_mcontext.gregs[REG_EFL];
    uint64_t clear = keep_cf ? (RFLAGS_ARITH_MASK & ~RFLAGS_CF) : RFLAGS_ARITH_MASK;
    fl &= ~clear;
    if (!keep_cf && ma < mb)
        fl |= RFLAGS_CF;
    if (res == 0)
        fl |= RFLAGS_ZF;
    if (res & sign_bit)
        fl |= RFLAGS_SF;
    if (((ma ^ mb) & (ma ^ res)) & sign_bit)
        fl |= RFLAGS_OF;
    if ((__builtin_popcount((unsigned)(res & 0xFFu)) & 1) == 0)
        fl |= RFLAGS_PF;
    uctx->uc_mcontext.gregs[REG_EFL] = (greg_t)fl;
}

static void update_flags_add(ucontext_t *uctx, uint64_t a, uint64_t b,
                             int width, bool keep_cf)
{
    uint64_t ma = mask_width(a, width);
    uint64_t mb = mask_width(b, width);
    uint64_t res = mask_width(ma + mb, width);
    uint64_t sign_bit = 1ULL << (width * 8 - 1);
    uint64_t fl = (uint64_t)uctx->uc_mcontext.gregs[REG_EFL];
    uint64_t clear = keep_cf ? (RFLAGS_ARITH_MASK & ~RFLAGS_CF) : RFLAGS_ARITH_MASK;
    fl &= ~clear;
    if (!keep_cf && res < ma)
        fl |= RFLAGS_CF;
    if (res == 0)
        fl |= RFLAGS_ZF;
    if (res & sign_bit)
        fl |= RFLAGS_SF;
    if ((~(ma ^ mb) & (ma ^ res)) & sign_bit)
        fl |= RFLAGS_OF;
    if ((__builtin_popcount((unsigned)(res & 0xFFu)) & 1) == 0)
        fl |= RFLAGS_PF;
    uctx->uc_mcontext.gregs[REG_EFL] = (greg_t)fl;
}

static bool eval_cc(uint64_t fl, uint8_t cc)
{
    bool cf = (fl & RFLAGS_CF) != 0;
    bool pf = (fl & RFLAGS_PF) != 0;
    bool zf = (fl & RFLAGS_ZF) != 0;
    bool sf = (fl & RFLAGS_SF) != 0;
    bool of = (fl & RFLAGS_OF) != 0;
    bool cond = false;

    switch (cc & 0xEu) {
    case 0x0: cond = of; break;
    case 0x2: cond = cf; break;
    case 0x4: cond = zf; break;
    case 0x6: cond = cf || zf; break;
    case 0x8: cond = sf; break;
    case 0xA: cond = pf; break;
    case 0xC: cond = sf != of; break;
    case 0xE: cond = zf || (sf != of); break;
    default: break;
    }
    return (cc & 1u) ? !cond : cond;
}

static int parse_modrm_len(const uint8_t *p, int avail,
                           int *reg_out, int *mod_out)
{
    if (avail < 1)
        return -1;
    uint8_t modrm = p[0];
    int mod = (modrm >> 6) & 3;
    int reg = (modrm >> 3) & 7;
    int rm  = modrm & 7;

    if (reg_out)
        *reg_out = reg;
    if (mod_out)
        *mod_out = mod;

    int len = 1;
    if (mod == 3)
        return len;
    if (rm == 4) {
        if (avail < 2)
            return -1;
        uint8_t sib = p[1];
        len += 1;
        int base = sib & 7;
        if (mod == 0 && base == 5)
            len += 4;
        else if (mod == 1)
            len += 1;
        else if (mod == 2)
            len += 4;
    } else {
        if (mod == 0 && rm == 5)
            len += 4;
        else if (mod == 1)
            len += 1;
        else if (mod == 2)
            len += 4;
    }
    return len <= avail ? len : -1;
}

static uint64_t read_imm(const uint8_t *p, int nbytes)
{
    uint64_t v = 0;
    for (int i = 0; i < nbytes; ++i)
        v |= ((uint64_t)p[i]) << (8 * i);
    return v;
}

int x86_emulate_mmio_insn(ucontext_t *uctx, uintptr_t fault_addr,
                          mmio_read_cb on_read, mmio_write_cb on_write,
                          void *ctx)
{
    const uint8_t *ip =
        (const uint8_t *)(uintptr_t)uctx->uc_mcontext.gregs[REG_RIP];
    int pos = 0;
    bool p66 = false;
    bool has_rex = false;
    uint8_t rex = 0;

    /* Legacy prefixes */
    while (pos < X86_MAX_INSN_LEN) {
        uint8_t b = ip[pos];
        if (b == 0x66) {
            p66 = true;
            pos++;
        } else if (b == 0x67 || b == 0xF0 || b == 0xF2 || b == 0xF3 ||
                   b == 0x2E || b == 0x3E || b == 0x26 || b == 0x36 ||
                   b == 0x64 || b == 0x65) {
            pos++;
        } else {
            break;
        }
    }
    if (pos >= X86_MAX_INSN_LEN)
        return -1;

    /* REX prefix */
    if ((ip[pos] & 0xF0) == 0x40) {
        has_rex = true;
        rex = ip[pos++];
        if (pos >= X86_MAX_INSN_LEN)
            return -1;
    }
    int rex_w = (rex >> 3) & 1;
    int rex_r = (rex >> 2) & 1;

    int op_w = rex_w ? 8 : (p66 ? 2 : 4);
    uint8_t op = ip[pos++];
    if (pos >= X86_MAX_INSN_LEN)
        return -1;

    /* Two-byte opcode 0x0F ... */
    if (op == 0x0F) {
        uint8_t op2 = ip[pos++];
        if (pos >= X86_MAX_INSN_LEN)
            return -1;
        int reg = 0;
        int mod = 0;
        int mlen = parse_modrm_len(ip + pos, X86_MAX_INSN_LEN - pos,
                                   &reg, &mod);
        if (mlen < 0 || mod == 3)
            return -1;
        int dreg = reg | (rex_r << 3);
        pos += mlen;

        if (op2 >= 0x40 && op2 <= 0x4F) { /* cmovcc r, r/m */
            uint64_t v = on_read(fault_addr, (uint32_t)op_w, ctx);
            uint64_t fl = (uint64_t)uctx->uc_mcontext.gregs[REG_EFL];
            if (eval_cc(fl, op2 & 0xFu)) {
                write_gpr(uctx, dreg, op_w, has_rex, v);
            } else if (op_w == 4) {
                /* 32-bit cmovcc always zero-extends the destination register. */
                uint64_t cur = read_gpr(uctx, dreg, 4, has_rex);
                write_gpr(uctx, dreg, 4, has_rex, cur);
            }
            uctx->uc_mcontext.gregs[REG_RIP] += pos;
            return 0;
        }
        if (op2 == 0xA3) { /* bt r/m, r */
            uint64_t cur = on_read(fault_addr, (uint32_t)op_w, ctx);
            uint64_t bit = read_gpr(uctx, dreg, op_w, has_rex) &
                           (uint64_t)(op_w * 8 - 1);
            uint64_t fl = (uint64_t)uctx->uc_mcontext.gregs[REG_EFL];
            if ((cur >> bit) & 1ULL)
                fl |= RFLAGS_CF;
            else
                fl &= ~RFLAGS_CF;
            uctx->uc_mcontext.gregs[REG_EFL] = (greg_t)fl;
            uctx->uc_mcontext.gregs[REG_RIP] += pos;
            return 0;
        }
        if (op2 == 0xB6) { /* movzx r, r/m8 */
            uint64_t v = on_read(fault_addr, 1, ctx) & 0xFFu;
            write_gpr(uctx, dreg, op_w, has_rex, v);
            uctx->uc_mcontext.gregs[REG_RIP] += pos;
            return 0;
        }
        if (op2 == 0xB7) { /* movzx r, r/m16 */
            uint64_t v = on_read(fault_addr, 2, ctx) & 0xFFFFu;
            write_gpr(uctx, dreg, op_w, has_rex, v);
            uctx->uc_mcontext.gregs[REG_RIP] += pos;
            return 0;
        }
        if (op2 == 0xBA && reg == 4) { /* bt r/m, imm8 */
            if (pos + 1 > X86_MAX_INSN_LEN)
                return -1;
            uint64_t bit = read_imm(ip + pos, 1) & (uint64_t)(op_w * 8 - 1);
            pos += 1;
            uint64_t cur = on_read(fault_addr, (uint32_t)op_w, ctx);
            uint64_t fl = (uint64_t)uctx->uc_mcontext.gregs[REG_EFL];
            if ((cur >> bit) & 1ULL)
                fl |= RFLAGS_CF;
            else
                fl &= ~RFLAGS_CF;
            uctx->uc_mcontext.gregs[REG_EFL] = (greg_t)fl;
            uctx->uc_mcontext.gregs[REG_RIP] += pos;
            return 0;
        }
        if (op2 == 0xBE) { /* movsx r, r/m8 */
            uint64_t v = sign_ext(on_read(fault_addr, 1, ctx), 1);
            write_gpr(uctx, dreg, op_w, has_rex, v);
            uctx->uc_mcontext.gregs[REG_RIP] += pos;
            return 0;
        }
        if (op2 == 0xBF) { /* movsx r, r/m16 */
            uint64_t v = sign_ext(on_read(fault_addr, 2, ctx), 2);
            write_gpr(uctx, dreg, op_w, has_rex, v);
            uctx->uc_mcontext.gregs[REG_RIP] += pos;
            return 0;
        }
        return -1;
    }

    int reg = 0;
    int mod = 0;
    int mlen = parse_modrm_len(ip + pos, X86_MAX_INSN_LEN - pos, &reg, &mod);
    if (mlen < 0 || mod == 3)
        return -1;
    int rfull = reg | (rex_r << 3);

    switch (op) {
    /* Pure loads */
    case 0x8A: { /* mov r8, r/m8 */
        pos += mlen;
        uint64_t v = on_read(fault_addr, 1, ctx);
        write_gpr(uctx, rfull, 1, has_rex, v);
        break;
    }
    case 0x8B: { /* mov r, r/m */
        pos += mlen;
        uint64_t v = on_read(fault_addr, (uint32_t)op_w, ctx);
        write_gpr(uctx, rfull, op_w, has_rex, v);
        break;
    }
    case 0x63: { /* movsxd r64, r/m32 */
        pos += mlen;
        uint64_t v = sign_ext(on_read(fault_addr, 4, ctx), 4);
        write_gpr(uctx, rfull, op_w, has_rex, v);
        break;
    }
    /* Pure stores */
    case 0x88: { /* mov r/m8, r8 */
        pos += mlen;
        uint64_t v = read_gpr(uctx, rfull, 1, has_rex);
        on_write(fault_addr, 1, v, ctx);
        break;
    }
    case 0x89: { /* mov r/m, r */
        pos += mlen;
        uint64_t v = read_gpr(uctx, rfull, op_w, has_rex);
        on_write(fault_addr, (uint32_t)op_w, v, ctx);
        break;
    }
    case 0xC6: { /* mov r/m8, imm8 */
        if (reg != 0 || pos + mlen + 1 > X86_MAX_INSN_LEN)
            return -1;
        pos += mlen;
        uint64_t imm = read_imm(ip + pos, 1);
        pos += 1;
        on_write(fault_addr, 1, imm, ctx);
        break;
    }
    case 0xC7: { /* mov r/m16/32/64, imm16/32 */
        int immsz = (op_w == 2) ? 2 : 4;
        if (reg != 0 || pos + mlen + immsz > X86_MAX_INSN_LEN)
            return -1;
        pos += mlen;
        uint64_t imm = read_imm(ip + pos, immsz);
        if (op_w == 8)
            imm = sign_ext(imm, 4);
        pos += immsz;
        on_write(fault_addr, (uint32_t)op_w, imm, ctx);
        break;
    }
    /* XCHG r/m, r */
    case 0x86:
    case 0x87: {
        int w = (op == 0x86) ? 1 : op_w;
        pos += mlen;
        uint64_t old = on_read(fault_addr, (uint32_t)w, ctx);
        uint64_t rv = read_gpr(uctx, rfull, w, has_rex);
        on_write(fault_addr, (uint32_t)w, rv, ctx);
        write_gpr(uctx, rfull, w, has_rex, old);
        break;
    }
    /* ALU r/m, imm */
    case 0x80:
    case 0x81:
    case 0x83: {
        int w = (op == 0x80) ? 1 : op_w;
        int immsz = (op == 0x80 || op == 0x83) ? 1 : ((op_w == 2) ? 2 : 4);
        if (reg == 2 || reg == 3 || pos + mlen + immsz > X86_MAX_INSN_LEN)
            return -1;
        pos += mlen;
        uint64_t imm = read_imm(ip + pos, immsz);
        if (op == 0x83)
            imm = sign_ext(imm, 1);
        else if (w == 8 && immsz == 4)
            imm = sign_ext(imm, 4);
        pos += immsz;
        uint64_t cur = on_read(fault_addr, (uint32_t)w, ctx);
        uint64_t res = 0;
        switch (reg) {
        case 0: /* ADD */
            res = cur + imm;
            update_flags_add(uctx, cur, imm, w, false);
            on_write(fault_addr, (uint32_t)w, mask_width(res, w), ctx);
            break;
        case 1: /* OR */
            res = cur | imm;
            update_flags_logic(uctx, res, w);
            on_write(fault_addr, (uint32_t)w, mask_width(res, w), ctx);
            break;
        case 4: /* AND */
            res = cur & imm;
            update_flags_logic(uctx, res, w);
            on_write(fault_addr, (uint32_t)w, mask_width(res, w), ctx);
            break;
        case 5: /* SUB */
            res = cur - imm;
            update_flags_sub(uctx, cur, imm, w, false);
            on_write(fault_addr, (uint32_t)w, mask_width(res, w), ctx);
            break;
        case 6: /* XOR */
            res = cur ^ imm;
            update_flags_logic(uctx, res, w);
            on_write(fault_addr, (uint32_t)w, mask_width(res, w), ctx);
            break;
        case 7: /* CMP */
            update_flags_sub(uctx, cur, imm, w, false);
            break;
        default:
            return -1;
        }
        break;
    }
    /* ALU r/m, r (RMW or CMP/TEST) */
    case 0x00: case 0x01: /* ADD r/m, r */
    case 0x08: case 0x09: /* OR  r/m, r */
    case 0x20: case 0x21: /* AND r/m, r */
    case 0x28: case 0x29: /* SUB r/m, r */
    case 0x30: case 0x31: /* XOR r/m, r */
    case 0x38: case 0x39: /* CMP r/m, r */
    case 0x84: case 0x85: /* TEST r/m, r */
    {
        int w = (op & 1) ? op_w : 1;
        pos += mlen;
        uint64_t cur = on_read(fault_addr, (uint32_t)w, ctx);
        uint64_t rhs = read_gpr(uctx, rfull, w, has_rex);
        uint8_t base = op & 0xFE;
        if (base == 0x00) {
            uint64_t r = cur + rhs;
            update_flags_add(uctx, cur, rhs, w, false);
            on_write(fault_addr, (uint32_t)w, mask_width(r, w), ctx);
        } else if (base == 0x08) {
            uint64_t r = cur | rhs;
            update_flags_logic(uctx, r, w);
            on_write(fault_addr, (uint32_t)w, mask_width(r, w), ctx);
        } else if (base == 0x20) {
            uint64_t r = cur & rhs;
            update_flags_logic(uctx, r, w);
            on_write(fault_addr, (uint32_t)w, mask_width(r, w), ctx);
        } else if (base == 0x28) {
            uint64_t r = cur - rhs;
            update_flags_sub(uctx, cur, rhs, w, false);
            on_write(fault_addr, (uint32_t)w, mask_width(r, w), ctx);
        } else if (base == 0x30) {
            uint64_t r = cur ^ rhs;
            update_flags_logic(uctx, r, w);
            on_write(fault_addr, (uint32_t)w, mask_width(r, w), ctx);
        } else if (base == 0x38) {
            update_flags_sub(uctx, cur, rhs, w, false);
        } else if (base == 0x84) {
            update_flags_logic(uctx, cur & rhs, w);
        }
        break;
    }
    /* ALU r, r/m (read memory into ALU op with register) */
    case 0x02: case 0x03: /* ADD r, r/m */
    case 0x0A: case 0x0B: /* OR  r, r/m */
    case 0x22: case 0x23: /* AND r, r/m */
    case 0x2A: case 0x2B: /* SUB r, r/m */
    case 0x32: case 0x33: /* XOR r, r/m */
    case 0x3A: case 0x3B: /* CMP r, r/m */
    {
        int w = (op & 1) ? op_w : 1;
        pos += mlen;
        uint64_t lhs = read_gpr(uctx, rfull, w, has_rex);
        uint64_t rhs = on_read(fault_addr, (uint32_t)w, ctx);
        uint8_t base = op & 0xFE;
        if (base == 0x02) {
            uint64_t r = lhs + rhs;
            update_flags_add(uctx, lhs, rhs, w, false);
            write_gpr(uctx, rfull, w, has_rex, r);
        } else if (base == 0x0A) {
            uint64_t r = lhs | rhs;
            update_flags_logic(uctx, r, w);
            write_gpr(uctx, rfull, w, has_rex, r);
        } else if (base == 0x22) {
            uint64_t r = lhs & rhs;
            update_flags_logic(uctx, r, w);
            write_gpr(uctx, rfull, w, has_rex, r);
        } else if (base == 0x2A) {
            uint64_t r = lhs - rhs;
            update_flags_sub(uctx, lhs, rhs, w, false);
            write_gpr(uctx, rfull, w, has_rex, r);
        } else if (base == 0x32) {
            uint64_t r = lhs ^ rhs;
            update_flags_logic(uctx, r, w);
            write_gpr(uctx, rfull, w, has_rex, r);
        } else if (base == 0x3A) {
            update_flags_sub(uctx, lhs, rhs, w, false);
        }
        break;
    }
    /* TEST / NOT / NEG r/m */
    case 0xF6:
    case 0xF7: {
        int w = (op == 0xF6) ? 1 : op_w;
        if (reg == 0 || reg == 1) { /* TEST r/m, imm */
            int immsz = (op == 0xF6) ? 1 : ((op_w == 2) ? 2 : 4);
            if (pos + mlen + immsz > X86_MAX_INSN_LEN)
                return -1;
            pos += mlen;
            uint64_t imm = read_imm(ip + pos, immsz);
            if (w == 8 && immsz == 4)
                imm = sign_ext(imm, 4);
            pos += immsz;
            uint64_t cur = on_read(fault_addr, (uint32_t)w, ctx);
            update_flags_logic(uctx, cur & imm, w);
        } else if (reg == 2) { /* NOT r/m */
            pos += mlen;
            uint64_t cur = on_read(fault_addr, (uint32_t)w, ctx);
            on_write(fault_addr, (uint32_t)w, mask_width(~cur, w), ctx);
        } else if (reg == 3) { /* NEG r/m */
            pos += mlen;
            uint64_t cur = on_read(fault_addr, (uint32_t)w, ctx);
            uint64_t res = mask_width(0ULL - cur, w);
            update_flags_sub(uctx, 0ULL, cur, w, false);
            on_write(fault_addr, (uint32_t)w, res, ctx);
        } else {
            return -1;
        }
        break;
    }
    /* INC / DEC r/m */
    case 0xFE:
    case 0xFF: {
        if (reg != 0 && reg != 1)
            return -1;
        int w = (op == 0xFE) ? 1 : op_w;
        pos += mlen;
        uint64_t cur = on_read(fault_addr, (uint32_t)w, ctx);
        if (reg == 0) {
            uint64_t res = cur + 1ULL;
            update_flags_add(uctx, cur, 1ULL, w, true);
            on_write(fault_addr, (uint32_t)w, mask_width(res, w), ctx);
        } else {
            uint64_t res = cur - 1ULL;
            update_flags_sub(uctx, cur, 1ULL, w, true);
            on_write(fault_addr, (uint32_t)w, mask_width(res, w), ctx);
        }
        break;
    }
    default:
        return -1;
    }

    uctx->uc_mcontext.gregs[REG_RIP] += pos;
    return 0;
}

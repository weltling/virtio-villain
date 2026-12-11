/* SPDX-License-Identifier: Apache-2.0 */
/*
 * PROT_NONE BAR/MMIO trap and async-signal-safe futex RPC bridge to the
 * worker thread hosting the DEV_* pipe client.
 *
 * Isolating SIGSEGV handling in its own translation unit enforces the
 * boundary between async-signal-safe signal context and stdio/heap pipe I/O
 * on the worker thread.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "oracle_internal.h"
#include "x86_mmio_decode.h"
#include "rig/util.h"

#include <errno.h>
#include <linux/futex.h>
#include <pthread.h>
#include <signal.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

enum {
    REQ_IDLE = 0,
    REQ_PENDING = 1,
    REQ_SHUTDOWN = 2,
    REQ_ERROR = 3
};

static uint8_t *g_bar4;
static uint8_t *g_sib_bar4;
static uint8_t *g_mmio;

static int g_req_state = REQ_IDLE;
static struct {
    uint32_t cmd;
    uint32_t region;
    uint32_t offset;
    uint32_t width;
    uint64_t val;
    uint64_t ret;
} g_req;
static char g_worker_err[256];
static pthread_t g_worker_tid;
static bool g_worker_started;
static bool g_in_sigsegv;

uint8_t *mmio_bridge_bar4(void) { return g_bar4; }
uint8_t *mmio_bridge_sib_bar4(void) { return g_sib_bar4; }
uint8_t *mmio_bridge_mmio(void) { return g_mmio; }

static void futex_wait_eq(int *a, int v)
{
    while (__atomic_load_n(a, __ATOMIC_ACQUIRE) == v)
        syscall(SYS_futex, a, FUTEX_WAIT_PRIVATE, v, NULL, NULL, 0);
}

static void futex_wake(int *a)
{
    syscall(SYS_futex, a, FUTEX_WAKE_PRIVATE, 1, NULL, NULL, 0);
}

static void write_str_sig(const char *s)
{
    size_t len = 0;
    while (s[len])
        len++;
    ssize_t wr = write(STDERR_FILENO, s, len);
    (void)wr;
}

static void abort_from_signal(const char *msg)
{
    write_str_sig("[" RIG_TAG "] FATAL: ");
    write_str_sig(msg);
    write_str_sig("\n");
    pci_emu_cleanup_sysfs_async();
    _exit(1);
}

static void *worker_main(void *arg)
{
    (void)arg;
    g_worker_err[0] = '\0';

    if (dev_client_init(g_worker_err, sizeof(g_worker_err)) < 0) {
        if (!g_worker_err[0])
            snprintf(g_worker_err, sizeof(g_worker_err), "oracle worker init failed");
        __atomic_store_n(&g_req_state, REQ_ERROR, __ATOMIC_RELEASE);
        futex_wake(&g_req_state);
        return NULL;
    }

    __atomic_store_n(&g_req_state, REQ_IDLE, __ATOMIC_RELEASE);
    futex_wake(&g_req_state);

    for (;;) {
        futex_wait_eq(&g_req_state, REQ_IDLE);
        int st = __atomic_load_n(&g_req_state, __ATOMIC_ACQUIRE);
        if (st == REQ_SHUTDOWN)
            break;
        if (st != REQ_PENDING)
            continue;

        uint64_t rval = 0;
        if (dev_client_handle(g_req.cmd, g_req.region, g_req.offset,
                              g_req.width, g_req.val, &rval,
                              g_worker_err, sizeof(g_worker_err)) < 0) {
            if (!g_worker_err[0])
                snprintf(g_worker_err, sizeof(g_worker_err), "oracle RPC failed");
            dev_client_shutdown();
            __atomic_store_n(&g_req_state, REQ_ERROR, __ATOMIC_RELEASE);
            futex_wake(&g_req_state);
            return NULL;
        }

        g_req.ret = rval;
        __atomic_store_n(&g_req_state, REQ_IDLE, __ATOMIC_RELEASE);
        futex_wake(&g_req_state);
    }

    dev_client_shutdown();
    return NULL;
}

void mmio_bridge_start_worker(void)
{
    g_worker_err[0] = '\0';
    __atomic_store_n(&g_req_state, REQ_PENDING, __ATOMIC_RELAXED);
    if (pthread_create(&g_worker_tid, NULL, worker_main, NULL) != 0)
        rig_die("pthread_create failed");
    futex_wait_eq(&g_req_state, REQ_PENDING);
    if (__atomic_load_n(&g_req_state, __ATOMIC_ACQUIRE) == REQ_ERROR) {
        pthread_join(g_worker_tid, NULL);
        mmio_bridge_cleanup_traps();
        pci_emu_cleanup();
        ram_cleanup_arena();
        rig_die("%s", g_worker_err);
    }
    g_worker_started = true;
}

void mmio_bridge_stop_worker(void)
{
    if (!g_worker_started)
        return;
    __atomic_store_n(&g_req_state, REQ_SHUTDOWN, __ATOMIC_RELEASE);
    futex_wake(&g_req_state);
    pthread_join(g_worker_tid, NULL);
    g_worker_started = false;
}

uint64_t mmio_bridge_rpc(uint32_t cmd, uint32_t region, uint32_t off,
                         uint32_t w, uint64_t val)
{
    if (!g_worker_started) {
        if (g_in_sigsegv)
            abort_from_signal("MMIO RPC after worker shutdown");
        rig_die("MMIO RPC after worker shutdown");
    }

    g_req.cmd = cmd;
    g_req.region = region;
    g_req.offset = off;
    g_req.width = w;
    g_req.val = val;
    g_req.ret = 0;

    __atomic_store_n(&g_req_state, REQ_PENDING, __ATOMIC_RELEASE);
    futex_wake(&g_req_state);
    futex_wait_eq(&g_req_state, REQ_PENDING);

    if (__atomic_load_n(&g_req_state, __ATOMIC_ACQUIRE) == REQ_ERROR) {
        if (g_in_sigsegv)
            abort_from_signal(g_worker_err);
        mmio_bridge_cleanup_traps();
        pthread_join(g_worker_tid, NULL);
        g_worker_started = false;
        pci_emu_cleanup();
        ram_cleanup_arena();
        rig_die("%s", g_worker_err);
    }

    return g_req.ret;
}

static bool decode_bar_addr(uintptr_t addr, uint32_t *reg, uint32_t *off)
{
    uintptr_t b4 = (uintptr_t)g_bar4;
    uintptr_t sb4 = (uintptr_t)g_sib_bar4;
    uintptr_t mm = (uintptr_t)g_mmio;

    if (b4 && addr >= b4 && addr < b4 + BAR4_SIZE) {
        uint32_t o = (uint32_t)(addr - b4);
        if (o < 0x1000u)      { *reg = REG_PCI_COMMON; *off = o; }
        else if (o < 0x2000u) { *reg = REG_PCI_ISR;    *off = o - 0x1000u; }
        else if (o < 0x3000u) { *reg = REG_PCI_DEVCFG; *off = o - 0x2000u; }
        else if (o < 0x4000u) { *reg = REG_PCI_NOTIFY; *off = o - 0x3000u; }
        else if (o < 0x5000u) { *reg = REG_MSIX_TABLE; *off = o - 0x4000u; }
        else if (o < 0x6000u) { *reg = REG_MSIX_PBA;   *off = o - 0x5000u; }
        else                  { *reg = REG_IGNORE;     *off = o; }
        return true;
    }
    if (sb4 && addr >= sb4 && addr < sb4 + BAR4_SIZE) {
        *reg = REG_IGNORE;
        *off = (uint32_t)(addr - sb4);
        return true;
    }
    if (mm && addr >= mm && addr < mm + MMIO_REGION_SIZE) {
        *reg = REG_MMIO;
        *off = (uint32_t)(addr - mm);
        return true;
    }
    return false;
}

static uint64_t trap_read(uintptr_t addr, uint32_t w, void *ctx)
{
    (void)ctx;
    uint32_t r = 0, o = 0;
    if (decode_bar_addr(addr, &r, &o) && r != REG_IGNORE)
        return mmio_bridge_rpc(CMD_READ, r, o, w, 0);
    return 0;
}

static void trap_write(uintptr_t addr, uint32_t w, uint64_t v, void *ctx)
{
    (void)ctx;
    uint32_t r = 0, o = 0;
    if (decode_bar_addr(addr, &r, &o) && r != REG_IGNORE)
        (void)mmio_bridge_rpc(CMD_WRITE, r, o, w, v);
}

static void write_hex_u64_sig(char *dst, uint64_t v)
{
    static const char H[] = "0123456789abcdef";
    for (int i = 15; i >= 0; --i) {
        dst[i] = H[v & 0xFu];
        v >>= 4;
    }
}

static void report_decode_failure(const ucontext_t *uc, uintptr_t addr)
{
    static const char H[] = "0123456789abcdef";
    const uint8_t *ip =
        (const uint8_t *)(uintptr_t)uc->uc_mcontext.gregs[REG_RIP];
    char msg[128];
    size_t n = 0;
    const char *p1 = "[" RIG_TAG "] FATAL: unsupported MMIO insn rip=0x";
    const char *p2 = " addr=0x";
    const char *p3 = " bytes=";

    memcpy(msg + n, p1, strlen(p1)); n += strlen(p1);
    write_hex_u64_sig(msg + n, (uint64_t)(uintptr_t)ip); n += 16;
    memcpy(msg + n, p2, strlen(p2)); n += strlen(p2);
    write_hex_u64_sig(msg + n, (uint64_t)addr); n += 16;
    memcpy(msg + n, p3, strlen(p3)); n += strlen(p3);
    for (int i = 0; i < 8; ++i) {
        msg[n++] = H[ip[i] >> 4];
        msg[n++] = H[ip[i] & 0xFu];
    }
    msg[n++] = '\n';
    ssize_t wr = write(STDERR_FILENO, msg, n);
    (void)wr;
}

static void sigsegv_handler(int sig, siginfo_t *si, void *uc)
{
    (void)sig;
    int saved_errno = errno;
    uint32_t r = 0, o = 0;

    if (!decode_bar_addr((uintptr_t)si->si_addr, &r, &o)) {
        struct sigaction dfl;
        memset(&dfl, 0, sizeof(dfl));
        dfl.sa_handler = SIG_DFL;
        sigaction(SIGSEGV, &dfl, NULL);
        errno = saved_errno;
        return;
    }

    g_in_sigsegv = true;
    int rc = x86_emulate_mmio_insn((ucontext_t *)uc, (uintptr_t)si->si_addr,
                                   trap_read, trap_write, NULL);
    g_in_sigsegv = false;
    if (rc != 0) {
        report_decode_failure((const ucontext_t *)uc, (uintptr_t)si->si_addr);
        pci_emu_cleanup_sysfs_async();
        _exit(99);
    }
    errno = saved_errno;
}

void mmio_bridge_init_traps(void)
{
    g_bar4 = mmap(NULL, BAR4_SIZE, PROT_NONE,
                  MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    g_sib_bar4 = mmap(NULL, BAR4_SIZE, PROT_NONE,
                      MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    g_mmio = mmap(NULL, MMIO_REGION_SIZE, PROT_NONE,
                  MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (g_bar4 == MAP_FAILED || g_sib_bar4 == MAP_FAILED ||
        g_mmio == MAP_FAILED)
        rig_die("mmap traps failed");

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = sigsegv_handler;
    sa.sa_flags = SA_SIGINFO;
    if (sigaction(SIGSEGV, &sa, NULL) != 0)
        rig_die("sigaction failed");
}

void mmio_bridge_cleanup_traps(void)
{
    struct sigaction dfl;
    memset(&dfl, 0, sizeof(dfl));
    dfl.sa_handler = SIG_DFL;
    sigaction(SIGSEGV, &dfl, NULL);

    if (g_bar4) {
        munmap(g_bar4, BAR4_SIZE);
        g_bar4 = NULL;
    }
    if (g_sib_bar4) {
        munmap(g_sib_bar4, BAR4_SIZE);
        g_sib_bar4 = NULL;
    }
    if (g_mmio) {
        munmap(g_mmio, MMIO_REGION_SIZE);
        g_mmio = NULL;
    }
}

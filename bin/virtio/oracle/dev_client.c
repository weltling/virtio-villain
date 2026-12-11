/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Stateful DEV_* stdin/stdout pipe client and queue drain logic for
 * virtio-oracle. All functions here run exclusively on the worker thread
 * (or pre-spawn configuration on the main thread) and report errors via
 * caller-supplied buffers instead of calling exit().
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "oracle_internal.h"
#include "virtio/virtio_mmio.h"
#include "virtio/virtio_pci.h"
#include "virtio/vring.h"
#include "virtio/vring_packed.h"

#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define BLK_DISK_SECTORS 2048u
#define BLK_DISK_BYTES   (BLK_DISK_SECTORS * 512u)
#define MAX_IO_BUF       (2u * 1024u * 1024u)
#define MAX_SG_RANGES    1024u

static const char *g_oracle_path;
static uint16_t g_active_dev_id = VIRTIO_PCI_DEVICE_BLK;
static bool g_is_mmio;
static bool g_singleport;
static bool g_no_emerg;

static pid_t g_oracle_pid = -1;
static FILE *g_to_oracle;
static FILE *g_from_oracle;
static char *g_line;
static size_t g_line_cap;
static char *g_hex;
static size_t g_hex_cap;
static unsigned g_dev_id;
static bool g_is_transport;
static uint8_t *g_blk_disk;
static uint64_t g_msix_seen[ORACLE_MAX_MSIX_VECTORS];
static uint8_t g_read_buf[MAX_IO_BUF];
static uint8_t g_resp_buf[MAX_IO_BUF];

typedef struct {
    uint64_t addr;
    uint64_t len;
} sg_range_t;

void dev_client_set_config(const char *oracle_path, uint16_t dev_id,
                           bool is_mmio, bool singleport, bool no_emerg)
{
    g_oracle_path = oracle_path;
    g_active_dev_id = dev_id;
    g_is_mmio = is_mmio;
    g_singleport = singleport;
    g_no_emerg = no_emerg;
}

static int hex_nibble(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

static const char *to_hex(const uint8_t *buf, size_t len,
                          char *err, size_t err_sz)
{
    static const char H[] = "0123456789abcdef";
    if (!buf || len == 0)
        return "-";
    if (len > (SIZE_MAX - 1u) / 2u) {
        snprintf(err, err_sz, "hex encoding length overflow");
        return NULL;
    }
    size_t need = len * 2u + 1u;
    if (need > g_hex_cap) {
        char *grown = realloc(g_hex, need);
        if (!grown) {
            snprintf(err, err_sz, "out of memory allocating hex buffer");
            return NULL;
        }
        g_hex = grown;
        g_hex_cap = need;
    }
    for (size_t i = 0; i < len; ++i) {
        g_hex[2 * i] = H[buf[i] >> 4];
        g_hex[2 * i + 1] = H[buf[i] & 0xFu];
    }
    g_hex[2 * len] = '\0';
    return g_hex;
}

static size_t from_hex(const char *s, size_t slen, uint8_t *out, size_t cap)
{
    if (!s || slen == 0 || (slen == 1 && s[0] == '-'))
        return 0;
    size_t n = slen / 2u;
    if (n > cap)
        n = cap;
    for (size_t i = 0; i < n; ++i) {
        int hi = hex_nibble(s[2 * i]);
        int lo = hex_nibble(s[2 * i + 1]);
        if (hi < 0 || lo < 0)
            return i;
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return n;
}

static void format_child_exit(pid_t pid, int st, char *err, size_t err_sz)
{
    if (pid <= 0) {
        snprintf(err, err_sz, "oracle pipe closed unexpectedly");
        return;
    }
    if (WIFEXITED(st)) {
        snprintf(err, err_sz, "oracle process exited with status %d",
                 WEXITSTATUS(st));
    } else if (WIFSIGNALED(st)) {
        snprintf(err, err_sz, "oracle process killed by signal %d",
                 WTERMSIG(st));
    } else {
        snprintf(err, err_sz, "oracle pipe closed unexpectedly");
    }
}

static void oracle_close_child(bool force_term, int *status_out)
{
    if (g_to_oracle) {
        fclose(g_to_oracle);
        g_to_oracle = NULL;
    }
    if (g_from_oracle) {
        fclose(g_from_oracle);
        g_from_oracle = NULL;
    }
    if (g_oracle_pid > 0) {
        if (force_term)
            (void)kill(g_oracle_pid, SIGTERM);
        int st = 0;
        pid_t rc;
        do {
            rc = waitpid(g_oracle_pid, &st, 0);
        } while (rc < 0 && errno == EINTR);
        if (rc == g_oracle_pid && status_out)
            *status_out = st;
        g_oracle_pid = -1;
    }
    free(g_blk_disk);
    g_blk_disk = NULL;
    free(g_line);
    g_line = NULL;
    g_line_cap = 0;
    free(g_hex);
    g_hex = NULL;
    g_hex_cap = 0;
}

static int oracle_spawn(char *err, size_t err_sz)
{
    const char *bin = g_oracle_path ? g_oracle_path : getenv("LEAN_VIRTIO_ORACLE");
    if (!bin || !bin[0]) {
        snprintf(err, err_sz,
                 "pass --oracle PATH or set LEAN_VIRTIO_ORACLE=/path/to/lean_virtio_oracle");
        return -1;
    }
    if (access(bin, X_OK) != 0) {
        snprintf(err, err_sz, "oracle binary not executable: %s (%s)",
                 bin, strerror(errno));
        return -1;
    }

    int in_p[2], out_p[2];
    if (pipe(in_p) != 0) {
        snprintf(err, err_sz, "pipe failed: %s", strerror(errno));
        return -1;
    }
    if (pipe(out_p) != 0) {
        close(in_p[0]);
        close(in_p[1]);
        snprintf(err, err_sz, "pipe failed: %s", strerror(errno));
        return -1;
    }
    signal(SIGPIPE, SIG_IGN);

    pid_t pid = fork();
    if (pid < 0) {
        close(in_p[0]);
        close(in_p[1]);
        close(out_p[0]);
        close(out_p[1]);
        snprintf(err, err_sz, "fork failed: %s", strerror(errno));
        return -1;
    }
    if (pid == 0) {
        dup2(in_p[0], STDIN_FILENO);
        dup2(out_p[1], STDOUT_FILENO);
        close(in_p[0]);
        close(in_p[1]);
        close(out_p[0]);
        close(out_p[1]);
        char *argv[] = { (char *)bin, NULL };
        execv(bin, argv);
        _exit(127);
    }
    close(in_p[0]);
    close(out_p[1]);
    g_oracle_pid = pid;
    g_to_oracle = fdopen(in_p[1], "w");
    g_from_oracle = fdopen(out_p[0], "r");
    if (!g_to_oracle || !g_from_oracle) {
        if (!g_to_oracle)
            close(in_p[1]);
        if (!g_from_oracle)
            close(out_p[0]);
        snprintf(err, err_sz, "fdopen failed");
        oracle_close_child(true, NULL);
        return -1;
    }
    return 0;
}

static const char *oracle_rpc(char *err, size_t err_sz, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int wrc = vfprintf(g_to_oracle, fmt, ap);
    va_end(ap);
    if (wrc < 0 || fputc('\n', g_to_oracle) == EOF ||
        fflush(g_to_oracle) != 0 || ferror(g_to_oracle)) {
        pid_t dead = g_oracle_pid;
        int st = 0;
        oracle_close_child(false, &st);
        format_child_exit(dead, st, err, err_sz);
        return NULL;
    }

    ssize_t n = getline(&g_line, &g_line_cap, g_from_oracle);
    if (n <= 0) {
        pid_t dead = g_oracle_pid;
        int st = 0;
        oracle_close_child(false, &st);
        format_child_exit(dead, st, err, err_sz);
        return NULL;
    }
    while (n > 0 && (g_line[n - 1] == '\n' || g_line[n - 1] == '\r'))
        g_line[--n] = '\0';
    return g_line;
}

static const char *kv_ptr(const char *line, const char *key, size_t *len_out)
{
    size_t klen = strlen(key);
    for (const char *p = line; *p; ) {
        while (*p == ' ' || *p == '\t')
            ++p;
        const char *s = p;
        while (*p && *p != ' ' && *p != '\t')
            ++p;
        size_t tlen = (size_t)(p - s);
        if (tlen > klen + 1 && strncmp(s, key, klen) == 0 && s[klen] == '=') {
            if (len_out)
                *len_out = tlen - klen - 1;
            return s + klen + 1;
        }
    }
    return NULL;
}

static uint64_t kv_u64(const char *line, const char *key, uint64_t def)
{
    size_t n = 0;
    const char *v = kv_ptr(line, key, &n);
    if (!v || n == 0)
        return def;
    char buf[64];
    if (n >= sizeof(buf))
        n = sizeof(buf) - 1;
    memcpy(buf, v, n);
    buf[n] = '\0';
    return strtoull(buf, NULL, 0);
}

static int64_t kv_i64(const char *line, const char *key, int64_t def)
{
    size_t n = 0;
    const char *v = kv_ptr(line, key, &n);
    if (!v || n == 0)
        return def;
    char buf[64];
    if (n >= sizeof(buf))
        n = sizeof(buf) - 1;
    memcpy(buf, v, n);
    buf[n] = '\0';
    return strtoll(buf, NULL, 0);
}

static bool kv_eq(const char *line, const char *key, const char *want)
{
    size_t n = 0;
    const char *v = kv_ptr(line, key, &n);
    return v && strlen(want) == n && memcmp(v, want, n) == 0;
}

static bool parse_u64_token(const char *p, const char *end, const char **next,
                            uint64_t *val_out)
{
    if (p >= end || *p == '-' || *p == '+')
        return false;
    char *e = NULL;
    errno = 0;
    unsigned long long v = strtoull(p, &e, 0);
    if (errno == ERANGE || !e || e == p || e > end)
        return false;
    *next = e;
    *val_out = (uint64_t)v;
    return true;
}

static bool parse_sg_ranges(const char *line, const char *key,
                            sg_range_t *out, size_t cap,
                            size_t *cnt_out, uint64_t *sum_out)
{
    size_t slen = 0;
    size_t cnt = 0;
    uint64_t sum = 0;
    const char *p = kv_ptr(line, key, &slen);
    if (!p || slen == 0 || (slen == 1 && p[0] == '-')) {
        *cnt_out = 0;
        if (sum_out)
            *sum_out = 0;
        return true;
    }

    const char *end = p + slen;
    while (p < end) {
        if (cnt >= cap)
            return false;
        const char *e1 = NULL;
        const char *e2 = NULL;
        uint64_t a = 0;
        uint64_t l = 0;
        if (!parse_u64_token(p, end, &e1, &a) || e1 >= end || *e1 != ':')
            return false;
        if (!parse_u64_token(e1 + 1, end, &e2, &l))
            return false;
        if (l > UINT64_MAX - sum)
            return false;
        out[cnt].addr = a;
        out[cnt].len = l;
        sum += l;
        cnt++;
        if (e2 == end) {
            p = end;
            break;
        }
        if (*e2 != ',' || e2 + 1 >= end)
            return false;
        p = e2 + 1;
    }

    *cnt_out = cnt;
    if (sum_out)
        *sum_out = sum;
    return true;
}

/*
 * Minimal 1 MiB RAM-disk payload responder for generic transport tests that
 * use virtio-blk requests as their vehicle. Invoked strictly after DEV_POP_*
 * validates the descriptor chain.
 */
static uint32_t blk_vehicle(const uint8_t *in, size_t in_len, uint64_t wcap,
                            uint8_t *out, size_t out_cap, size_t *out_len)
{
    *out_len = 0;
    if (wcap == 0 || out_cap == 0)
        return 0;
    if (in_len < 16) {
        out[0] = 1;
        *out_len = 1;
        return 1;
    }
    uint32_t type = rd32(in);
    uint64_t sec = rd64(in + 8);
    if (type == 0) { /* VIRTIO_BLK_T_IN */
        uint64_t dlen = wcap - 1;
        if (wcap > out_cap) {
            out[0] = 1;
            *out_len = 1;
            return 1;
        }
        if (sec <= BLK_DISK_SECTORS && dlen <= BLK_DISK_BYTES - sec * 512u) {
            if (dlen)
                memcpy(out, g_blk_disk + sec * 512u, (size_t)dlen);
            out[dlen] = 0;
        } else {
            if (dlen)
                memset(out, 0, (size_t)dlen);
            out[dlen] = 1;
        }
        *out_len = (size_t)wcap;
        return (uint32_t)wcap;
    }
    if (type == 1) { /* VIRTIO_BLK_T_OUT */
        size_t dlen = in_len - 16u;
        if (sec <= BLK_DISK_SECTORS && dlen <= BLK_DISK_BYTES - sec * 512u) {
            if (dlen)
                memcpy(g_blk_disk + sec * 512u, in + 16u, dlen);
            out[0] = 0;
        } else {
            out[0] = 1;
        }
        *out_len = 1;
        return 1;
    }
    if (type == 4) { /* VIRTIO_BLK_T_FLUSH */
        out[0] = 0;
        *out_len = 1;
        return 1;
    }
    if (type == 8 && wcap <= out_cap) { /* VIRTIO_BLK_T_GET_ID */
        static const char id[] = "lean-virtio-blk";
        uint64_t dlen = wcap - 1;
        memset(out, 0, (size_t)dlen);
        memcpy(out, id, dlen < sizeof(id) - 1 ? (size_t)dlen : sizeof(id) - 1);
        out[dlen] = 0;
        *out_len = (size_t)wcap;
        return (uint32_t)wcap;
    }
    out[0] = 2;
    *out_len = 1;
    return 1;
}

static void scatter_resp(const sg_range_t *wr, size_t nwr,
                         const uint8_t *resp, size_t rlen)
{
    size_t off = 0;
    for (size_t i = 0; i < nwr && off < rlen; ++i) {
        size_t take = rlen - off;
        if (take > wr[i].len)
            take = (size_t)wr[i].len;
        if (take > 0 && ram_contains(wr[i].addr, take))
            memcpy(ram_ptr(wr[i].addr), resp + off, take);
        off += take;
    }
}

static bool gather_read(const sg_range_t *rd, size_t nrd, size_t *tot_out)
{
    size_t tot = 0;
    for (size_t i = 0; i < nrd; ++i) {
        if (rd[i].len > MAX_IO_BUF - tot || !ram_contains(rd[i].addr, rd[i].len))
            return false;
        if (rd[i].len > 0) {
            memcpy(g_read_buf + tot, ram_ptr(rd[i].addr), (size_t)rd[i].len);
            tot += (size_t)rd[i].len;
        }
    }
    *tot_out = tot;
    return true;
}

static int send_pop_cmd(const char *cmd, uint32_t qidx,
                        const uint8_t *direct, size_t direct_len,
                        const uint8_t *ind, size_t ind_len,
                        bool is_split, uint16_t av_idx, uint16_t av_head,
                        char *err, size_t err_sz)
{
    const char *dhex = to_hex(direct, direct_len, err, err_sz);
    if (!dhex)
        return -1;

    int wrc;
    if (is_split) {
        wrc = fprintf(g_to_oracle, "%s %u %u %u %u %s",
                      cmd, g_dev_id, qidx, av_idx, av_head, dhex);
    } else {
        wrc = fprintf(g_to_oracle, "%s %u %u %s",
                      cmd, g_dev_id, qidx, dhex);
    }
    if (wrc < 0)
        goto write_err;

    if (ind) {
        const char *ihex = to_hex(ind, ind_len, err, err_sz);
        if (!ihex)
            return -1;
        if (fprintf(g_to_oracle, " %s\n", ihex) < 0)
            goto write_err;
    } else if (fputc('\n', g_to_oracle) == EOF) {
        goto write_err;
    }

    if (fflush(g_to_oracle) != 0 || ferror(g_to_oracle))
        goto write_err;

    ssize_t ln = getline(&g_line, &g_line_cap, g_from_oracle);
    if (ln <= 0)
        goto write_err;
    while (ln > 0 && (g_line[ln - 1] == '\n' || g_line[ln - 1] == '\r'))
        g_line[--ln] = '\0';
    return 0;

write_err:
    {
        pid_t dead = g_oracle_pid;
        int st = 0;
        oracle_close_child(false, &st);
        format_child_exit(dead, st, err, err_sz);
        return -1;
    }
}

static int drain_queue(uint32_t qidx, char *err, size_t err_sz)
{
    sg_range_t rd[MAX_SG_RANGES], wr[MAX_SG_RANGES];

    for (int iter = 0; iter < 512; ++iter) {
        const char *qi = oracle_rpc(err, err_sz, "DEV_QUEUE_INFO %u %u",
                                    g_dev_id, qidx);
        if (!qi)
            return -1;
        if (strncmp(qi, "OK ", 3) != 0)
            break;
        if (!kv_u64(qi, "live", 0) || !kv_u64(qi, "enabled", 0) ||
            kv_u64(qi, "needs_reset", 0))
            break;

        uint32_t qsize = (uint32_t)kv_u64(qi, "size", 0);
        bool is_packed = kv_u64(qi, "packed", 0) != 0;
        bool evt_idx = kv_u64(qi, "event_idx", 0) != 0;
        uint64_t desc_addr = kv_u64(qi, "desc", 0);
        uint64_t drv_addr = kv_u64(qi, "drv", 0);
        uint64_t dev_addr = kv_u64(qi, "dev", 0);
        uint32_t next_av = (uint32_t)kv_u64(qi, "next_avail", 0);

        if (qsize == 0 || qsize > 32768 ||
            !ram_contains(desc_addr, (uint64_t)qsize * 16ULL))
            break;

        const uint8_t *direct = ram_ptr(desc_addr);
        size_t direct_len = (size_t)qsize * 16u;

        if (!is_packed) {
            if (!ram_contains(drv_addr, 6ULL + 2ULL * qsize) ||
                !ram_contains(dev_addr, 6ULL + 8ULL * qsize))
                break;

            const uint8_t *av = ram_ptr(drv_addr);
            uint8_t *us = ram_ptr(dev_addr);
            uint16_t av_flags = rd16(av);
            uint16_t av_idx = rd16(av + 2);
            uint16_t used_ev = rd16(av + 4 + 2 * qsize);
            if (av_idx == (uint16_t)next_av)
                break;
            uint16_t av_head = rd16(av + 4 + 2 * (next_av % qsize));

            const uint8_t *ind = NULL;
            size_t ind_len = 0;
            if (av_head < qsize &&
                (rd16(direct + (size_t)av_head * 16u + 12u) &
                 VRING_DESC_F_INDIRECT)) {
                uint64_t ia = rd64(direct + (size_t)av_head * 16u);
                uint32_t il = rd32(direct + (size_t)av_head * 16u + 8u);
                if (il > 0 && (il % 16u) == 0 && il <= 65536u &&
                    ram_contains(ia, il)) {
                    ind = ram_ptr(ia);
                    ind_len = il;
                }
            }

            if (send_pop_cmd("DEV_POP_SPLIT", qidx, direct, direct_len,
                             ind, ind_len, true, av_idx, av_head,
                             err, err_sz) < 0)
                return -1;
            if (!kv_eq(g_line, "status", "popped"))
                break;

            uint16_t head_idx = (uint16_t)kv_u64(g_line, "head", 0);
            uint64_t wcap = 0;
            size_t nrd = 0, nwr = 0, rtot = 0;
            bool sg_ok = parse_sg_ranges(g_line, "readable", rd, MAX_SG_RANGES,
                                         &nrd, NULL) &&
                         parse_sg_ranges(g_line, "writable", wr, MAX_SG_RANGES,
                                         &nwr, &wcap) &&
                         gather_read(rd, nrd, &rtot);
            if (!sg_ok) {
                fprintf(stderr,
                        "[vv] warning: malformed/oversized SG ranges on q=%u\n",
                        qidx);
                if (g_is_transport) {
                    const char *abort_comp = oracle_rpc(
                        err, err_sz, "DEV_COMPLETE_SPLIT %u %u %u %u %u 0",
                        g_dev_id, qidx, head_idx, av_flags, used_ev);
                    if (!abort_comp)
                        return -1;
                } else {
                    const char *abort_comp = oracle_rpc(
                        err, err_sz, "DEV_COMPLETE_SPLIT %u %u %u %u %u -",
                        g_dev_id, qidx, head_idx, av_flags, used_ev);
                    if (!abort_comp)
                        return -1;
                }
                break;
            }

            const char *comp = NULL;
            size_t resp_len = 0;
            if (g_is_transport) {
                uint32_t ulen = blk_vehicle(g_read_buf, rtot, wcap,
                                            g_resp_buf, sizeof(g_resp_buf),
                                            &resp_len);
                comp = oracle_rpc(err, err_sz,
                                  "DEV_COMPLETE_SPLIT %u %u %u %u %u %u",
                                  g_dev_id, qidx, head_idx, av_flags,
                                  used_ev, ulen);
            } else {
                const char *rhex_in = to_hex(g_read_buf, rtot, err, err_sz);
                if (!rhex_in)
                    return -1;
                comp = oracle_rpc(err, err_sz,
                                  "DEV_COMPLETE_SPLIT %u %u %u %u %u %s",
                                  g_dev_id, qidx, head_idx, av_flags,
                                  used_ev, rhex_in);
                if (comp) {
                    size_t hlen = 0;
                    const char *rhex = kv_ptr(comp, "resp", &hlen);
                    if (rhex)
                        resp_len = from_hex(rhex, hlen, g_resp_buf,
                                            sizeof(g_resp_buf));
                }
            }
            if (!comp)
                return -1;
            if (!kv_eq(comp, "status", "ok"))
                break;

            scatter_resp(wr, nwr, g_resp_buf, resp_len);
            uint32_t uid = (uint32_t)kv_u64(comp, "used_id", 0);
            uint32_t ulen = (uint32_t)kv_u64(comp, "used_len", 0);
            uint32_t uslot = (uint32_t)kv_u64(comp, "used_slot", 0);
            uint32_t nused = (uint32_t)kv_u64(comp, "next_used", 0);
            uint32_t nav = (uint32_t)kv_u64(comp, "next_avail", 0);
            wr32(us + 4 + (size_t)(uslot % qsize) * 8u + 0u, uid);
            wr32(us + 4 + (size_t)(uslot % qsize) * 8u + 4u, ulen);
            __sync_synchronize();
            wr16(us + 2, (uint16_t)nused);
            if (evt_idx)
                wr16(us + 4 + (size_t)qsize * 8u, (uint16_t)nav);
            __sync_synchronize();
        } else {
            if (!ram_contains(drv_addr, 4ULL) || !ram_contains(dev_addr, 4ULL))
                break;

            uint16_t ev_ow = rd16(ram_ptr(drv_addr));
            uint16_t ev_fl = rd16(ram_ptr(drv_addr) + 2);

            const uint8_t *ind = NULL;
            size_t ind_len = 0;
            if (next_av < qsize &&
                (rd16(direct + (size_t)next_av * 16u + 14u) &
                 VRING_DESC_F_INDIRECT)) {
                uint64_t ia = rd64(direct + (size_t)next_av * 16u);
                uint32_t il = rd32(direct + (size_t)next_av * 16u + 8u);
                if (il > 0 && (il % 16u) == 0 && il <= 65536u &&
                    ram_contains(ia, il)) {
                    ind = ram_ptr(ia);
                    ind_len = il;
                }
            }

            if (send_pop_cmd("DEV_POP_PACKED", qidx, direct, direct_len,
                             ind, ind_len, false, 0, 0, err, err_sz) < 0)
                return -1;
            if (!kv_eq(g_line, "status", "popped"))
                break;

            uint32_t bid = (uint32_t)kv_u64(g_line, "id", 0);
            uint64_t wcap = 0;
            size_t nrd = 0, nwr = 0, rtot = 0;
            bool sg_ok = parse_sg_ranges(g_line, "readable", rd, MAX_SG_RANGES,
                                         &nrd, NULL) &&
                         parse_sg_ranges(g_line, "writable", wr, MAX_SG_RANGES,
                                         &nwr, &wcap) &&
                         gather_read(rd, nrd, &rtot);
            if (!sg_ok) {
                fprintf(stderr,
                        "[vv] warning: malformed/oversized packed SG ranges on q=%u\n",
                        qidx);
                if (g_is_transport) {
                    const char *abort_comp = oracle_rpc(
                        err, err_sz, "DEV_COMPLETE_PACKED %u %u %u %u %u 0",
                        g_dev_id, qidx, bid, ev_fl, ev_ow);
                    if (!abort_comp)
                        return -1;
                } else {
                    const char *abort_comp = oracle_rpc(
                        err, err_sz, "DEV_COMPLETE_PACKED %u %u %u %u %u -",
                        g_dev_id, qidx, bid, ev_fl, ev_ow);
                    if (!abort_comp)
                        return -1;
                }
                break;
            }

            const char *comp = NULL;
            size_t resp_len = 0;
            if (g_is_transport) {
                uint32_t ulen = blk_vehicle(g_read_buf, rtot, wcap,
                                            g_resp_buf, sizeof(g_resp_buf),
                                            &resp_len);
                comp = oracle_rpc(err, err_sz,
                                  "DEV_COMPLETE_PACKED %u %u %u %u %u %u",
                                  g_dev_id, qidx, bid, ev_fl, ev_ow, ulen);
            } else {
                const char *rhex_in = to_hex(g_read_buf, rtot, err, err_sz);
                if (!rhex_in)
                    return -1;
                comp = oracle_rpc(err, err_sz,
                                  "DEV_COMPLETE_PACKED %u %u %u %u %u %s",
                                  g_dev_id, qidx, bid, ev_fl, ev_ow, rhex_in);
                if (comp) {
                    size_t hlen = 0;
                    const char *rhex = kv_ptr(comp, "resp", &hlen);
                    if (rhex)
                        resp_len = from_hex(rhex, hlen, g_resp_buf,
                                            sizeof(g_resp_buf));
                }
            }
            if (!comp)
                return -1;
            if (!kv_eq(comp, "status", "ok"))
                break;

            scatter_resp(wr, nwr, g_resp_buf, resp_len);
            uint32_t uid = (uint32_t)kv_u64(comp, "used_id", 0);
            uint32_t ulen = (uint32_t)kv_u64(comp, "used_len", 0);
            uint32_t uslot = (uint32_t)kv_u64(comp, "used_slot", 0);
            bool uwrap = kv_u64(comp, "used_wrap", 0) != 0;
            uint8_t *ds = ram_ptr(desc_addr) + (size_t)(uslot % qsize) * 16u;
            wr64(ds, 0ULL);
            wr32(ds + 8, ulen);
            wr16(ds + 12, (uint16_t)uid);
            __sync_synchronize();
            uint16_t fl = (ulen > 0 ? VRING_DESC_F_WRITE : 0u) |
                          (uwrap ? (VRING_PACKED_DESC_F_AVAIL |
                                    VRING_PACKED_DESC_F_USED) : 0u);
            wr16(ds + 14, fl);
            __sync_synchronize();
        }
    }
    return 0;
}

static int sync_msix_pba(char *err, size_t err_sz)
{
    if (g_is_mmio)
        return 0;
    bool fn_masked = pci_emu_msix_fn_masked();
    const uint8_t *tbl = pci_emu_msix_table();
    uint8_t *pba = pci_emu_msix_pba();

    for (uint32_t v = 0; v < ORACLE_MAX_MSIX_VECTORS; ++v) {
        const char *resp = oracle_rpc(err, err_sz, "DEV_MSIX_COUNT %u %u",
                                      g_dev_id, v);
        if (!resp)
            return -1;
        uint64_t cnt = kv_u64(resp, "count", 0);
        if (cnt < g_msix_seen[v])
            g_msix_seen[v] = 0;
        if (cnt > g_msix_seen[v]) {
            g_msix_seen[v] = cnt;
            if (fn_masked || (rd32(tbl + v * 16u + 12u) & 1u))
                pba[v / 8u] |= (uint8_t)(1u << (v % 8u));
        }
    }
    return 0;
}

static const char *region_str(uint32_t r)
{
    switch (r) {
    case REG_PCI_COMMON: return "common";
    case REG_PCI_ISR:    return "isr";
    case REG_PCI_DEVCFG: return "devcfg";
    case REG_PCI_NOTIFY: return "notify";
    case REG_MMIO:       return "mmio";
    default:             return "invalid";
    }
}

int dev_client_init(char *err, size_t err_sz)
{
    if (oracle_spawn(err, err_sz) < 0)
        return -1;

    memset(g_msix_seen, 0, sizeof(g_msix_seen));
    const char *tr = g_is_mmio ? "mmio" : "pci";
    const char *resp = NULL;

    if (g_active_dev_id == VIRTIO_PCI_DEVICE_RNG) {
        g_is_transport = false;
        resp = oracle_rpc(err, err_sz,
                          "DEV_INIT %s entropy 0x%" PRIx64 ":0x%" PRIx64,
                          tr, GUEST_RAM_PHYS_BASE, GUEST_RAM_SIZE);
    } else if (g_active_dev_id == VIRTIO_PCI_DEVICE_CONSOLE) {
        g_is_transport = false;
        resp = oracle_rpc(err, err_sz,
                          "DEV_INIT %s console 0x%" PRIx64 ":0x%" PRIx64
                          " singleport=%d no_emerg=%d",
                          tr, GUEST_RAM_PHYS_BASE, GUEST_RAM_SIZE,
                          g_singleport ? 1 : 0, g_no_emerg ? 1 : 0);
    } else {
        g_is_transport = true;
        g_blk_disk = calloc(1, BLK_DISK_BYTES);
        if (!g_blk_disk) {
            snprintf(err, err_sz, "out of memory allocating blk disk");
            oracle_close_child(true, NULL);
            return -1;
        }
        uint8_t blk_cfg[64] = {0};
        wr32(blk_cfg + 0, BLK_DISK_SECTORS);
        wr32(blk_cfg + 8, 65536u);
        wr32(blk_cfg + 12, 128u);
        wr32(blk_cfg + 20, 512u);
        const char *cfg_hex = to_hex(blk_cfg, sizeof(blk_cfg), err, err_sz);
        if (!cfg_hex) {
            oracle_close_child(true, NULL);
            return -1;
        }
        resp = oracle_rpc(err, err_sz,
                          "DEV_INIT %s transport 0x%" PRIx64 ":0x%" PRIx64
                          " device_id=2 config_hex=%s",
                          tr, GUEST_RAM_PHYS_BASE, GUEST_RAM_SIZE, cfg_hex);
    }

    if (!resp)
        return -1;
    if (sscanf(resp, "OK %u", &g_dev_id) != 1 || g_dev_id == 0) {
        snprintf(err, err_sz, "DEV_INIT failed: %s", resp);
        oracle_close_child(true, NULL);
        return -1;
    }
    return 0;
}

void dev_client_shutdown(void)
{
    if (g_dev_id != 0 && g_to_oracle && g_from_oracle) {
        char discard[128];
        (void)oracle_rpc(discard, sizeof(discard), "DEV_FREE %u", g_dev_id);
        g_dev_id = 0;
    }
    oracle_close_child(false, NULL);
}

int dev_client_handle(uint32_t cmd, uint32_t r, uint32_t off, uint32_t w,
                      uint64_t val, uint64_t *ret_out,
                      char *err, size_t err_sz)
{
    uint64_t rval = 0;
    uint8_t *msix_tbl = pci_emu_msix_table();
    uint8_t *msix_pba = pci_emu_msix_pba();

    if (cmd == CMD_READ) {
        if (r == REG_MSIX_TABLE) {
            if (off <= MSIX_TABLE_BYTES && w <= MSIX_TABLE_BYTES - off) {
                rval = (w == 1) ? msix_tbl[off]
                     : (w == 2) ? rd16(msix_tbl + off)
                     : (w == 4) ? rd32(msix_tbl + off)
                     : rd64(msix_tbl + off);
            }
        } else if (r == REG_MSIX_PBA) {
            if (off <= MSIX_PBA_BYTES && w <= MSIX_PBA_BYTES - off) {
                rval = (w == 1) ? msix_pba[off]
                     : (w == 2) ? rd16(msix_pba + off)
                     : (w == 4) ? rd32(msix_pba + off)
                     : rd64(msix_pba + off);
            }
        } else if (r != REG_IGNORE) {
            const char *resp = oracle_rpc(err, err_sz, "DEV_READ %u %s %u %u",
                                          g_dev_id, region_str(r), off, w);
            if (!resp)
                return -1;
            rval = kv_u64(resp, "val", 0);
        }
    } else if (cmd == CMD_WRITE) {
        if (r == REG_MSIX_TABLE) {
            if (off <= MSIX_TABLE_BYTES && w <= MSIX_TABLE_BYTES - off) {
                if (w == 1)
                    msix_tbl[off] = (uint8_t)val;
                else if (w == 2)
                    wr16(msix_tbl + off, (uint16_t)val);
                else if (w == 4)
                    wr32(msix_tbl + off, (uint32_t)val);
                else
                    wr64(msix_tbl + off, val);

                uint32_t vec = off / 16u;
                uint32_t voff = off % 16u;
                if (vec < ORACLE_MAX_MSIX_VECTORS &&
                    voff <= 12u && voff + w >= 13u &&
                    !pci_emu_msix_fn_masked() &&
                    !(rd32(msix_tbl + vec * 16u + 12u) & 1u))
                    msix_pba[vec / 8u] &= (uint8_t)~(1u << (vec % 8u));
            }
        } else if (r != REG_MSIX_PBA && r != REG_IGNORE) {
            bool is_notify = (r == REG_PCI_NOTIFY) ||
                             (r == REG_MMIO && off == VIRTIO_MMIO_QUEUE_NOTIFY);
            bool has_hint = false;
            uint16_t hint = 0;
            if (is_notify) {
                const char *qi = oracle_rpc(err, err_sz,
                                            "DEV_QUEUE_INFO %u %u",
                                            g_dev_id,
                                            (uint32_t)(val & 0xFFFFu));
                if (!qi)
                    return -1;
                uint64_t da = kv_u64(qi, "drv", 0);
                if (strncmp(qi, "OK ", 3) == 0 &&
                    !kv_u64(qi, "packed", 0) &&
                    !kv_u64(qi, "notif_data", 0) &&
                    ram_contains(da, 4ULL)) {
                    hint = rd16(ram_ptr(da) + 2);
                    has_hint = true;
                }
            }
            const char *wr_resp = has_hint
                ? oracle_rpc(err, err_sz,
                             "DEV_WRITE %u %s %u %u 0x%" PRIx64 " %u",
                             g_dev_id, region_str(r), off, w, val,
                             (unsigned)hint)
                : oracle_rpc(err, err_sz,
                             "DEV_WRITE %u %s %u %u 0x%" PRIx64,
                             g_dev_id, region_str(r), off, w, val);
            if (!wr_resp)
                return -1;

            if ((r == REG_PCI_COMMON && off == 0x14 && w == 1 && val == 0) ||
                (r == REG_MMIO && off == VIRTIO_MMIO_STATUS && val == 0)) {
                memset(g_msix_seen, 0, sizeof(g_msix_seen));
                pci_emu_reset_msix_state();
            }

            int64_t nq = kv_i64(wr_resp, "notify_q", -1);
            if (nq >= 0 && drain_queue((uint32_t)nq, err, err_sz) < 0)
                return -1;
            if (sync_msix_pba(err, err_sz) < 0)
                return -1;
        }
    } else if (cmd == CMD_SET_MSIX) {
        const char *resp = oracle_rpc(err, err_sz, "DEV_SET_MSIX %u %u %u",
                                      g_dev_id, val ? 1u : 0u, w);
        if (!resp)
            return -1;
    }

    *ret_out = rval;
    return 0;
}

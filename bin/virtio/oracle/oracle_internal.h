/* SPDX-License-Identifier: Apache-2.0 */
#ifndef VV_ORACLE_INTERNAL_H
#define VV_ORACLE_INTERNAL_H

#if !defined(__x86_64__) || !defined(__linux__)
#error "virtio-oracle requires x86-64 Linux"
#endif

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define GUEST_RAM_PHYS_BASE   0x00010000ULL
#define GUEST_RAM_TOP         0x20000000ULL
#define GUEST_RAM_SIZE        (GUEST_RAM_TOP - GUEST_RAM_PHYS_BASE)
#define GUEST_RAM_ALLOC_START 0x00100000ULL
#define GUEST_RAM_ALLOC_LIM   (GUEST_RAM_SIZE - 4ULL * 1024ULL * 1024ULL)

#define BAR4_PHYS_BASE        0xFE000000ULL
#define BAR4_SIZE             0x10000ULL
#define SIB_BAR4_PHYS_BASE    0xFE100000ULL
#define MMIO_PHYS_BASE        0xFE200000ULL
#define MMIO_REGION_SIZE      0x1000ULL

#define BAR_OFF_COMMON        0x0000u
#define BAR_OFF_ISR           0x1000u
#define BAR_OFF_DEVCFG        0x2000u
#define BAR_OFF_NOTIFY        0x3000u
#define BAR_OFF_MSIX_TABLE    0x4000u
#define BAR_OFF_MSIX_PBA      0x5000u

#define SYNTH_PCI_FD_PRIMARY  0x50000
#define SYNTH_PCI_FD_SIBLING  0x50001

#define ORACLE_MAX_MSIX_VECTORS 8u
#define MSIX_TABLE_BYTES      4096u
#define MSIX_PBA_BYTES        64u

enum {
    REG_PCI_COMMON = 0,
    REG_PCI_ISR = 1,
    REG_PCI_DEVCFG = 2,
    REG_PCI_NOTIFY = 3,
    REG_MMIO = 4,
    REG_MSIX_TABLE = 100,
    REG_MSIX_PBA = 101,
    REG_IGNORE = 999
};

enum {
    CMD_READ = 1,
    CMD_WRITE = 2,
    CMD_SET_MSIX = 3
};

static inline uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static inline uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline uint64_t rd64(const uint8_t *p)
{
    return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32);
}

static inline void wr16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static inline void wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static inline void wr64(uint8_t *p, uint64_t v)
{
    wr32(p, (uint32_t)v);
    wr32(p + 4, (uint32_t)(v >> 32));
}

/* Synthetic guest RAM arena (pci_emu.c) */
void ram_init_arena(void);
void ram_cleanup_arena(void);
bool ram_contains(uint64_t phys, uint64_t len);
uint8_t *ram_ptr(uint64_t phys);

/* Virtual PCI config, sysfs and MSI-X backing store (pci_emu.c) */
void pci_emu_init(uint16_t active_dev_id, bool is_mmio);
void pci_emu_cleanup(void);
void pci_emu_cleanup_sysfs_async(void);
bool pci_emu_msix_fn_masked(void);
uint8_t *pci_emu_msix_table(void);
uint8_t *pci_emu_msix_pba(void);
void pci_emu_clear_pba_on_unmask(void);
void pci_emu_reset_msix_state(void);

/* Stateful DEV_* pipe client (dev_client.c; called on worker thread only) */
void dev_client_set_config(const char *oracle_path, uint16_t dev_id,
                           bool is_mmio, bool singleport, bool no_emerg);
int dev_client_init(char *err, size_t err_sz);
void dev_client_shutdown(void);
int dev_client_handle(uint32_t cmd, uint32_t region, uint32_t off,
                      uint32_t width, uint64_t val, uint64_t *ret_out,
                      char *err, size_t err_sz);

/* PROT_NONE trap bridge and futex RPC worker (mmio_bridge.c) */
void mmio_bridge_init_traps(void);
void mmio_bridge_cleanup_traps(void);
uint8_t *mmio_bridge_bar4(void);
uint8_t *mmio_bridge_sib_bar4(void);
uint8_t *mmio_bridge_mmio(void);
void mmio_bridge_start_worker(void);
void mmio_bridge_stop_worker(void);
uint64_t mmio_bridge_rpc(uint32_t cmd, uint32_t region, uint32_t off,
                         uint32_t width, uint64_t val);

#endif /* VV_ORACLE_INTERNAL_H */

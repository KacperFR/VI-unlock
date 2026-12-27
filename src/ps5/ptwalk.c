/* ptwalk.c -- Clean x86-64 4-level page-table walker over PS5 kernel DMAP.
 * Supports FW 8.xx through 14.42 (probes vm_pmap + 0x20 for FW 14.23+ first). */
#include "ptwalk.h"

#include <string.h>

#ifndef HOST_TEST
#include <ps5/kernel.h>
#endif

#define X86_PTE_PRESENT  (1ull << 0)
#define X86_PTE_RW       (1ull << 1)
#define X86_PTE_PS       (1ull << 7)
#define X86_PTE_ADDRMASK 0x0000fffffffff000ull

#ifndef HOST_TEST
static uint32_t g_cached_pid = 0;
static uint64_t g_cached_pml4_kva = 0;
static uint64_t g_cached_dmap_base = 0;

static int kread_u64(uint64_t kva, uint64_t *out) {
    return (kernel_copyout((intptr_t)kva, out, sizeof(*out)) == 0) ? 0 : -1;
}

static int find_pml4_kva(uint32_t pid, uint64_t *out_pml4, uint64_t *out_dmap) {
    /* Candidate vm_pmap offsets inside struct vmspace across PS5 firmwares
     * (0x308 on FW 14.23+, 0x2e8 on earlier FW). */
    static const uint32_t k_pmap_offs[] = { 0u, 0x308u, 0x2e8u, 0x2f0u, 0x2f8u, 0x300u, 0x310u, 0x2e0u };
    intptr_t proc;
    uint64_t vmspace = 0;
    size_t i;

    if (g_cached_pid == pid && g_cached_pml4_kva != 0ull && g_cached_dmap_base != 0ull) {
        *out_pml4 = g_cached_pml4_kva;
        *out_dmap = g_cached_dmap_base;
        return 0;
    }

    proc = kernel_get_proc((pid_t)pid);
    if (!proc)
        return -1;
    if (kread_u64((uint64_t)proc + (uint64_t)KERNEL_OFFSET_PROC_P_VMSPACE, &vmspace) != 0 ||
        vmspace < 0xffff800000000000ull)
        return -1;

    for (i = 0; i < sizeof(k_pmap_offs) / sizeof(k_pmap_offs[0]); i++) {
        uint64_t pml4_kva = 0, cr3_pa = 0, dmap = 0, probe = 0;
        uint32_t off = k_pmap_offs[i];
        if (off == 0u) {
            if (KERNEL_OFFSET_VMSPACE_VM_PMAP <= 0)
                continue;
            off = (uint32_t)KERNEL_OFFSET_VMSPACE_VM_PMAP;
        }
        /* struct pmap: pm_pml4 at +0x20, pm_cr3 at +0x28 on FreeBSD 11 / Orbis */
        if (kread_u64(vmspace + off + 0x20u, &pml4_kva) != 0)
            continue;
        if (kread_u64(vmspace + off + 0x28u, &cr3_pa) != 0)
            continue;
        if (pml4_kva < 0xffff800000000000ull || (pml4_kva & 0xfffull) != 0ull)
            continue;
        if ((cr3_pa & 0xfffull) != 0ull || cr3_pa == 0ull || cr3_pa >= 0x10000000000ull)
            continue;
        dmap = pml4_kva - cr3_pa;
        if (dmap < 0xffff800000000000ull || (dmap & 0x3fffffffull) != 0ull)
            continue;
        if (kread_u64(pml4_kva, &probe) != 0)
            continue;
        g_cached_pid = pid;
        g_cached_pml4_kva = pml4_kva;
        g_cached_dmap_base = dmap;
        *out_pml4 = pml4_kva;
        *out_dmap = dmap;
        return 0;
    }
    return -1;
}

void viu_pt_reset_cache(void) {
    g_cached_pid = 0;
    g_cached_pml4_kva = 0;
    g_cached_dmap_base = 0;
}

int viu_pt_resolve(uint32_t pid, uint64_t va, struct viu_pt_leaf *out) {
    uint64_t pml4_kva = 0, dmap = 0;
    uint64_t e4 = 0, e3 = 0, e2 = 0, e1 = 0;
    uint64_t idx4 = (va >> 39) & 0x1ffull;
    uint64_t idx3 = (va >> 30) & 0x1ffull;
    uint64_t idx2 = (va >> 21) & 0x1ffull;
    uint64_t idx1 = (va >> 12) & 0x1ffull;

    if (!out || va >= 0x0000800000000000ull)
        return VIU_PT_ERR_ARGS;
    if (find_pml4_kva(pid, &pml4_kva, &dmap) != 0)
        return VIU_PT_ERR_PMAP;

    if (kread_u64(pml4_kva + idx4 * 8u, &e4) != 0 || !(e4 & X86_PTE_PRESENT))
        return VIU_PT_ERR_UNMAPPED;
    if (kread_u64(dmap + (e4 & X86_PTE_ADDRMASK) + idx3 * 8u, &e3) != 0 || !(e3 & X86_PTE_PRESENT))
        return VIU_PT_ERR_UNMAPPED;
    if (e3 & X86_PTE_PS) {
        out->phys_addr = (e3 & 0x0000ffffc0000000ull) | (va & 0x3fffffffull);
        out->page_size = 0x40000000ull;
        out->pte_flags = e3;
        out->writable  = ((e4 & e3 & X86_PTE_RW) != 0ull) ? 1 : 0;
        return VIU_PT_OK;
    }

    if (kread_u64(dmap + (e3 & X86_PTE_ADDRMASK) + idx2 * 8u, &e2) != 0 || !(e2 & X86_PTE_PRESENT))
        return VIU_PT_ERR_UNMAPPED;
    if (e2 & X86_PTE_PS) {
        out->phys_addr = (e2 & 0x0000ffffffe00000ull) | (va & 0x1fffffull);
        out->page_size = 0x200000ull;
        out->pte_flags = e2;
        out->writable  = ((e4 & e3 & e2 & X86_PTE_RW) != 0ull) ? 1 : 0;
        return VIU_PT_OK;
    }

    if (kread_u64(dmap + (e2 & X86_PTE_ADDRMASK) + idx1 * 8u, &e1) != 0 || !(e1 & X86_PTE_PRESENT))
        return VIU_PT_ERR_UNMAPPED;

    out->phys_addr = (e1 & X86_PTE_ADDRMASK) | (va & 0xfffull);
    out->page_size = 0x1000ull;
    out->pte_flags = e1;
    out->writable  = ((e4 & e3 & e2 & e1 & X86_PTE_RW) != 0ull) ? 1 : 0;
    return VIU_PT_OK;
}

static int dmap_write_impl(uint32_t pid, uint64_t va, const void *src, size_t len, int require_rw) {
    const uint8_t *p = (const uint8_t *)src;

    if (!src)
        return VIU_PT_ERR_ARGS;
    while (len > 0u) {
        struct viu_pt_leaf leaf;
        int rc = viu_pt_resolve(pid, va, &leaf);
        if (rc != VIU_PT_OK)
            return rc;
        if (require_rw && !leaf.writable)
            return VIU_PT_ERR_RO_REFUSED;

        size_t page_rem = (size_t)(leaf.page_size - (va & (leaf.page_size - 1ull)));
        size_t chunk = (len < page_rem) ? len : page_rem;
        if (kernel_copyin(p, (intptr_t)(g_cached_dmap_base + leaf.phys_addr), chunk) != 0)
            return VIU_PT_ERR_IO;
        va  += chunk;
        p   += chunk;
        len -= chunk;
    }
    return VIU_PT_OK;
}

int viu_pt_write_rw(uint32_t pid, uint64_t va, const void *src, size_t len) {
    return dmap_write_impl(pid, va, src, len, 1);
}

int viu_pt_write_code(uint32_t pid, uint64_t va, const void *src, size_t len) {
    return dmap_write_impl(pid, va, src, len, 0);
}

int viu_pt_read(uint32_t pid, uint64_t va, void *dst, size_t len) {
    uint8_t *p = (uint8_t *)dst;

    if (!dst)
        return VIU_PT_ERR_ARGS;
    while (len > 0u) {
        struct viu_pt_leaf leaf;
        int rc = viu_pt_resolve(pid, va, &leaf);
        if (rc != VIU_PT_OK)
            return rc;
        size_t page_rem = (size_t)(leaf.page_size - (va & (leaf.page_size - 1ull)));
        size_t chunk = (len < page_rem) ? len : page_rem;
        if (kernel_copyout((intptr_t)(g_cached_dmap_base + leaf.phys_addr), p, chunk) != 0)
            return VIU_PT_ERR_IO;
        va  += chunk;
        p   += chunk;
        len -= chunk;
    }
    return VIU_PT_OK;
}
#else
void viu_pt_reset_cache(void) {}
int viu_pt_resolve(uint32_t pid, uint64_t va, struct viu_pt_leaf *out) {
    (void)pid; (void)va; (void)out; return VIU_PT_ERR_UNMAPPED;
}
int viu_pt_write_rw(uint32_t pid, uint64_t va, const void *src, size_t len) {
    (void)pid; (void)va; (void)src; (void)len; return VIU_PT_ERR_IO;
}
int viu_pt_write_code(uint32_t pid, uint64_t va, const void *src, size_t len) {
    (void)pid; (void)va; (void)src; (void)len; return VIU_PT_ERR_IO;
}
int viu_pt_read(uint32_t pid, uint64_t va, void *dst, size_t len) {
    (void)pid; (void)va; (void)dst; (void)len; return VIU_PT_ERR_IO;
}
#endif

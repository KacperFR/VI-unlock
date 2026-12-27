/* ptwalk.h -- Safe x86-64 4-level DMAP page-table walker for PS5 (FW 14.xx ready). */
#ifndef VIU_PTWALK_H
#define VIU_PTWALK_H

#include <stddef.h>
#include <stdint.h>

enum viu_pt_status {
    VIU_PT_OK = 0,
    VIU_PT_ERR_ARGS = -1,
    VIU_PT_ERR_PMAP = -2,
    VIU_PT_ERR_UNMAPPED = -3,
    VIU_PT_ERR_RO_REFUSED = -4,
    VIU_PT_ERR_IO = -5,
};

struct viu_pt_leaf {
    uint64_t phys_addr;
    uint64_t page_size;
    uint64_t pte_flags;
    int      writable;
};

/* Translate a user virtual address in `pid` to physical address & leaf flags. */
int viu_pt_resolve(uint32_t pid, uint64_t va, struct viu_pt_leaf *out);

/* Write through DMAP ONLY when leaf PTE has hardware RW=1 (protects COW zero pages). */
int viu_pt_write_rw(uint32_t pid, uint64_t va, const void *src, size_t len);

/* Write through DMAP to code pages (e.g. decrypted FSELF .text / PRX caves). */
int viu_pt_write_code(uint32_t pid, uint64_t va, const void *src, size_t len);

/* Read through DMAP (caller MUST verify non-XOM via mdbg_copyout first!). */
int viu_pt_read(uint32_t pid, uint64_t va, void *dst, size_t len);

void viu_pt_reset_cache(void);

#endif /* VIU_PTWALK_H */

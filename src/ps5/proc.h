/* proc.h -- Safe PS5 process discovery, VMA inspection, COW-safe R/W & SSTOP hold. */
#ifndef VIU_PROC_H
#define VIU_PROC_H

#include <stddef.h>
#include <stdint.h>

struct viu_vma {
    uint64_t start;
    uint64_t end;
    uint32_t prot;
    char     path[128];
};

struct viu_proc_info {
    uint32_t  pid;
    long long start_us;
    char      title_id[16];
    uint64_t  eboot_base;
    uint64_t  text_end;
    uint32_t  text_prot;
};

/* Find a running GTA VI eboot.bin process matching any supported Title ID. */
int viu_proc_find_gtavi(struct viu_proc_info *out);

/* Returns 1 if `pid` is still alive with the same start timestamp, 0 otherwise. */
int viu_proc_alive(uint32_t pid, long long start_us);

/* Verify SDK kernel_get_proc(pid) matches the live ALLPROC list (anti-stale-cache). */
int viu_proc_verify_allproc(uint32_t pid, long long start_us);

/* Stop all threads of `pid` (SIGSTOP + wait for SSTOP across all threads). */
int  viu_proc_hold(uint32_t pid, long long start_us);
void viu_proc_resume(uint32_t pid);

/* Safe memory I/O:
 *   - viu_mem_read: always uses mdbg_copyout first (safe on XOM; never faults).
 *   - viu_mem_write_rw: COW-safe mdbg_copyin first + inverted-sentinel readback,
 *     with strict PTE_RW DMAP fallback (never touches shared zero page).
 *   - viu_mem_write_code: for decrypted FSELF .text / PRX caves (mdbg then DMAP). */
int viu_mem_read(uint32_t pid, uint64_t va, void *dst, size_t len);
int viu_mem_write_rw(uint32_t pid, uint64_t va, const void *src, size_t len);
int viu_mem_write_code(uint32_t pid, uint64_t va, const void *src, size_t len);

/* VMA queries via sysctl(KERN_PROC_VMMAP). */
struct viu_cave_span {
    uint64_t start;
    uint64_t end;
};

void viu_vma_reset_caves(void);
int  viu_vma_find(uint32_t pid, uint64_t va, size_t len, struct viu_vma *out);
int  viu_vma_find_prx_cave(uint32_t pid, size_t need_bytes, uint64_t *out_cave_va);
int  viu_vma_find_exec_cave_ex(uint32_t pid, size_t need_bytes,
                               const struct viu_cave_span *used, size_t used_count,
                               uint64_t *out_cave_va);
int  viu_vma_find_eboot_cave(uint32_t pid, uint64_t base, size_t need_bytes, uint64_t *out_cave_va);
void viu_vma_dump_exec(uint32_t pid);

/* Resolve a symbol inside a HELD process (caller MUST hold via viu_proc_hold). */
uint64_t viu_sym_resolve_held(uint32_t pid, long long start_us,
                              const char *const *libs, const char *name, const char *nid);

/* Safe kernel_mprotect (RW -> RWX) inside a HELD process with dual VMA + vmem check. */
int viu_mprotect_rwx_held(uint32_t pid, long long start_us, uint64_t addr, size_t len);

#endif /* VIU_PROC_H */

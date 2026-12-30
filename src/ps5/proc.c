/* proc.c -- Safe PS5 process discovery, VMA queries, COW-safe R/W & SSTOP hold. */
#include "proc.h"
#include "log.h"
#include "ptwalk.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef HOST_TEST
#include <signal.h>
#include <sys/mman.h>
#include <sys/sysctl.h>
#include <sys/types.h>
#include <sys/user.h>
#include <unistd.h>
#include <ps5/kernel.h>
#include <ps5/mdbg.h>

extern int sceKernelGetAppInfo(pid_t pid, void *info);

static const char *const k_gtavi_tids[] = {
    "PPSA01547",
    "PPSA29660",
    "PPSA38500",
    NULL
};
static int query_kinfo(uint32_t pid, long long *start_us, int *closing, int *stopped, int *traced) {
    int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_PID, (int)pid };
    unsigned char buf[4096];
    size_t len = sizeof(buf);
    const struct kinfo_proc *ki;

    if (start_us) *start_us = -1;
    if (closing)  *closing  = 1;
    if (stopped)  *stopped  = 0;
    if (traced)   *traced   = 0;
    if ((int32_t)pid <= 0)
        return -1;
    if (sysctl(mib, 4, buf, &len, NULL, 0) != 0 || len < sizeof(struct kinfo_proc))
        return -1;
    ki = (const struct kinfo_proc *)buf;
    if ((uint32_t)ki->ki_pid != pid)
        return -1;
    if (start_us)
        *start_us = (long long)ki->ki_start.tv_sec * 1000000ll + (long long)ki->ki_start.tv_usec;
    if (closing)
        *closing = (ki->ki_stat == SZOMB || (ki->ki_flag & P_WEXIT) != 0) ? 1 : 0;
    if (stopped)
        *stopped = (ki->ki_stat == SSTOP) ? 1 : 0;
    if (traced)
        *traced = ((ki->ki_flag & P_TRACED) != 0) ? 1 : 0;
    return 0;
}

static int all_threads_stopped(uint32_t pid) {
    int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_PID | KERN_PROC_INC_THREAD, (int)pid };
    size_t len = 0;
    uint8_t *buf, *p;
    int ok = 1;

    if (sysctl(mib, 4, NULL, &len, NULL, 0) != 0 || len < sizeof(struct kinfo_proc))
        return -1;
    len += len / 4u + 1024u;
    buf = (uint8_t *)malloc(len);
    if (!buf || sysctl(mib, 4, buf, &len, NULL, 0) != 0) {
        free(buf);
        return -1;
    }
    for (p = buf; ok && p + sizeof(struct kinfo_proc) <= buf + len;) {
        const struct kinfo_proc *ki = (const struct kinfo_proc *)p;
        if (ki->ki_structsize < (int)sizeof(struct kinfo_proc) || (uint32_t)ki->ki_pid != pid) {
            ok = -1;
            break;
        }
        if (ki->ki_stat != SSTOP)
            ok = 0;
        p += (size_t)ki->ki_structsize;
    }
    free(buf);
    return ok;
}

int viu_proc_alive(uint32_t pid, long long start_us) {
    long long cur = -1;
    int closing = 1;
    if (query_kinfo(pid, &cur, &closing, NULL, NULL) != 0 || closing)
        return 0;
    if (start_us >= 0 && cur != start_us)
        return 0;
    return 1;
}

int viu_proc_verify_allproc(uint32_t pid, long long start_us) {
    static uint32_t s_ok_pid = 0;
    static long long s_ok_start = -1;
    static intptr_t s_ok_proc = 0;
    intptr_t cached, cur = 0, found = 0;
    int i;

    if (!viu_proc_alive(pid, start_us))
        return 0;
    cached = kernel_get_proc((pid_t)pid);
    if (!cached)
        return 0;
    if (pid == s_ok_pid && start_us == s_ok_start && cached == s_ok_proc)
        return 1;

    if (kernel_copyout(KERNEL_ADDRESS_ALLPROC, &cur, sizeof(cur)) != 0)
        return 0;
    for (i = 0; cur && !found && i < 4096; i++) {
        int32_t apid = 0;
        if (kernel_copyout(cur + KERNEL_OFFSET_PROC_P_PID, &apid, sizeof(apid)) != 0)
            break;
        if ((uint32_t)apid == pid)
            found = cur;
        else if (kernel_copyout(cur, &cur, sizeof(cur)) != 0)
            break;
    }
    if (found && found == cached) {
        s_ok_pid = pid;
        s_ok_start = start_us;
        s_ok_proc = cached;
        return 1;
    }
    viu_log("WARN", "proc: ALLPROC mismatch for pid %u (cached=0x%llx real=0x%llx)",
            pid, (unsigned long long)cached, (unsigned long long)found);
    return 0;
}

int viu_proc_hold(uint32_t pid, long long start_us) {
    long long st0 = -1;
    int closing = 1, stopped = 0, traced = 0;
    unsigned long t0;

    if (query_kinfo(pid, &st0, &closing, &stopped, &traced) != 0 || closing || traced)
        return 0;
    if (start_us >= 0 && st0 != start_us)
        return 0;
    if (!stopped && kill((pid_t)pid, SIGSTOP) != 0)
        return 0;

    t0 = viu_uptime_ms();
    while (viu_uptime_ms() - t0 < 500ul) {
        long long st = -1;
        int cl = 1, stp = 0;
        if (query_kinfo(pid, &st, &cl, &stp, NULL) != 0 || cl || st != st0)
            return 0;
        if (stp) {
            int th = all_threads_stopped(pid);
            if (th == 1 || th == -1)
                return 1;
        }
        usleep(2000);
    }
    viu_proc_resume(pid);
    return 0;
}

void viu_proc_resume(uint32_t pid) {
    int i;
    for (i = 0; i < 8; i++) {
        int closing = 1, stopped = 0;
        kill((pid_t)pid, SIGCONT);
        usleep(3000);
        if (query_kinfo(pid, NULL, &closing, &stopped, NULL) != 0 || closing || !stopped)
            break;
    }
}

int viu_vma_find(uint32_t pid, uint64_t va, size_t len, struct viu_vma *out) {
    int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_VMMAP, (int)pid };
    size_t sz = 0;
    uint8_t *buf, *ptr;
    uint64_t hi = va + len;
    int found = 0;

    if (!va || !len || hi < va)
        return 0;
    if (sysctl(mib, 4, NULL, &sz, NULL, 0) != 0 || sz == 0u)
        return 0;
    sz += sz / 4u + 4096u;
    buf = (uint8_t *)malloc(sz);
    if (!buf || sysctl(mib, 4, buf, &sz, NULL, 0) != 0) {
        free(buf);
        return 0;
    }
    for (ptr = buf; ptr + offsetof(struct kinfo_vmentry, kve_path) <= buf + sz;) {
        struct kinfo_vmentry *kv = (struct kinfo_vmentry *)ptr;
        if (kv->kve_structsize <= 0 || ptr + (size_t)kv->kve_structsize > buf + sz)
            break;
        if (va >= kv->kve_start && hi <= kv->kve_end) {
            if (out) {
                out->start = kv->kve_start;
                out->end   = kv->kve_end;
                out->prot  = (uint32_t)kv->kve_protection;
                snprintf(out->path, sizeof(out->path), "%s", kv->kve_path);
            }
            found = 1;
            break;
        }
        ptr += (size_t)kv->kve_structsize;
    }
    free(buf);
    return found;
}

static int find_eboot_vma(uint32_t pid, uint64_t *base, uint64_t *text_end, uint32_t *prot) {
    int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_VMMAP, (int)pid };
    size_t sz = 0;
    uint8_t *buf, *ptr;
    int found = 0;

    if (sysctl(mib, 4, NULL, &sz, NULL, 0) != 0 || sz == 0u)
        return 0;
    sz += sz / 4u + 4096u;
    buf = (uint8_t *)malloc(sz);
    if (!buf || sysctl(mib, 4, buf, &sz, NULL, 0) != 0) {
        free(buf);
        return 0;
    }
    for (ptr = buf; ptr + offsetof(struct kinfo_vmentry, kve_path) <= buf + sz;) {
        struct kinfo_vmentry *kv = (struct kinfo_vmentry *)ptr;
        if (kv->kve_structsize <= 0 || ptr + (size_t)kv->kve_structsize > buf + sz)
            break;
        if ((kv->kve_protection & KVME_PROT_EXEC) &&
            kv->kve_end - kv->kve_start >= 0x4000000ull &&
            kv->kve_start < 0x100000000ull) {
            if (base)     *base     = kv->kve_start;
            if (text_end) *text_end = kv->kve_end;
            if (prot)     *prot     = (uint32_t)kv->kve_protection;
            found = 1;
            break;
        }
        ptr += (size_t)kv->kve_structsize;
    }
    free(buf);
    return found;
}

int viu_proc_find_gtavi(struct viu_proc_info *out) {
    int mib[3] = { CTL_KERN, KERN_PROC, KERN_PROC_PROC };
    size_t sz = 0;
    uint8_t *buf, *ptr;
    int found = 0;

    if (!out)
        return 0;
    if (sysctl(mib, 3, NULL, &sz, NULL, 0) != 0 || sz == 0u)
        return 0;
    sz += sz / 4u + 4096u;
    buf = (uint8_t *)malloc(sz);
    if (!buf || sysctl(mib, 3, buf, &sz, NULL, 0) != 0) {
        free(buf);
        return 0;
    }
    for (ptr = buf; !found && ptr + sizeof(struct kinfo_proc) <= buf + sz;) {
        const struct kinfo_proc *ki = (const struct kinfo_proc *)ptr;
        if (ki->ki_structsize < (int)sizeof(struct kinfo_proc))
            break;
        if (strcmp(ki->ki_comm, "eboot.bin") == 0 && ki->ki_stat != SZOMB) {
            unsigned char appinfo[128];
            char tid[16];
            memset(appinfo, 0, sizeof(appinfo));
            memset(tid, 0, sizeof(tid));
            if (sceKernelGetAppInfo((pid_t)ki->ki_pid, appinfo) == 0) {
                /* PS5 SceAppInfo stores title_id at offset 0x10 */
                if (memcmp(appinfo + 0x10u, "PPSA", 4u) == 0 ||
                    memcmp(appinfo + 0x10u, "CUSA", 4u) == 0) {
                    memcpy(tid, appinfo + 0x10u, 9u);
                } else {
                    size_t off;
                    for (off = 0u; off + 9u <= sizeof(appinfo); off++) {
                        if (memcmp(appinfo + off, "PPSA", 4u) == 0) {
                            memcpy(tid, appinfo + off, 9u);
                            break;
                        }
                    }
                }
                tid[9] = '\0';
                size_t k;
                for (k = 0; k_gtavi_tids[k]; k++) {
                    if (strcmp(tid, k_gtavi_tids[k]) == 0) {
                        uint64_t eb = 0, te = 0;
                        uint32_t tp = 0;
                        if (find_eboot_vma((uint32_t)ki->ki_pid, &eb, &te, &tp)) {
                            memset(out, 0, sizeof(*out));
                            out->pid        = (uint32_t)ki->ki_pid;
                            out->start_us   = (long long)ki->ki_start.tv_sec * 1000000ll +
                                              (long long)ki->ki_start.tv_usec;
                            out->eboot_base = eb;
                            out->text_end   = te;
                            out->text_prot  = tp;
                            snprintf(out->title_id, sizeof(out->title_id), "%s", tid);
                            found = 1;
                            break;
                        }
                    }
                }
            }
        }
        ptr += (size_t)ki->ki_structsize;
    }
    free(buf);
    return found;
}

int viu_mem_read(uint32_t pid, uint64_t va, void *dst, size_t len) {
    uint8_t *p = (uint8_t *)dst;
    if (!dst || len == 0u)
        return 0;
    while (len > 0u) {
        size_t chunk = (len > 0x10000u) ? 0x10000u : len;
        if (mdbg_copyout((pid_t)pid, (intptr_t)va, p, chunk) != 0)
            return -1;
        va  += chunk;
        p   += chunk;
        len -= chunk;
    }
    return 0;
}

int viu_mem_write_rw(uint32_t pid, uint64_t va, const void *src, size_t len) {
    const uint8_t *p = (const uint8_t *)src;
    uint8_t verify[0x1000];

    if (!src || len == 0u)
        return 0;
    while (len > 0u) {
        size_t k = 0x1000u - (size_t)(va & 0xfffu);
        size_t i;
        int ok = 0;
        if (k > len)
            k = len;

        /* 1. Try mdbg_copyin first so kernel properly COW-faults demand-zero pages. */
        if (mdbg_copyin((pid_t)pid, p, (intptr_t)va, k) == 0) {
            for (i = 0; i < k; i++) verify[i] = (uint8_t)~p[i];
            if (mdbg_copyout((pid_t)pid, (intptr_t)va, verify, k) == 0 &&
                memcmp(verify, p, k) == 0)
                ok = 1;
        }
        /* 2. Fallback ONLY if hardware leaf PTE already has RW=1. */
        if (!ok && viu_pt_write_rw(pid, va, p, k) == VIU_PT_OK) {
            for (i = 0; i < k; i++) verify[i] = (uint8_t)~p[i];
            if (mdbg_copyout((pid_t)pid, (intptr_t)va, verify, k) == 0 &&
                memcmp(verify, p, k) == 0)
                ok = 1;
        }
        if (!ok)
            return -1;
        va  += k;
        p   += k;
        len -= k;
    }
    return 0;
}

int viu_mem_write_code(uint32_t pid, uint64_t va, const void *src, size_t len) {
    const uint8_t *p = (const uint8_t *)src;
    uint8_t verify[0x1000];

    if (!src || len == 0u)
        return 0;
    while (len > 0u) {
        size_t k = 0x1000u - (size_t)(va & 0xfffu);
        size_t i;
        int ok = 0;
        if (k > len)
            k = len;

        if (mdbg_copyin((pid_t)pid, p, (intptr_t)va, k) == 0) {
            for (i = 0; i < k; i++) verify[i] = (uint8_t)~p[i];
            if (mdbg_copyout((pid_t)pid, (intptr_t)va, verify, k) == 0 &&
                memcmp(verify, p, k) == 0)
                ok = 1;
        }
        if (!ok && viu_pt_write_code(pid, va, p, k) == VIU_PT_OK) {
            for (i = 0; i < k; i++) verify[i] = (uint8_t)~p[i];
            if (mdbg_copyout((pid_t)pid, (intptr_t)va, verify, k) == 0 &&
                memcmp(verify, p, k) == 0)
                ok = 1;
        }
        if (!ok)
            return -1;
        va  += k;
        p   += k;
        len -= k;
    }
    return 0;
}

static int vma_matches_tier(const struct kinfo_vmentry *kv, int tier) {
    uint64_t vlen = (kv->kve_end > kv->kve_start) ? (kv->kve_end - kv->kve_start) : 0ull;
    if (!(kv->kve_protection & KVME_PROT_EXEC) || vlen == 0ull)
        return 0;
    if (tier == 0) {
        /* Tier 0: classic private PRX RX segments (e.g. libc.prx 512 KB..4 MB). */
        return kv->kve_start >= 0x100000000ull &&
               kv->kve_start <  0x800000000ull &&
               vlen >= 0x80000ull && vlen <= 0x400000ull;
    }
    if (tier == 1) {
        /* Tier 1: any private PRX RX segment >= 16 KB (smaller/larger app PRXs). */
        return kv->kve_start >= 0x100000000ull &&
               kv->kve_start <  0x800000000ull &&
               vlen >= 0x4000ull && vlen <= 0x4000000ull;
    }
    if (tier == 2) {
        /* Tier 2: private eboot.bin RX segment tail (page-aligned .text padding). */
        return kv->kve_start < 0x100000000ull && vlen >= 0x10000ull;
    }
    return 0;
}

static size_t count_tail_free(const uint8_t *buf, size_t n, size_t *out_k) {
    size_t k = n;
    while (k > 0u && (buf[k - 1u] == 0x00 || buf[k - 1u] == 0x90 || buf[k - 1u] == 0xcc))
        k--;
    if (out_k)
        *out_k = k;
    return n - k;
}

static struct {
    uint32_t pid;
    uint64_t start;
    uint64_t end;
} g_resv_caves[16];
static size_t g_resv_count = 0u;

void viu_vma_reset_caves(void) {
    memset(g_resv_caves, 0, sizeof(g_resv_caves));
    g_resv_count = 0u;
}

int viu_vma_find_exec_cave_ex(uint32_t pid, size_t need_bytes,
                              const struct viu_cave_span *used, size_t used_count,
                              uint64_t *out_cave_va) {
    int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_VMMAP, (int)pid };
    size_t sz = 0;
    uint8_t *buf, *ptr;
    int tier, found = 0;

    if (!out_cave_va || need_bytes == 0u || need_bytes > 0x3800u)
        return 0;
    if (sysctl(mib, 4, NULL, &sz, NULL, 0) != 0 || sz == 0u)
        return 0;
    sz += sz / 4u + 4096u;
    buf = (uint8_t *)malloc(sz);
    if (!buf || sysctl(mib, 4, buf, &sz, NULL, 0) != 0) {
        free(buf);
        return 0;
    }

    for (tier = 0; !found && tier < 3; tier++) {
        for (ptr = buf; !found && ptr + offsetof(struct kinfo_vmentry, kve_path) <= buf + sz;) {
            struct kinfo_vmentry *kv = (struct kinfo_vmentry *)ptr;
            if (kv->kve_structsize <= 0 || ptr + (size_t)kv->kve_structsize > buf + sz)
                break;
            if (vma_matches_tier(kv, tier)) {
                uint64_t vlen = kv->kve_end - kv->kve_start;
                size_t tail_sz = (vlen < 0x4000ull) ? (size_t)vlen : 0x4000u;
                uint64_t scan_va = kv->kve_end - tail_sz;
                uint64_t upper = kv->kve_end;
                size_t u;
                for (u = 0; u < used_count; u++) {
                    if (used[u].end > scan_va && used[u].start < upper)
                        upper = used[u].start;
                }
                for (u = 0; u < g_resv_count; u++) {
                    if (g_resv_caves[u].pid == pid &&
                        g_resv_caves[u].end > scan_va && g_resv_caves[u].start < upper)
                        upper = g_resv_caves[u].start;
                }
                if (upper > scan_va + need_bytes + 64u) {
                    uint8_t tail[0x4000];
                    size_t read_sz = (size_t)(upper - scan_va);
                    if (read_sz > sizeof(tail))
                        read_sz = sizeof(tail);
                    if (viu_mem_read(pid, scan_va, tail, read_sz) == 0) {
                        size_t k = 0;
                        size_t free_tail = count_tail_free(tail, read_sz, &k);
                        if (free_tail >= need_bytes + 64u) {
                            uint64_t cave = (upper - need_bytes) & ~0xffull;
                            if (cave >= scan_va + k + 32u) {
                                *out_cave_va = cave;
                                if (g_resv_count < (sizeof(g_resv_caves) / sizeof(g_resv_caves[0]))) {
                                    g_resv_caves[g_resv_count].pid   = pid;
                                    g_resv_caves[g_resv_count].start = cave;
                                    g_resv_caves[g_resv_count].end   = upper;
                                    g_resv_count++;
                                }
                                viu_log("OK", "proc: selected exec cave @ 0x%llx (%zu B, tier=%d, tail=%zu B, vma=0x%llx..0x%llx prot=0x%x)",
                                        (unsigned long long)cave, need_bytes, tier, free_tail,
                                        (unsigned long long)kv->kve_start, (unsigned long long)kv->kve_end,
                                        (unsigned)kv->kve_protection);
                                found = 1;
                            }
                        }
                    }
                }
            }
            ptr += (size_t)kv->kve_structsize;
        }
    }
    free(buf);
    return found;
}

int viu_vma_find_prx_cave(uint32_t pid, size_t need_bytes, uint64_t *out_cave_va) {
    return viu_vma_find_exec_cave_ex(pid, need_bytes, NULL, 0u, out_cave_va);
}

int viu_vma_find_eboot_cave(uint32_t pid, uint64_t base, size_t need_bytes, uint64_t *out_cave_va) {
    int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_VMMAP, (int)pid };
    size_t sz = 0;
    uint8_t *buf, *ptr;
    int found = 0;

    if (!out_cave_va || !base || need_bytes == 0u || need_bytes > 0x3800u)
        return 0;
    if (sysctl(mib, 4, NULL, &sz, NULL, 0) != 0 || sz == 0u)
        return 0;
    sz += sz / 4u + 4096u;
    buf = (uint8_t *)malloc(sz);
    if (!buf || sysctl(mib, 4, buf, &sz, NULL, 0) != 0) {
        free(buf);
        return 0;
    }
    for (ptr = buf; !found && ptr + offsetof(struct kinfo_vmentry, kve_path) <= buf + sz;) {
        struct kinfo_vmentry *kv = (struct kinfo_vmentry *)ptr;
        if (kv->kve_structsize <= 0 || ptr + (size_t)kv->kve_structsize > buf + sz)
            break;
        if ((kv->kve_protection & KVME_PROT_EXEC) &&
            kv->kve_start >= base && kv->kve_start < base + 0x20000000ull &&
            (kv->kve_end - kv->kve_start) >= 0x10000ull) {
            uint64_t upper = kv->kve_end;
            uint64_t scan_va = kv->kve_end - 0x4000u;
            size_t u;
            for (u = 0; u < g_resv_count; u++) {
                if (g_resv_caves[u].pid == pid &&
                    g_resv_caves[u].end > scan_va && g_resv_caves[u].start < upper)
                    upper = g_resv_caves[u].start;
            }
            if (upper > scan_va + need_bytes + 64u) {
                uint8_t tail[0x4000];
                size_t read_sz = (size_t)(upper - scan_va);
                if (read_sz > sizeof(tail)) read_sz = sizeof(tail);
                if (viu_mem_read(pid, scan_va, tail, read_sz) == 0) {
                    size_t k = 0;
                    size_t free_tail = count_tail_free(tail, read_sz, &k);
                    if (free_tail >= need_bytes + 64u) {
                        uint64_t cave = (upper - need_bytes) & ~0xffull;
                        if (cave >= scan_va + k + 32u) {
                            *out_cave_va = cave;
                            if (g_resv_count < (sizeof(g_resv_caves) / sizeof(g_resv_caves[0]))) {
                                g_resv_caves[g_resv_count].pid   = pid;
                                g_resv_caves[g_resv_count].start = cave;
                                g_resv_caves[g_resv_count].end   = upper;
                                g_resv_count++;
                            }
                            viu_log("OK", "proc: selected eboot cave @ 0x%llx (%zu B, tail=%zu B)",
                                    (unsigned long long)cave, need_bytes, free_tail);
                            found = 1;
                        }
                    }
                }
            }
        }
        ptr += (size_t)kv->kve_structsize;
    }
    free(buf);
    return found;
}

void viu_vma_dump_exec(uint32_t pid) {
    int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_VMMAP, (int)pid };
    size_t sz = 0;
    uint8_t *buf, *ptr;

    if (sysctl(mib, 4, NULL, &sz, NULL, 0) != 0 || sz == 0u)
        return;
    sz += sz / 4u + 4096u;
    buf = (uint8_t *)malloc(sz);
    if (!buf || sysctl(mib, 4, buf, &sz, NULL, 0) != 0) {
        free(buf);
        return;
    }
    for (ptr = buf; ptr + offsetof(struct kinfo_vmentry, kve_path) <= buf + sz;) {
        struct kinfo_vmentry *kv = (struct kinfo_vmentry *)ptr;
        if (kv->kve_structsize <= 0 || ptr + (size_t)kv->kve_structsize > buf + sz)
            break;
        if (kv->kve_protection & KVME_PROT_EXEC) {
            uint64_t vlen = (kv->kve_end > kv->kve_start) ? (kv->kve_end - kv->kve_start) : 0ull;
            size_t free_tail = 0;
            if (kv->kve_start < 0x800000000ull && vlen >= 0x4000ull) {
                uint8_t tail[0x4000];
                if (viu_mem_read(pid, kv->kve_end - sizeof(tail), tail, sizeof(tail)) == 0)
                    free_tail = count_tail_free(tail, sizeof(tail), NULL);
            }
            viu_log("INFO", "vmmap: RX 0x%llx..0x%llx (%llu KB, prot=0x%x, tail=%zu B)",
                    (unsigned long long)kv->kve_start, (unsigned long long)kv->kve_end,
                    (unsigned long long)(vlen >> 10), (unsigned)kv->kve_protection, free_tail);
        }
        ptr += (size_t)kv->kve_structsize;
    }
    free(buf);
}

uint64_t viu_sym_resolve_held(uint32_t pid, long long start_us,
                              const char *const *libs, const char *name, const char *nid) {
    size_t i;
    for (i = 0; libs && libs[i]; i++) {
        uint32_t handle = 0;
        intptr_t sym = 0;
        if (!viu_proc_verify_allproc(pid, start_us))
            return 0;
        if (kernel_dynlib_handle((pid_t)pid, libs[i], &handle) != 0 || handle == 0u)
            continue;
        if (name)
            sym = kernel_dynlib_dlsym((pid_t)pid, handle, name);
        if (!sym && nid)
            sym = kernel_dynlib_resolve((pid_t)pid, handle, nid);
        if (sym)
            return (uint64_t)sym;
    }
    return 0;
}

int viu_mprotect_rwx_held(uint32_t pid, long long start_us, uint64_t addr, size_t len) {
    struct viu_vma vma;
    int prot = 0;

    if (!viu_proc_verify_allproc(pid, start_us))
        return -1;
    if (!viu_vma_find(pid, addr, len, &vma))
        return -2;
    if ((vma.prot & (KVME_PROT_READ | KVME_PROT_WRITE)) != (KVME_PROT_READ | KVME_PROT_WRITE) ||
        (vma.prot & KVME_PROT_EXEC))
        return -3;
    prot = kernel_get_vmem_protection((pid_t)pid, (intptr_t)addr, len);
    if (prot != 0x03)
        return -4;
    if (kernel_mprotect((pid_t)pid, (intptr_t)addr, len, PROT_READ | PROT_WRITE | PROT_EXEC) != 0)
        return -5;
    prot = kernel_get_vmem_protection((pid_t)pid, (intptr_t)addr, len);
    if (prot != 0x07)
        return -6;
    return 0;
}
#else
int viu_proc_find_gtavi(struct viu_proc_info *out) { (void)out; return 0; }
int viu_proc_alive(uint32_t pid, long long start_us) { (void)pid; (void)start_us; return 0; }
int viu_proc_verify_allproc(uint32_t pid, long long start_us) { (void)pid; (void)start_us; return 0; }
int viu_proc_hold(uint32_t pid, long long start_us) { (void)pid; (void)start_us; return 0; }
void viu_proc_resume(uint32_t pid) { (void)pid; }
int viu_mem_read(uint32_t pid, uint64_t va, void *dst, size_t len) { (void)pid; (void)va; (void)dst; (void)len; return -1; }
int viu_mem_write_rw(uint32_t pid, uint64_t va, const void *src, size_t len) { (void)pid; (void)va; (void)src; (void)len; return -1; }
int viu_mem_write_code(uint32_t pid, uint64_t va, const void *src, size_t len) { (void)pid; (void)va; (void)src; (void)len; return -1; }
int viu_vma_find(uint32_t pid, uint64_t va, size_t len, struct viu_vma *out) { (void)pid; (void)va; (void)len; (void)out; return 0; }
void viu_vma_reset_caves(void) {}
int viu_vma_find_prx_cave(uint32_t pid, size_t need_bytes, uint64_t *out_cave_va) { (void)pid; (void)need_bytes; (void)out_cave_va; return 0; }
int viu_vma_find_exec_cave_ex(uint32_t pid, size_t need_bytes, const struct viu_cave_span *used, size_t used_count, uint64_t *out_cave_va) {
    (void)pid; (void)need_bytes; (void)used; (void)used_count; (void)out_cave_va; return 0;
}
int viu_vma_find_eboot_cave(uint32_t pid, uint64_t base, size_t need_bytes, uint64_t *out_cave_va) {
    (void)pid; (void)base; (void)need_bytes; (void)out_cave_va; return 0;
}
void viu_vma_dump_exec(uint32_t pid) { (void)pid; }
uint64_t viu_sym_resolve_held(uint32_t pid, long long start_us, const char *const *libs, const char *name, const char *nid) { (void)pid; (void)start_us; (void)libs; (void)name; (void)nid; return 0; }
int viu_mprotect_rwx_held(uint32_t pid, long long start_us, uint64_t addr, size_t len) { (void)pid; (void)start_us; (void)addr; (void)len; return -1; }
#endif

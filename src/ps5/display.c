/* display.c -- Console model, firmware, thermal & HDMI VRR queries. */
#include "display.h"

#include <stdio.h>
#include <string.h>

#ifndef HOST_TEST
#include <dlfcn.h>
#include <sys/sysctl.h>
#include <ps5/kernel.h>

typedef int (*fn_cpu_temp_t)(int *);
typedef int (*fn_soc_temp_t)(int, int *);
typedef int (*fn_hw_model_t)(char *);
typedef int (*fn_regmgr_int_t)(uint32_t, int *);

static fn_cpu_temp_t  g_cpu_temp;
static fn_soc_temp_t  g_soc_temp;
static fn_hw_model_t  g_hw_model;
static fn_regmgr_int_t g_regmgr_int;
static int g_syms_loaded = 0;

static void load_sys_syms(void) {
    if (g_syms_loaded)
        return;
    g_syms_loaded = 1;
    void *lk = dlopen("libkernel.sprx", RTLD_LAZY);
    if (!lk) lk = dlopen("libkernel_sys.sprx", RTLD_LAZY);
    if (lk) {
        g_cpu_temp = (fn_cpu_temp_t)dlsym(lk, "sceKernelGetCpuTemperature");
        g_soc_temp = (fn_soc_temp_t)dlsym(lk, "sceKernelGetSocSensorTemperature");
        g_hw_model = (fn_hw_model_t)dlsym(lk, "sceKernelGetHwModelName");
    }
    void *rm = dlopen("libSceRegMgr.sprx", RTLD_LAZY);
    if (rm)
        g_regmgr_int = (fn_regmgr_int_t)dlsym(rm, "sceRegMgrGetInt");
}
#endif

void viu_sys_probe(struct viu_sys_info *info) {
    memset(info, 0, sizeof(*info));
    info->vrr_on = -1;
    snprintf(info->fw_str, sizeof(info->fw_str), "0.00");
    snprintf(info->model, sizeof(info->model), "PS5");

#ifndef HOST_TEST
    load_sys_syms();
    info->fw_ver = kernel_get_fw_version();
    snprintf(info->fw_str, sizeof(info->fw_str), "%x.%02x",
             info->fw_ver >> 24, (info->fw_ver >> 16) & 0xffu);

    if (g_hw_model && g_hw_model(info->model) == 0 && strncmp(info->model, "CFI-7", 5) == 0)
        info->is_pro = 1;

    if (!info->is_pro) {
        uint64_t physmem = 0;
        size_t sz = sizeof(physmem);
        if (sysctlbyname("hw.physmem", &physmem, &sz, NULL, 0) == 0 && physmem > 17716740096ull)
            info->is_pro = 1;
    }

    if (g_regmgr_int) {
        int vrr_val = 0;
        if (g_regmgr_int(0x0a290000u, &vrr_val) == 0)
            info->vrr_on = (vrr_val == 2) ? 1 : 0;
    }

    viu_sys_refresh_temps(info);
#endif
}

void viu_sys_refresh_temps(struct viu_sys_info *info) {
    if (!info)
        return;
#ifndef HOST_TEST
    load_sys_syms();
    int c = 0, s = 0;
    if (g_cpu_temp && g_cpu_temp(&c) == 0 && c > 0 && c < 130)
        info->cpu_temp_c = c;
    if (g_soc_temp && g_soc_temp(0, &s) == 0 && s > 0 && s < 130)
        info->soc_temp_c = s;
#endif
}

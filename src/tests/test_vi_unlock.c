/* test_vi_unlock.c -- Host ASan/UBSan test suite for VI-unlock (FSR 3.1). */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "config/config.h"
#include "fsr3/fsr3_host.h"
#include "fsr3/abi/common/ng_launch.h"
#include "fsr3/abi/common/ng_inject.h"
#include "fsr3/abi/common/ng_apply.h"
#include "fsr3/abi/common/ng_pad.h"
#include "game/menu_host.h"
#include "game/targets.h"

static void test_config_and_fsr3_mapping(void) {
    struct viu_config cfg;
    struct ng_cfg ng;
    char json[640];

    viu_config_defaults(&cfg);
    assert(cfg.fsr3_enabled == 1u);
    assert(cfg.fsr3_generator == VIU_GEN_FSR3);
    assert(cfg.fsr3_mode == VIU_MODE_30_TO_60);
    assert(cfg.fsr3_anti_ghost == 1u);
    assert(cfg.fsr3_ui_masks == 1u);

    viu_fsr3_fill_cfg(&ng, &cfg);
    assert(ng.enabled == 1);
    assert(ng.generator == 1); /* default FSR 3.1 */
    assert(ng.pan_fix == 74 && ng.same_place == 1 && ng.hold_fix == 11 && ng.snap_once == 1);
    assert(ng.web == 0 && ng.game_menu == 0 && ng.report == 0);

    assert(viu_config_set_kv(&cfg, "fsr3_generator", "0") == 0);
    assert(cfg.fsr3_generator == VIU_GEN_MOTION);
    viu_fsr3_fill_cfg(&ng, &cfg);
    assert(ng.generator == 0); /* MOTION */

    assert(viu_config_set_kv(&cfg, "generator", "1") == 0);
    assert(cfg.fsr3_generator == VIU_GEN_FSR3);
    assert(viu_config_set_kv(&cfg, "fsr3_generator", "2") == 0);
    assert(cfg.fsr3_generator == VIU_GEN_LSFG4);
    viu_fsr3_fill_cfg(&ng, &cfg);
    assert(ng.generator == 2); /* LSFG 4 */
    assert(strcmp(viu_generator_name(cfg.fsr3_generator), "LSFG 4") == 0);
    assert(viu_config_set_kv(&cfg, "fsr3_generator", "9") == 0);
    assert(cfg.fsr3_generator == VIU_GEN_FSR3);
    assert(viu_config_set_kv(&cfg, "fsr3_generator", "0") == 0);

    assert(viu_config_set_kv(&cfg, "fsr3_anti_ghost", "2") == 0);
    assert(viu_config_set_kv(&cfg, "fsr3_mode", "1") == 0);
    assert(viu_config_set_kv(&cfg, "fsr3_sharpen", "68") == 0);
    assert(viu_config_set_kv(&cfg, "bad_key", "1") != 0);
    viu_fsr3_fill_cfg(&ng, &cfg);
    assert(ng.generator == 0);
    assert(ng.mode == 1 && ng.sharpen == 68);
    assert(ng.pan_fix == 75 && ng.hold_fix == 27 && ng.scope_cut == 25);

    assert(viu_config_to_json(&cfg, json, sizeof(json)) > 0);
    assert(strstr(json, "\"fsr3_enabled\":1") != NULL);
    assert(strstr(json, "\"fsr3_generator\":0") != NULL);
    assert(strstr(json, "\"fsr3_anti_ghost\":2") != NULL);
}

static void test_targets_and_bundle(void) {
    size_t i;
    uint8_t bundle[VIU_BUNDLE_SIZE];
    uint8_t rstub[32], fstub[32], astub[32], pstub[32];
    uint64_t shared = 0x000000004937b000ull, v = 0;

    assert(viu_target_count() >= 2u);
    for (i = 0; i < viu_target_count(); i++) {
        const struct viu_game_target *t = viu_target_by_index(i);
        assert(t != NULL);
        assert((t->shared_page_rva & 0xfffu) == 0u);
        assert(t->shared_page_rva + 0x1000u <= t->image_end_rva);
        assert(t->flip_got_rva >= t->got_lo_rva && t->flip_got_rva < t->got_hi_rva);
        assert(t->reg_bufs2_got_rva >= t->got_lo_rva && t->reg_bufs2_got_rva < t->got_hi_rva);
        assert(t->pad_got_rva >= t->got_lo_rva && t->pad_got_rva < t->got_hi_rva);
        assert(t->acquire_slot_rva != 0u && t->acquire_routine_rva != 0u && t->gfx_invoke_rva != 0u);
    }
    viu_menu_reset();
    assert(viu_menu_is_armed() == 0);

    memset(rstub, 0x90, sizeof(rstub));
    memset(fstub, 0x90, sizeof(fstub));
    memset(astub, 0x90, sizeof(astub));
    memset(pstub, 0x90, sizeof(pstub));
    v = NG_REGSTUB_PLACEHOLDER;   memcpy(rstub + 8, &v, 8u);
    v = NG_STUB_PLACEHOLDER;      memcpy(fstub + 8, &v, 8u);
    v = NG_APPLYSTUB_PLACEHOLDER; memcpy(astub + 8, &v, 8u);
    v = NG_PADSTUB_PLACEHOLDER;   memcpy(pstub + 8, &v, 8u);

    assert(viu_fsr3_build_bundle(bundle, shared, rstub, sizeof(rstub),
                                 fstub, sizeof(fstub), astub, sizeof(astub),
                                 pstub, sizeof(pstub)) == 1);
    memcpy(&v, bundle + VIU_OFF_REGSTUB + 8, 8u);   assert(v == shared + NG_LAUNCH_OFFSET);
    memcpy(&v, bundle + VIU_OFF_STUB + 8, 8u);      assert(v == shared);
    memcpy(&v, bundle + VIU_OFF_APPLYSTUB + 8, 8u); assert(v == shared + NG_APPLY_OFFSET);
    memcpy(&v, bundle + VIU_OFF_PADSTUB + 8, 8u);   assert(v == shared + NG_PAD_OFFSET);

    assert(viu_fsr3_region_ok(0x20d080000ull, 0xa0000ull, 0xa0000ull, 0x20000ull,
                              0x02000000ull, 0x10000000ull, shared, shared + 0x1000ull) == 1);
    assert(viu_fsr3_region_ok(0x20d081000ull, 0xa0000ull, 0xa0000ull, 0x20000ull,
                              0x02000000ull, 0x10000000ull, shared, shared + 0x1000ull) == 0);
}

int main(void) {
    test_config_and_fsr3_mapping();
    test_targets_and_bundle();
    printf("VI-unlock host tests: ALL PASSED\n");
    return 0;
}

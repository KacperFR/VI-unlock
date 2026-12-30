/* menu_core.ld -- Flat PIE layout linked at 0 for in-game GFx menu blob. */
ENTRY(viu_menu_render_trampoline)
EXTERN(viu_menu_pad_trampoline viu_menu_render_trampoline viu_gtab_text_lookup viu_gtab_tab_list viu_gtab_tab_rows viu_menu_hdr)

SECTIONS {
    . = 0;

    .text : { *(.text .text.*) }
    viu_code_end = .;

    . = ALIGN(0x4000);
    .rodata : { *(.rodata .rodata.*) }
    .data.rel.ro : { *(.data.rel.ro .data.rel.ro.*) }
    .data : { *(.data .data.*) }

    . = ALIGN(8);
    viu_relr_start = .;
    .relr.dyn : { *(.relr.dyn) }
    viu_relr_end = .;

    .bss (NOLOAD) : { *(.bss .bss.* COMMON) }
    viu_image_end = .;

    .rela.dyn : { *(.rela.*) }
    ASSERT(SIZEOF(.rela.dyn) == 0, "menu_core has non-relr relocations")

    /DISCARD/ : { *(.eh_frame*) *(.comment) *(.note*) }
}

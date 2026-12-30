/* menu_entry.S -- Freestanding x86_64 trampolines for in-game pad and GFx render hooks. */
.text
.globl viu_menu_pad_trampoline
.globl viu_menu_render_trampoline

.extern viu_menu_hdr
.extern viu_menu_pad_hook
.extern viu_menu_render_hook

/* int viu_menu_pad_trampoline(int32_t handle, ScePadData *pData) */
viu_menu_pad_trampoline:
    push %rbx
    push %r12
    push %r13
    mov %rsi, %rbx
    movq viu_menu_hdr+16(%rip), %rax
    call *%rax
    mov %eax, %r13d
    test %eax, %eax
    jnz 1f
    mov (%rbx), %edi
    call viu_menu_pad_hook
    not %eax
    and %eax, (%rbx)
1:
    mov %r13d, %eax
    pop %r13
    pop %r12
    pop %rbx
    ret

/* void *viu_menu_render_trampoline(void *holder) */
viu_menu_render_trampoline:
    push %rbx
    push %r12
    sub $8, %rsp
    mov %rdi, %rbx
    movq viu_menu_hdr+8(%rip), %rax
    call *%rax
    mov %rax, %r12
    mov %rbx, %rdi
    call viu_menu_render_hook
    mov %r12, %rax
    add $8, %rsp
    pop %r12
    pop %rbx
    ret

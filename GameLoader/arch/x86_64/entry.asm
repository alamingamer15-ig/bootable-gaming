BITS 32

section .multiboot2 align=8
align 8
multiboot2_header:
    dd 0xE85250D6
    dd 0
    dd multiboot2_header_end - multiboot2_header
    dd -(0xE85250D6 + (multiboot2_header_end - multiboot2_header))
    dw 0
    dw 0
    dd 8
multiboot2_header_end:

section .text.boot
global _start32
extern kernel_main

_start32:
    cli
    mov [mb_magic], eax
    mov [mb_info], ebx
    mov esp, boot_stack_top

    ; Confirm CPUID is available.
    pushfd
    pop eax
    mov ecx, eax
    xor eax, 1 << 21
    push eax
    popfd
    pushfd
    pop eax
    xor eax, ecx
    test eax, 1 << 21
    jz boot_failure

    ; Confirm extended CPUID reports long-mode support.
    mov eax, 0x80000000
    cpuid
    cmp eax, 0x80000001
    jb boot_failure
    mov eax, 0x80000001
    cpuid
    test edx, 1 << 29
    jz boot_failure

    ; Identity-map the first GiB using 2 MiB pages.
    xor ecx, ecx
.map_page:
    mov eax, ecx
    shl eax, 21
    or eax, 0x83
    mov [page_directory + ecx * 8], eax
    mov dword [page_directory + ecx * 8 + 4], 0
    inc ecx
    cmp ecx, 512
    jne .map_page

    mov eax, page_directory
    or eax, 3
    mov [page_directory_pointer], eax
    mov dword [page_directory_pointer + 4], 0

    mov eax, page_directory_pointer
    or eax, 3
    mov [pml4_table], eax
    mov dword [pml4_table + 4], 0

    ; Enable PAE, load our page tables, then enable long mode.
    mov eax, cr4
    or eax, 1 << 5
    mov cr4, eax

    mov eax, pml4_table
    mov cr3, eax

    mov ecx, 0xC0000080
    rdmsr
    or eax, 1 << 8
    wrmsr

    lgdt [gdt64.pointer]
    mov eax, cr0
    or eax, 1 << 31
    mov cr0, eax
    jmp 0x08:long_mode_start

boot_failure:
    cli
.halt32:
    hlt
    jmp .halt32

section .text
BITS 64
long_mode_start:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov ss, ax
    xor ax, ax
    mov fs, ax
    mov gs, ax

    mov rsp, boot_stack_top
    and rsp, -16
    xor rbp, rbp

    mov edi, [rel mb_magic]
    mov esi, [rel mb_info]
    call kernel_main

.halt64:
    cli
    hlt
    jmp .halt64

section .rodata
align 8
gdt64:
    dq 0
    dq 0x00AF9A000000FFFF
    dq 0x00CF92000000FFFF
.pointer:
    dw $ - gdt64 - 1
    dd gdt64

section .bss
align 8
mb_magic: resd 1
mb_info:  resd 1

align 4096
pml4_table:               resq 512
page_directory_pointer:   resq 512
page_directory:           resq 512

align 16
boot_stack:     resb 16384
boot_stack_top:

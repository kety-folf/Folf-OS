; The last step of the loader: put the kernel in its place and start it the way GRUB
; does, in 32-bit mode without paging. loader.c copies this to a page below 4 GB, because
; the kernel may have to go where the loader is now.
;
; rdi = the address of this copy
; rsi = a list of parts to copy: from, to, size, size in memory. 32 bits each, and the
;       last has 0 for its size in memory
; rdx = the information for the kernel
; rcx = where the kernel starts
global enter_kernel
global enter_kernel_end

MAGIC equ 0x36d76289 ; says that the information is there

APIC_BASE_REGISTER equ 0x1B
APIC_IS_ON equ 1 << 11
APIC_IS_NEW_KIND equ 1 << 10
APIC equ 0xFEE00000

section .text
bits 64
enter_kernel:
    cli
    cld
    mov ebx, edx
    mov ebp, ecx
    lea esp, [edi + 4096] ; the rest of this page is the stack

    lea rax, [rel gdt]
    mov [rel gdt_pointer + 2], rax
    lgdt [rel gdt_pointer]
    push 8
    lea rax, [rel .in_32_bits]
    push rax
    retfq

bits 32
.in_32_bits:
    mov ax, 16
    mov ds, ax
    mov es, ax
    mov ss, ax

    ; paging off, and then everything that needs it
    mov eax, cr0
    and eax, 0x7FFFFFFF
    mov cr0, eax
    mov ecx, 0xC0000080
    rdmsr
    and eax, ~(1 << 8)
    wrmsr
    xor eax, eax
    mov cr4, eax
    mov cr3, eax

    call .prepare_apic

.next_part:
    mov ecx, [esi + 12]
    jecxz .done
    mov edi, [esi + 4]
    mov ecx, [esi + 8]
    push esi
    mov esi, [esi]
    rep movsb
    pop esi
    mov ecx, [esi + 12]
    sub ecx, [esi + 8]
    xor eax, eax
    rep stosb
    add esi, 16
    jmp .next_part

.done:
    mov eax, MAGIC
    jmp ebp

; The interrupt controller must be like after a BIOS: with the old one connected to it,
; and without the timer of UEFI.
.prepare_apic:
    mov ecx, APIC_BASE_REGISTER
    rdmsr
    test eax, APIC_IS_ON
    jz .prepared
    test eax, APIC_IS_NEW_KIND
    jz .old_kind
    and eax, ~(APIC_IS_ON | APIC_IS_NEW_KIND) ; this needs two steps
    wrmsr
    or eax, APIC_IS_ON
    wrmsr
.old_kind:
    and eax, 0xFFFFF000
    cmp eax, APIC
    jne .prepared
    mov dword [APIC + 0x320], 1 << 16 ; the timer: off
    mov dword [APIC + 0xF0], 0x1FF ; on
    mov dword [APIC + 0x80], 0 ; every interrupt is important enough
    mov dword [APIC + 0x350], 0x700 ; the old controller
    mov dword [APIC + 0x360], 0x400
    mov dword [APIC + 0xB0], 0
.prepared:
    ret

align 8
gdt:
    dq 0
    dq 0x00CF9A000000FFFF ; code, 32-bit, all 4 GB
    dq 0x00CF92000000FFFF ; data
gdt_pointer:
    dw 23
    dq 0
enter_kernel_end:

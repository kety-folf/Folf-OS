global long_mode_start
extern kernel_main

section .text
bits 64
long_mode_start:
    ; load null into all data segment registers
    mov ax, 0
    mov ss, ax
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax

    xor ebp, ebp ; marks the end of the list of calls for crash.c
    mov edi, edi ; clear the top half of rdi, the first argument
	call kernel_main
    hlt
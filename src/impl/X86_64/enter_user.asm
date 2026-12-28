global user_enter

USER_DATA equ 0x20 | 3 ; see gdt.c
USER_CODE equ 0x28 | 3
INTERRUPTS_ON equ 0x202

section .text
bits 64

; void user_enter(uint64_t start, uint64_t stack, uint64_t argc, uint64_t argv)
; Start a program. This never returns: the program ends in program.c.
user_enter:
	push USER_DATA
	push rsi
	push INTERRUPTS_ON
	push USER_CODE
	push rdi

	mov rdi, rdx
	mov rsi, rcx

	; don't show the program anything from the kernel
	xor eax, eax
	xor ebx, ebx
	xor ecx, ecx
	xor edx, edx
	xor ebp, ebp
	xor r8d, r8d
	xor r9d, r9d
	xor r10d, r10d
	xor r11d, r11d
	xor r12d, r12d
	xor r13d, r13d
	xor r14d, r14d
	xor r15d, r15d
	iretq

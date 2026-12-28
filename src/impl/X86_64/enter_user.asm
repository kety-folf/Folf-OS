global user_enter
global user_leave
extern task_state

USER_DATA equ 0x20 | 3 ; see gdt.c
USER_CODE equ 0x28 | 3
INTERRUPTS_ON equ 0x202

section .text
bits 64

; int user_enter(uint64_t start, uint64_t stack, uint64_t argc, uint64_t argv)
; Runs a program until something calls user_leave, and returns its value.
user_enter:
	push rbx
	push rbp
	push r12
	push r13
	push r14
	push r15
	mov [kernel_stack], rsp
	mov [task_state + 4], rsp ; where the CPU goes when the program is interrupted

	push USER_DATA
	push rsi
	push INTERRUPTS_ON
	push USER_CODE
	push rdi

	mov rdi, rdx
	mov rsi, rcx

	; the last program may have changed the floating point settings
	fninit
	ldmxcsr [float_settings]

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

; void user_leave(int value)
; Forgets the program, and returns from user_enter instead.
user_leave:
	mov rsp, [kernel_stack]
	mov eax, edi
	pop r15
	pop r14
	pop r13
	pop r12
	pop rbp
	pop rbx
	sti
	ret

section .rodata
align 4
float_settings:
	dd 0x1F80 ; the normal ones

section .bss
kernel_stack:
	resq 1

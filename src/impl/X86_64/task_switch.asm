global task_switch
extern floats_use_avx ; see floats.c

ALL_PARTS equ 7

section .text
bits 64

; void task_switch(uint64_t* old_stack, uint64_t new_stack,
;                  uint8_t* old_floats, const uint8_t* new_floats)
; Continue where another task called this. Returns when something switches back.
task_switch:
	push rbx
	push rbp
	push r12
	push r13
	push r14
	push r15
	cmp byte [floats_use_avx], 0
	je .without_avx
	mov r8, rdx
	mov eax, ALL_PARTS
	xor edx, edx
	xsave [r8]
	xrstor [rcx]
	jmp .stacks
.without_avx:
	fxsave [rdx]
	fxrstor [rcx]
.stacks:
	mov [rdi], rsp
	mov rsp, rsi
	pop r15
	pop r14
	pop r13
	pop r12
	pop rbp
	pop rbx
	ret

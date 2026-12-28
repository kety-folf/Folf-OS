global task_switch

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
	fxsave [rdx]
	fxrstor [rcx]
	mov [rdi], rsp
	mov rsp, rsi
	pop r15
	pop r14
	pop r13
	pop r12
	pop rbp
	pop rbx
	ret

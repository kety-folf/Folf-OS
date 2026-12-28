global exception_table
global system_call_entry
extern crash_from_exception
extern system_call

section .text
bits 64

; The CPU adds an error code for some exceptions. For the others, add a 0 so
; that the stack always looks the same.
%macro exception 1
exception_%1:
%if %1 != 8 && !(%1 >= 10 && %1 <= 14) && %1 != 17 && %1 != 21 && %1 != 29 && %1 != 30
	push 0
%endif
	push %1
	jmp save_and_crash
%endmacro

%assign i 0
%rep 32
	exception i
%assign i i + 1
%endrep

; Save the registers in the order of struct CpuState in cpu_state.h.
%macro save_registers 0
	push r15
	push r14
	push r13
	push r12
	push r11
	push r10
	push r9
	push r8
	push rbp
	push rdi
	push rsi
	push rdx
	push rcx
	push rbx
	push rax
	mov rdi, rsp
	cld
%endmacro

save_and_crash:
	save_registers
	and rsp, -16
	call crash_from_exception ; never comes back

; Programs come here with "int 0x80".
system_call_entry:
	push 0
	push 0x80
	save_registers
	mov rbx, rsp
	and rsp, -16
	call system_call
	mov rsp, rbx

	pop rax ; the result, put there by system_call
	pop rbx
	pop rcx
	pop rdx
	pop rsi
	pop rdi
	pop rbp
	pop r8
	pop r9
	pop r10
	pop r11
	pop r12
	pop r13
	pop r14
	pop r15
	add rsp, 16 ; the two numbers from the start
	iretq

section .rodata
exception_table:
%assign i 0
%rep 32
	dq exception_%+i
%assign i i + 1
%endrep

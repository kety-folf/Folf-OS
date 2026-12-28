global exception_table
extern crash_from_exception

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

; Save the registers in the order of struct CrashState in crash.h.
save_and_crash:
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
	and rsp, -16
	call crash_from_exception ; never comes back

section .rodata
exception_table:
%assign i 0
%rep 32
	dq exception_%+i
%assign i i + 1
%endrep

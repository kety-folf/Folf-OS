global exception_table
global system_call_entry
global linux_call_entry
global timer_entry
global processor_timer_entry
global user_continue
extern crash_from_exception
extern system_call
extern linux_call
extern timer_tick
extern processor_timer_tick

USER_DATA equ 0x20 | 3 ; see gdt.c
USER_CODE equ 0x28 | 3
KERNEL_STACK equ 4 ; in struct TaskState in gdt.c
SAVED_STACK equ 20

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
	mov rbx, rsp
	and rsp, -16
	call crash_from_exception ; only comes back if the program can try again
	jmp back_to_program

; Programs come here with "int 0x80".
system_call_entry:
	push 0
	push 0x80
	save_registers
	mov rbx, rsp
	and rsp, -16
	call system_call
	jmp back_to_program

; Linux programs come here with "syscall". The CPU only puts the address to go back
; to in rcx and the flags in r11, and switches interrupts off. The stack is still
; the program's, so first find ours.
linux_call_entry:
	swapgs ; now gs is the task state of this processor
	mov [gs:SAVED_STACK], rsp
	mov rsp, [gs:KERNEL_STACK]

	; the same as the CPU does for "int"
	push USER_DATA
	push qword [gs:SAVED_STACK]
	swapgs
	push r11
	push USER_CODE
	push rcx

	push 0
	push 0x80
	save_registers
	mov rbx, rsp
	and rsp, -16
	call linux_call

	jmp back_to_program

; The timers need all registers too, because a signal can come at any time.
%macro timer 2
%1:
	push 0
	push 0
	save_registers
	mov rbx, rsp
	and rsp, -16
	call %2
	jmp back_to_program
%endmacro

	timer timer_entry, timer_tick
	timer processor_timer_entry, processor_timer_tick

; void user_continue(const struct CpuState* state)
user_continue:
	mov rbx, rdi

back_to_program:
	mov rsp, rbx
	pop rax ; the result, put there by the C function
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

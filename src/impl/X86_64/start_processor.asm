; New processors start in 16-bit mode, like the first one did when the computer
; was switched on. processors.c copies this to START, below 1 MB, where they can
; reach it.
global start_processor
global start_processor_end
global start_processor_table
global start_processor_stack
global start_processor_function

START equ 0x8000 ; the same as in processors.c
%define at(label) (START + label - start_processor)

section .rodata
align 16
start_processor:
bits 16
	cli
	cld
	xor ax, ax
	mov ds, ax
	lgdt [at(gdt_pointer)]

	; Straight to 64-bit mode, with the same steps as main.asm.
	mov eax, cr4
	or eax, 1 << 5 ; PAE
	mov cr4, eax
	mov eax, [at(start_processor_table)]
	mov cr3, eax
	mov ecx, 0xC0000080 ; EFER
	rdmsr
	or eax, 1 << 8 ; long mode
	wrmsr
	mov eax, cr0
	and eax, ~(1 << 29 | 1 << 30) ; the cache is off at first
	or eax, 1 << 31 | 1 ; paging and protected mode
	mov cr0, eax
	jmp dword 0x08:at(long_mode)

bits 64
long_mode:
	xor eax, eax
	mov ds, ax
	mov es, ax
	mov fs, ax
	mov gs, ax
	mov ss, ax
	mov rsp, [abs at(start_processor_stack)]
	mov rax, [abs at(start_processor_function)]
	xor ebp, ebp
	call rax ; never comes back

align 8
gdt:
	dq 0
	dq 1 << 43 | 1 << 44 | 1 << 47 | 1 << 53 ; code
gdt_pointer:
	dw $ - gdt - 1
	dd at(gdt)

; filled in for each processor
align 8
start_processor_table:
	dq 0
start_processor_stack:
	dq 0
start_processor_function:
	dq 0
start_processor_end:

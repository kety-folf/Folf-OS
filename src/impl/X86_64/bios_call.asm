; The BIOS only works in 16-bit mode, like when the computer was switched on.
; bios.c copies this to START, below 1 MB, and calls it there. It goes all the
; way back to 16-bit mode, asks the BIOS, and returns to 64-bit mode.
global bios_call
global bios_call_end
global bios_call_registers

START equ 0x8000 ; the same as in bios.c
STACK equ 0x9FF0
EFER equ 0xC0000080
%define at(label) (START + label - bios_call)

section .rodata
align 16
bios_call:
bits 64
	push rbx
	push rbp
	push r12
	push r13
	push r14
	push r15

	; remember everything that changes
	mov [abs at(old_stack)], rsp
	sgdt [abs at(old_gdt)]
	sidt [abs at(old_idt)]
	mov rax, cr0
	mov [abs at(old_cr0)], rax
	mov rax, cr3
	mov [abs at(old_cr3)], rax
	mov rax, cr4
	mov [abs at(old_cr4)], rax
	mov ecx, EFER
	rdmsr
	and eax, ~(1 << 10) ; the CPU sets this one itself
	mov [abs at(old_efer)], eax
	mov [abs at(old_efer) + 4], edx

	lgdt [abs at(gdt_pointer)]
	lidt [abs at(bios_idt)]
	push qword 0x18
	push qword at(mode_32)
	o64 retf

bits 32
mode_32:
	mov ax, 0x10
	mov ds, ax
	mov es, ax
	mov fs, ax
	mov gs, ax
	mov ss, ax

	; switch off paging, and then 64-bit mode
	mov eax, cr0
	and eax, ~(1 << 31)
	mov cr0, eax
	mov ecx, EFER
	rdmsr
	and eax, ~(1 << 8)
	wrmsr
	xor eax, eax
	mov cr4, eax
	jmp 0x20:at(mode_16)

bits 16
mode_16:
	mov ax, 0x28
	mov ds, ax
	mov es, ax
	mov fs, ax
	mov gs, ax
	mov ss, ax
	mov eax, cr0
	and eax, ~(1 << 16 | 1) ; write protection and protected mode
	mov cr0, eax
	jmp 0:at(real_mode)

real_mode:
	xor ax, ax
	mov ds, ax
	mov fs, ax
	mov gs, ax
	mov ss, ax
	mov sp, STACK
	mov es, ax
	mov eax, [at(bios_call_registers)]
	mov ebx, [at(bios_call_registers) + 4]
	mov ecx, [at(bios_call_registers) + 8]
	mov edx, [at(bios_call_registers) + 12]
	mov edi, [at(bios_call_registers) + 16]
	int 0x10
	cli
	cld
	mov [cs:at(bios_call_registers)], eax
	mov [cs:at(bios_call_registers) + 4], ebx
	mov [cs:at(bios_call_registers) + 8], ecx
	mov [cs:at(bios_call_registers) + 12], edx
	mov [cs:at(bios_call_registers) + 16], edi
	mov [cs:at(bios_call_registers) + 20], ebp
	mov [cs:at(bios_call_registers) + 24], es

	; and back, with the same steps as start_processor.asm
	xor ax, ax
	mov ds, ax
	o32 lgdt [at(gdt_pointer)]
	mov eax, [at(old_cr4)]
	mov cr4, eax
	mov eax, [at(old_cr3)]
	mov cr3, eax
	mov ecx, EFER
	mov eax, [at(old_efer)]
	mov edx, [at(old_efer) + 4]
	wrmsr
	mov eax, [at(old_cr0)]
	mov cr0, eax
	jmp dword 0x08:at(mode_64)

bits 64
mode_64:
	xor eax, eax
	mov ds, ax
	mov es, ax
	mov fs, ax
	mov gs, ax
	mov ss, ax
	lgdt [abs at(old_gdt)]
	lidt [abs at(old_idt)]
	mov rsp, [abs at(old_stack)]
	pop r15
	pop r14
	pop r13
	pop r12
	pop rbp
	pop rbx
	ret

align 8
gdt:
	dq 0
	dq 1 << 43 | 1 << 44 | 1 << 47 | 1 << 53 ; 0x08: 64-bit code, the same place as in main.asm
	dq 0x00CF92000000FFFF ; 0x10: 32-bit data
	dq 0x00CF9A000000FFFF ; 0x18: 32-bit code
	dq 0x00009A000000FFFF ; 0x20: 16-bit code
	dq 0x000092000000FFFF ; 0x28: 16-bit data
gdt_pointer:
	dw $ - gdt - 1
	dq at(gdt)
bios_idt:
	dw 0x3FF
	dq 0

align 8
old_stack: dq 0
old_cr0: dq 0
old_cr3: dq 0
old_cr4: dq 0
old_efer: dq 0
old_gdt: times 10 db 0
old_idt: times 10 db 0
align 8
bios_call_registers: times 7 dd 0
bios_call_end:

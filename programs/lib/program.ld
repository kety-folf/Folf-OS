ENTRY(_start)

/* USER_START in src/intf/user_memory.h */
SECTIONS
{
	. = 0x8000000000;

	.text : { *(.text .text.*) }

	. = ALIGN(4096);
	.rodata : { *(.rodata .rodata.*) }

	. = ALIGN(4096);
	.data : { *(.data .data.* .got .got.*) }
	.bss : { *(.bss .bss.* COMMON) }

	/DISCARD/ : { *(.eh_frame .comment .note .note.*) }
}

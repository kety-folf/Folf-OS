ENTRY(start)

SECTIONS
{
	. = 1M;
	kernel_start = .;

	.boot :
	{
		KEEP(*(.multiboot_header))
	}

	.text :
	{
		*(.text .text.*)
	}
	text_end = .;

	.rodata :
	{
		*(.rodata .rodata.*)
	}

	.eh_frame :
	{
		*(.eh_frame)
	}

	/* everything above is protected from being changed (see paging.c) */
	. = ALIGN(4096);
	read_only_end = .;

	.data :
	{
		*(.data .data.*)
	}

	.bss :
	{
		*(.bss .bss.* COMMON)
	}

	. = ALIGN(4096);
	kernel_end = .;
}

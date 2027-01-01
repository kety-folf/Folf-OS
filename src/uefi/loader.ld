/* Makes the file format that UEFI starts, which is the one of Windows programs: some
   headers, and then everything just as it is in memory. Nothing in it depends on the
   address, so there is nothing that UEFI has to change. */
ENTRY(loader_main)

PAGE = 4096;

SECTIONS
{
	. = 0;
	.headers :
	{
		SHORT(0x5A4D) /* MZ */
		. = 0x3C;
		LONG(0x40) /* where the next one is */

		LONG(0x4550) /* PE */
		SHORT(0x8664) /* x86-64 */
		SHORT(3) /* sections */
		LONG(0) LONG(0) LONG(0)
		SHORT(optional_end - optional_start)
		SHORT(0x0206) /* can be started, and has no debug information */

		optional_start = .;
		SHORT(0x20B) /* 64-bit */
		SHORT(0)
		LONG(text_end - text_start)
		LONG(data_end - data_start)
		LONG(image_end - data_end)
		LONG(loader_main)
		LONG(text_start)
		QUAD(0) /* any address is fine */
		LONG(PAGE) /* in memory */
		LONG(512) /* in the file */
		LONG(0) LONG(0) LONG(0) LONG(0)
		LONG(image_end)
		LONG(headers_end)
		LONG(0)
		SHORT(10) /* a program for UEFI */
		SHORT(0)
		QUAD(0) QUAD(0) QUAD(0) QUAD(0)
		LONG(0)
		LONG(6) /* of these: */
		QUAD(0) QUAD(0) QUAD(0) QUAD(0) QUAD(0)
		LONG(reloc_start) LONG(reloc_end - reloc_start)
		optional_end = .;

		/* name, size in memory, place in memory, size in the file, place in the file */
		BYTE(0x2E) BYTE(0x74) BYTE(0x65) BYTE(0x78) BYTE(0x74) BYTE(0) BYTE(0) BYTE(0) /* .text */
		LONG(text_end - text_start) LONG(text_start) LONG(text_end - text_start) LONG(text_start)
		LONG(0) LONG(0) LONG(0)
		LONG(0x60000020) /* run, read */

		BYTE(0x2E) BYTE(0x64) BYTE(0x61) BYTE(0x74) BYTE(0x61) BYTE(0) BYTE(0) BYTE(0) /* .data */
		LONG(image_end - data_start) LONG(data_start) LONG(data_end - data_start) LONG(data_start)
		LONG(0) LONG(0) LONG(0)
		LONG(0xC0000040) /* read, write */

		BYTE(0x2E) BYTE(0x72) BYTE(0x65) BYTE(0x6C) BYTE(0x6F) BYTE(0x63) BYTE(0) BYTE(0) /* .reloc */
		LONG(reloc_end - reloc_start) LONG(reloc_start) LONG(reloc_end - reloc_start) LONG(reloc_start)
		LONG(0) LONG(0) LONG(0)
		LONG(0x42000040) /* read, not needed later */
		headers_end = ALIGN(512);
	}

	.text ALIGN(PAGE) :
	{
		text_start = .;
		*(.text .text.*)
		*(.rodata .rodata.*)
		. = ALIGN(PAGE);
		text_end = .;
	}

	/* Old ones don't like it if this is missing, so here is an empty list. */
	.reloc ALIGN(PAGE) :
	{
		reloc_start = .;
		LONG(0) LONG(12) LONG(0)
		reloc_end = .;
		. = ALIGN(PAGE);
	}

	.data ALIGN(PAGE) :
	{
		data_start = .;
		*(.data .data.*)
		BYTE(0)
		. = ALIGN(512);
		data_end = .;
	}

	/* The last one is not in the file: it is only zeros. */
	.bss :
	{
		*(.bss .bss.* COMMON)
		. = ALIGN(PAGE);
		image_end = .;
	}

	.rela.dyn : { *(.rela .rela.*) }
	ASSERT(SIZEOF(.rela.dyn) == 0, "The loader must not depend on its address: no lists of texts or functions")

	/DISCARD/ : { *(.eh_frame .comment .note .note.* .dynamic .dynsym .dynstr .hash .gnu.hash .interp .got.plt) }
}

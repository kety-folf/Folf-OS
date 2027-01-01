; The programs for built_in.c. The Makefile builds them first.

global settings_start
global settings_end
global pictures_start
global pictures_end

section .rodata
bits 64

align 16
settings_start:
	incbin "build/programs/settings"
settings_end:

align 16
pictures_start:
	incbin "build/programs/pictures"
pictures_end:

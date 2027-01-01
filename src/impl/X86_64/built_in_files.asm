; The files for built_in.c. The Makefile builds the programs first.

global settings_start
global settings_end
global pictures_start
global pictures_end
global certificates_start
global certificates_end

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

certificates_start:
	incbin "src/data/certificates.pem"
certificates_end:

; The files for built_in.c. The Makefile builds the programs first.

global settings_start
global settings_end
global pictures_start
global pictures_end
global files_start
global files_end
global pcinfo_start
global pcinfo_end
global taskmanager_start
global taskmanager_end
global disks_start
global disks_end
global play_start
global play_end
global volume_start
global volume_end
global x11_start
global x11_end
global edit_start
global edit_end
global certificates_start
global certificates_end

section .rodata
bits 64

align 16
settings_start:
	incbin "build/programs/settings"
settings_end:

align 16
play_start:
	incbin "build/programs/play"
play_end:

align 16
volume_start:
	incbin "build/programs/volume"
volume_end:

align 16
x11_start:
	incbin "build/programs/x11"
x11_end:

align 16
edit_start:
	incbin "build/programs/edit"
edit_end:

align 16
pictures_start:
	incbin "build/programs/pictures"
pictures_end:

align 16
files_start:
	incbin "build/programs/files"
files_end:

align 16
pcinfo_start:
	incbin "build/programs/pcinfo"
pcinfo_end:

align 16
taskmanager_start:
	incbin "build/programs/taskmanager"
taskmanager_end:

align 16
disks_start:
	incbin "build/programs/disks"
disks_end:

certificates_start:
	incbin "src/data/certificates.pem"
certificates_end:

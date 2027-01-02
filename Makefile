# Use the cross-compiler if there is one, otherwise a normal Linux GCC
CC := $(shell command -v x86_64-elf-gcc || echo gcc -fno-pie -fno-stack-protector)
LD := $(shell command -v x86_64-elf-ld || echo ld)
AR := $(shell command -v x86_64-elf-ar || echo ar)
GRUB := /usr/lib/grub/i386-pc
ISO := src/targets/x86_64/iso

kernel_source_files := $(shell find src/impl/kernel -name *.c)
kernel_object_files := $(patsubst src/impl/kernel/%.c, build/kernel/%.o, $(kernel_source_files))

x86_64_c_source_files := $(shell find src/impl/x86_64 -name *.c)
x86_64_c_object_files := $(patsubst src/impl/x86_64/%.c, build/x86_64/%.o, $(x86_64_c_source_files))

x86_64_asm_source_files := $(shell find src/impl/x86_64 -name *.asm)
x86_64_asm_object_files := $(patsubst src/impl/x86_64/%.asm, build/x86_64/%.o, $(x86_64_asm_source_files))

x86_64_object_files := $(x86_64_c_object_files) $(x86_64_asm_object_files)

# Fast, but without what could surprise: a kernel uses the same memory in different ways, has
# something at address 0, and its stacks are small.
KERNEL_FLAGS := -O2 -fconserve-stack -fno-strict-aliasing -fwrapv -fno-delete-null-pointer-checks -fno-tree-loop-distribute-patterns

$(kernel_object_files): build/kernel/%.o : src/impl/kernel/%.c
	mkdir -p $(dir $@) && \
	$(CC) -c -I src/intf -ffreestanding $(KERNEL_FLAGS) -mno-red-zone -mgeneral-regs-only -fno-omit-frame-pointer $(patsubst build/kernel/%.o, src/impl/kernel/%.c, $@) -o $@

$(x86_64_c_object_files): build/x86_64/%.o : src/impl/x86_64/%.c
	mkdir -p $(dir $@) && \
	$(CC) -c -I src/intf -ffreestanding $(KERNEL_FLAGS) -mno-red-zone -mgeneral-regs-only -fno-omit-frame-pointer $(patsubst build/x86_64/%.o, src/impl/x86_64/%.c, $@) -o $@

$(x86_64_asm_object_files): build/x86_64/%.o : src/impl/x86_64/%.asm
	mkdir -p $(dir $@) && \
	nasm -f elf64 $(patsubst build/x86_64/%.o, src/impl/x86_64/%.asm, $@) -o $@

# Every .c file in programs becomes a program on the boot disc
program_files := $(patsubst programs/%.c, build/programs/%, $(wildcard programs/*.c))
PROGRAM_FLAGS := -I programs/lib -ffreestanding -fpie -fno-stack-protector -Os -Wall -Wextra

# Those in programs/packages are only for packages (see docs/packages.md)
package_files := $(patsubst programs/packages/%.c, build/programs/%, $(wildcard programs/packages/*.c))

# Those in programs/built_in are in the kernel file itself
built_in_files := $(patsubst programs/built_in/%.c, build/programs/%, $(wildcard programs/built_in/*.c))

program_library := $(wildcard programs/lib/*) $(wildcard programs/packages/*/*) $(wildcard programs/built_in/*/*)

# The bigger libraries are in an archive, so that only programs that use them
# contain them.
library_object_files := $(patsubst programs/lib/%.c, build/lib/%.o, $(wildcard programs/lib/*.c))

$(library_object_files): build/lib/%.o : programs/lib/%.c $(wildcard programs/lib/*.h)
	mkdir -p build/lib && \
	$(CC) -c $(PROGRAM_FLAGS) $< -o $@

# Programs can use the font, icons, hash and network addresses of the kernel
shared_object_files := build/lib/font.o build/lib/file_icons.o build/lib/sha256.o build/lib/net_address.o build/lib/firewall_text.o build/lib/swap_text.o

$(shared_object_files): build/lib/%.o : src/impl/kernel/%.c src/intf/file_icons.h src/intf/sha256.h src/intf/net_address.h src/intf/firewall_text.h src/intf/swap_text.h
	mkdir -p build/lib && \
	$(CC) -c -I src/intf $(PROGRAM_FLAGS) $< -o $@

build/lib/more.a: $(filter-out build/lib/folf.o, $(library_object_files)) $(shared_object_files)
	rm -f $@ && $(AR) rcs $@ $^

# A program can have more files in a folder with its name.
define build_program
	mkdir -p build/programs && \
	$(CC) $(if $(wildcard $(basename $<)/*.c),-r -nostdlib,-c) $(PROGRAM_FLAGS) $< $(wildcard $(basename $<)/*.c) -o $@.o && \
	$(LD) -s -z max-page-size=4096 -z noexecstack -T programs/lib/program.ld -o $@ $@.o build/lib/folf.o build/lib/more.a
endef

build/programs/%: programs/%.c $(program_library) build/lib/folf.o build/lib/more.a
	$(build_program)

build/programs/%: programs/packages/%.c $(program_library) build/lib/folf.o build/lib/more.a
	$(build_program)

build/programs/%: programs/built_in/%.c $(program_library) build/lib/folf.o build/lib/more.a
	$(build_program)

build/x86_64/built_in_files.o: $(built_in_files) src/data/certificates.pem

# The loader for computers with UEFI. It also uses some files of the kernel.
loader_source_files := $(wildcard src/uefi/*.c) $(patsubst %, src/impl/kernel/%.c, fat exfat names string boot_state screen_size_file)
loader_object_files := $(patsubst %.c, build/uefi/%.o, $(notdir $(loader_source_files)))
vpath %.c src/uefi src/impl/kernel

$(loader_object_files): build/uefi/%.o : %.c $(wildcard src/uefi/*.h)
	mkdir -p build/uefi && \
	$(CC) -c -I src/intf -ffreestanding -fpie -fvisibility=hidden -fno-stack-protector -fno-asynchronous-unwind-tables -ffunction-sections -mno-red-zone -mgeneral-regs-only -Os -Wall -Wextra $< -o $@

build/uefi/enter.o: src/uefi/enter.asm
	mkdir -p build/uefi && \
	nasm -f elf64 $< -o $@

build/uefi/loader.efi: $(loader_object_files) build/uefi/enter.o src/uefi/loader.ld
	$(LD) -pie --no-dynamic-linker -z noexecstack -z norelro --gc-sections --oformat binary -T src/uefi/loader.ld -o $@ $(loader_object_files) build/uefi/enter.o

# UEFI starts a file from a FAT file system, and that is also the only one that our loader
# can read. So everything it needs is in one, after the normal files of the disc. That also makes
# it a partition, for starting from a USB stick.
UEFI_IMAGE := build/uefi/disc.img
define make_uefi_image
	rm -f $(UEFI_IMAGE) && \
	mformat -C -i $(UEFI_IMAGE) -T 8192 -h 16 -s 32 -c 1 -v FOLF-OS :: && \
	mmd -i $(UEFI_IMAGE) ::/EFI ::/EFI/BOOT ::/boot ::/boot/install && \
	mcopy -i $(UEFI_IMAGE) build/uefi/loader.efi ::/EFI/BOOT/BOOTX64.EFI && \
	mcopy -i $(UEFI_IMAGE) $(ISO)/boot/kernel.bin ::/boot/ && \
	mcopy -i $(UEFI_IMAGE) $(ISO)/boot/install/boot.img $(ISO)/boot/install/core.img $(ISO)/boot/install/disk.cfg ::/boot/install/ && \
	mcopy -s -i $(UEFI_IMAGE) $(ISO)/boot/programs ::/boot/
endef

.PHONY: build-x86_64
build-x86_64: $(kernel_object_files) $(x86_64_object_files) $(program_files) $(package_files) build/uefi/loader.efi
	mkdir -p dist/x86_64 && \
	$(LD) -n -o dist/x86_64/kernel.bin -T src/targets/x86_64/linker.ld $(kernel_object_files) $(x86_64_object_files) && \
	cp dist/x86_64/kernel.bin $(ISO)/boot/kernel.bin && \
	rm -rf $(ISO)/boot/programs && \
	mkdir -p $(ISO)/boot/install $(ISO)/boot/programs && \
	cp $(program_files) $(ISO)/boot/programs/ && \
	cp $(GRUB)/boot.img $(ISO)/boot/install/boot.img && \
	grub-mkimage -O i386-pc -d $(GRUB) -p "(,msdos1)/boot/grub" -o $(ISO)/boot/install/core.img biosdisk part_msdos fat multiboot2 boot normal test loadenv && \
	tr -d '\r' < src/targets/x86_64/installed.cfg > $(ISO)/boot/install/disk.cfg && \
	cp build/uefi/loader.efi $(ISO)/boot/install/loader.efi && \
	$(make_uefi_image) && \
	grub-mkrescue -d $(GRUB) -o dist/x86_64/kernel.iso $(ISO) -eltorito-alt-boot -append_partition 2 0xEF $(UEFI_IMAGE) -e --interval:appended_partition_2:all:: -no-emul-boot

# Test the file system, network and memory code on this computer, without booting
TEST_CC := gcc -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover -I src/intf

# ext4, NTFS and Btrfs
other_file_systems := $(patsubst %, src/impl/kernel/%.c, other_files file_buffers ext4 ext4_blocks ext4_journal ext4_space ext4_map ext4_names ext4_write ntfs btrfs btrfs_format btrfs_tree btrfs_space btrfs_write unpack unpack_zlib unpack_zstd file_date date)

.PHONY: test
test:
	mkdir -p build/tests && \
	$(TEST_CC) -O1 tests/drive_check_test.c src/impl/kernel/drive_check.c src/impl/kernel/fat.c src/impl/kernel/exfat.c src/impl/kernel/names.c -o build/tests/drive_check_test && \
	$(TEST_CC) -O1 tests/exfat_test.c src/impl/kernel/fat.c src/impl/kernel/exfat.c src/impl/kernel/names.c -o build/tests/exfat_test && \
	$(TEST_CC) -O1 tests/other_test.c src/impl/kernel/fat.c src/impl/kernel/exfat.c src/impl/kernel/names.c $(other_file_systems) -o build/tests/other_test && \
	$(TEST_CC) -O1 tests/other_write_test.c src/impl/kernel/fat.c src/impl/kernel/exfat.c src/impl/kernel/names.c $(other_file_systems) -o build/tests/other_write_test && \
	$(TEST_CC) tests/fat_test.c src/impl/kernel/fat.c src/impl/kernel/exfat.c src/impl/kernel/names.c -o build/tests/fat_test && \
	$(TEST_CC) -O1 -fno-strict-aliasing tests/network_card_test.c src/impl/x86_64/intel.c src/impl/x86_64/realtek.c -o build/tests/network_card_test && \
	$(TEST_CC) tests/net_test.c src/impl/kernel/net.c src/impl/kernel/net_address.c src/impl/kernel/ip6.c src/impl/kernel/udp.c src/impl/kernel/firewall.c src/impl/kernel/firewall_text.c src/impl/kernel/connections.c src/impl/kernel/tcp.c src/impl/kernel/http.c src/impl/kernel/tls.c src/impl/kernel/cipher.c src/impl/kernel/x25519.c src/impl/kernel/number25519.c src/impl/kernel/sha256.c src/impl/kernel/dhcp.c src/impl/kernel/dns.c src/impl/kernel/names.c src/impl/kernel/network_cards.c src/impl/kernel/network_setup.c src/impl/kernel/fat.c src/impl/kernel/exfat.c -o build/tests/net_test && \
	$(TEST_CC) -O1 tests/ip6_test.c src/impl/kernel/net.c src/impl/kernel/net_address.c src/impl/kernel/ip6.c src/impl/kernel/udp.c src/impl/kernel/firewall.c src/impl/kernel/firewall_text.c src/impl/kernel/connections.c src/impl/kernel/tcp.c src/impl/kernel/http.c src/impl/kernel/tls.c src/impl/kernel/cipher.c src/impl/kernel/x25519.c src/impl/kernel/number25519.c src/impl/kernel/sha256.c src/impl/kernel/dhcp.c src/impl/kernel/dns.c src/impl/kernel/names.c src/impl/kernel/network_cards.c src/impl/kernel/network_setup.c src/impl/kernel/fat.c src/impl/kernel/exfat.c -o build/tests/ip6_test && \
	$(TEST_CC) -O1 tests/connection_test.c src/impl/kernel/network_cards.c src/impl/kernel/connections.c src/impl/kernel/udp.c src/impl/kernel/firewall.c src/impl/kernel/firewall_text.c src/impl/kernel/net_address.c src/impl/kernel/ip6.c src/impl/kernel/sha256.c -o build/tests/connection_test && \
	$(TEST_CC) -O1 tests/firewall_test.c src/impl/kernel/firewall.c src/impl/kernel/firewall_text.c src/impl/kernel/firewall_file.c src/impl/kernel/udp.c src/impl/kernel/net_address.c src/impl/kernel/fat.c src/impl/kernel/exfat.c src/impl/kernel/names.c $(other_file_systems) -o build/tests/firewall_test && \
	$(TEST_CC) -O1 tests/crypto_test.c src/impl/kernel/cipher.c src/impl/kernel/x25519.c src/impl/kernel/sha256.c src/impl/kernel/sha512.c src/impl/kernel/signature.c src/impl/kernel/number25519.c -o build/tests/crypto_test && \
	$(TEST_CC) -O1 tests/tls_test.c src/impl/kernel/cipher.c src/impl/kernel/x25519.c src/impl/kernel/number25519.c src/impl/kernel/sha256.c -o build/tests/tls_test && \
	$(TEST_CC) -O1 tests/package_test.c src/impl/kernel/signature.c src/impl/kernel/number25519.c src/impl/kernel/sha512.c -o build/tests/package_test && \
	$(TEST_CC) -O1 tests/update_test.c src/impl/kernel/fat.c src/impl/kernel/exfat.c src/impl/kernel/names.c src/impl/kernel/new_file.c -o build/tests/update_test && \
	$(TEST_CC) -O1 tests/desktop_test.c -o build/tests/desktop_test && \
	$(TEST_CC) -O1 tests/window_test.c src/impl/kernel/pixel_windows.c -o build/tests/window_test && \
	$(TEST_CC) -O1 -iquote programs/lib tests/x11_test.c tests/x11_test_computer.c $(wildcard programs/built_in/x11/*.c) src/impl/kernel/font.c -o build/tests/x11_test && \
	$(TEST_CC) -O1 -I programs/lib tests/browser_test.c -o build/tests/browser_test && \
	$(TEST_CC) -O1 -I programs/lib tests/linux_packages_test.c programs/lib/words.c src/impl/kernel/sha256.c -o build/tests/linux_packages_test && \
	$(TEST_CC) -O1 -I programs/lib tests/picture_test.c programs/lib/settings_file.c programs/lib/mouse_options.c programs/lib/sound_options.c programs/lib/words.c programs/lib/png.c programs/lib/jpeg.c programs/lib/bmp.c programs/lib/inflate.c -o build/tests/picture_test && \
	$(TEST_CC) -O1 tests/sound_test.c src/impl/kernel/sound.c src/impl/kernel/hda_codec.c programs/lib/wave.c -o build/tests/sound_test && \
	$(TEST_CC) -O1 tests/files_test.c tests/files_test_kernel.c $(wildcard programs/built_in/files/*.c) programs/lib/files.c programs/lib/file_size.c programs/lib/links.c programs/lib/dialog.c programs/lib/paint.c programs/lib/window.c programs/lib/app.c programs/lib/folder.c programs/lib/picture.c programs/lib/wave.c programs/lib/png.c programs/lib/jpeg.c programs/lib/bmp.c programs/lib/room.c programs/lib/words.c src/impl/kernel/folder_call.c src/impl/kernel/labels.c src/impl/kernel/open_files.c src/impl/kernel/shared_files.c src/impl/kernel/location.c src/impl/kernel/permissions.c src/impl/kernel/fat.c src/impl/kernel/exfat.c src/impl/kernel/names.c $(other_file_systems) src/impl/kernel/font.c src/impl/kernel/file_icons.c src/impl/kernel/desktop_icons.c src/impl/kernel/clipboard.c programs/lib/clipboard.c -o build/tests/files_test -lpthread && \
	$(TEST_CC) -O1 -pthread tests/edit_test.c programs/built_in/edit/buffer.c programs/lib/files.c programs/lib/clipboard.c programs/lib/dialog.c programs/lib/paint.c programs/lib/window.c programs/lib/app.c programs/lib/folder.c programs/lib/room.c programs/lib/words.c src/impl/kernel/font.c src/impl/kernel/clipboard.c -o build/tests/edit_test && \
	$(TEST_CC) -O1 tests/computer_test.c programs/lib/swap.c programs/lib/sound.c src/impl/kernel/swap_text.c programs/built_in/taskmanager/services_tab.c programs/lib/services.c programs/lib/dialog.c programs/lib/clipboard.c programs/lib/files.c programs/lib/computer.c programs/lib/words.c programs/lib/paint.c programs/lib/window.c programs/lib/app.c programs/lib/room.c src/impl/kernel/font.c -o build/tests/computer_test && \
	$(TEST_CC) -O1 -I programs/lib tests/fluffchat_message_test.c $(wildcard programs/packages/fluff/*.c) programs/lib/words.c -o build/tests/fluffchat_message_test && \
	$(TEST_CC) -O1 -I programs/lib tests/fluffchat_test.c $(wildcard programs/packages/fluff/*.c) programs/lib/dialog.c programs/lib/paint.c programs/lib/window.c programs/lib/app.c programs/lib/folder.c programs/lib/files.c programs/lib/room.c programs/lib/clipboard.c programs/lib/settings_file.c programs/lib/words.c programs/lib/date.c programs/lib/connect.c src/impl/kernel/font.c -o build/tests/fluffchat_test && \
	$(TEST_CC) -O1 tests/disks_window_test.c programs/lib/disks.c programs/lib/dialog.c programs/lib/clipboard.c programs/lib/files.c programs/lib/words.c programs/lib/paint.c programs/lib/window.c programs/lib/app.c programs/lib/room.c src/impl/kernel/font.c -o build/tests/disks_window_test && \
	$(TEST_CC) -O1 tests/linux_test.c src/impl/kernel/linux_calls.c src/impl/kernel/linux_users.c src/impl/kernel/x11.c src/impl/kernel/linux_files.c src/impl/kernel/linux_locks.c src/impl/kernel/shared_memory.c src/impl/kernel/linux_folders.c src/impl/kernel/linux_wait.c src/impl/kernel/linux_watch.c src/impl/kernel/linux_events.c src/impl/kernel/linux_changes.c src/impl/kernel/linux_sockets.c src/impl/kernel/sockets.c src/impl/kernel/connections.c src/impl/kernel/udp.c src/impl/kernel/firewall.c src/impl/kernel/firewall_text.c src/impl/kernel/net_user.c src/impl/kernel/net.c src/impl/kernel/net_address.c src/impl/kernel/ip6.c src/impl/kernel/sha256.c src/impl/kernel/network_cards.c src/impl/kernel/streams.c src/impl/kernel/terminals.c src/impl/kernel/linux_terminals.c src/impl/kernel/shared_files.c src/impl/kernel/location.c src/impl/kernel/fat.c src/impl/kernel/exfat.c src/impl/kernel/names.c $(other_file_systems) -o build/tests/linux_test && \
	$(TEST_CC) -O1 tests/service_test.c src/impl/kernel/service_file.c -o build/tests/service_test && \
	$(TEST_CC) -O1 tests/proc_test.c src/impl/kernel/linux_proc.c src/impl/kernel/linux_proc_text.c -o build/tests/proc_test && \
	$(TEST_CC) -O1 tests/terminal_test.c src/impl/kernel/terminals.c -o build/tests/terminal_test && \
	$(TEST_CC) -O1 tests/thread_test.c src/impl/kernel/linux_threads.c -o build/tests/thread_test && \
	$(TEST_CC) -O1 tests/pipe_test.c src/impl/kernel/streams.c src/impl/kernel/terminals.c src/impl/kernel/sockets.c src/impl/kernel/connections.c src/impl/kernel/udp.c src/impl/kernel/firewall.c src/impl/kernel/firewall_text.c src/impl/kernel/net_user.c src/impl/kernel/net.c src/impl/kernel/net_address.c src/impl/kernel/ip6.c src/impl/kernel/sha256.c src/impl/kernel/network_cards.c src/impl/kernel/command_line.c src/impl/kernel/shared_files.c src/impl/kernel/fat.c src/impl/kernel/exfat.c src/impl/kernel/names.c -o build/tests/pipe_test && \
	$(TEST_CC) -O1 tests/screen_test.c src/impl/kernel/linux_screen.c -o build/tests/screen_test && \
	$(TEST_CC) -O1 tests/partition_test.c src/impl/kernel/partitions.c src/impl/kernel/disk_info.c -o build/tests/partition_test && \
	$(TEST_CC) -O1 tests/usb_test.c src/impl/kernel/usb_disk.c src/impl/kernel/usb_network.c src/impl/kernel/usb_input.c src/impl/kernel/usb_keys.c src/impl/kernel/usb_mouse.c src/impl/kernel/drives.c src/impl/kernel/disk_cache.c src/impl/kernel/disk_info.c src/impl/kernel/partitions.c src/impl/kernel/ram_disk.c src/impl/kernel/fat.c src/impl/kernel/exfat.c src/impl/kernel/names.c $(other_file_systems) -o build/tests/usb_test && \
	$(TEST_CC) -O1 -DUSB_2 tests/usb_test.c src/impl/kernel/usb_controller.c src/impl/x86_64/ehci.c src/impl/kernel/usb_disk.c src/impl/kernel/usb_network.c src/impl/kernel/usb_input.c src/impl/kernel/usb_keys.c src/impl/kernel/usb_mouse.c src/impl/kernel/drives.c src/impl/kernel/disk_cache.c src/impl/kernel/disk_info.c src/impl/kernel/partitions.c src/impl/kernel/ram_disk.c src/impl/kernel/fat.c src/impl/kernel/exfat.c src/impl/kernel/names.c $(other_file_systems) -o build/tests/usb_2_test && \
	$(TEST_CC) -O1 tests/disks_test.c src/impl/kernel/disk_call.c src/impl/kernel/drive_check.c src/impl/kernel/partition_table.c src/impl/kernel/drives.c src/impl/kernel/disk_cache.c src/impl/kernel/partitions.c src/impl/kernel/ram_disk.c src/impl/kernel/fat.c src/impl/kernel/exfat.c src/impl/kernel/names.c $(other_file_systems) -o build/tests/disks_test && \
	$(TEST_CC) -O1 -DPASSWORD_ROUNDS=100 tests/installer_test.c src/impl/kernel/installer.c src/impl/kernel/startup_drive.c src/impl/kernel/boot_state.c src/impl/kernel/accounts.c src/impl/kernel/sha256.c src/impl/kernel/permissions.c src/impl/kernel/disk_call.c src/impl/kernel/drive_check.c src/impl/kernel/partition_table.c src/impl/kernel/drives.c src/impl/kernel/disk_cache.c src/impl/kernel/partitions.c src/impl/kernel/ram_disk.c src/impl/kernel/fat.c src/impl/kernel/exfat.c src/impl/kernel/names.c $(other_file_systems) -o build/tests/installer_test && \
	$(TEST_CC) -O1 tests/big_file_test.c src/impl/kernel/shared_files.c src/impl/kernel/new_file.c src/impl/kernel/fat.c src/impl/kernel/exfat.c src/impl/kernel/names.c -o build/tests/big_file_test && \
	$(TEST_CC) -O1 tests/swap_test.c src/impl/kernel/swap.c src/impl/kernel/swap_file.c src/impl/kernel/swap_text.c src/impl/kernel/fat.c src/impl/kernel/exfat.c src/impl/kernel/names.c -o build/tests/swap_test && \
	$(TEST_CC) -O1 tests/buffers_test.c src/impl/kernel/file_buffers.c -o build/tests/buffers_test && \
	$(TEST_CC) -O1 tests/cache_test.c src/impl/kernel/disk_cache.c -o build/tests/cache_test && \
	$(TEST_CC) tests/memory_test.c src/impl/kernel/pages.c src/impl/kernel/memory.c -o build/tests/memory_test && \
	$(TEST_CC) -O1 tests/uefi_test.c src/uefi/memory_map.c src/impl/kernel/fat.c src/impl/kernel/exfat.c src/impl/kernel/names.c src/impl/kernel/boot_state.c src/impl/kernel/screen_size_file.c -o build/tests/uefi_test && \
	$(TEST_CC) -O1 tests/login_test.c src/impl/kernel/font.c -o build/tests/login_test && \
	$(TEST_CC) tests/elf_test.c src/impl/kernel/elf.c -o build/tests/elf_test && \
	$(TEST_CC) -DPASSWORD_ROUNDS=100 tests/accounts_test.c src/impl/kernel/account_call.c src/impl/kernel/accounts.c src/impl/kernel/permissions.c src/impl/kernel/sha256.c src/impl/kernel/location.c src/impl/kernel/fat.c src/impl/kernel/exfat.c src/impl/kernel/names.c -o build/tests/accounts_test && \
	build/tests/fat_test && \
	build/tests/exfat_test && \
	build/tests/drive_check_test && \
	build/tests/other_test && \
	build/tests/other_write_test && \
	build/tests/network_card_test && \
	build/tests/net_test && \
	build/tests/ip6_test && \
	build/tests/connection_test && \
	build/tests/firewall_test && \
	build/tests/crypto_test && \
	build/tests/tls_test && \
	build/tests/package_test && \
	build/tests/update_test && \
	build/tests/desktop_test && \
	build/tests/window_test && \
	build/tests/x11_test && \
	build/tests/browser_test && \
	build/tests/linux_packages_test && \
	build/tests/picture_test && \
	build/tests/files_test && \
	build/tests/edit_test && \
	build/tests/fluffchat_message_test && \
	build/tests/fluffchat_test && \
	build/tests/computer_test && \
	build/tests/disks_window_test && \
	build/tests/linux_test && \
	build/tests/service_test && \
	build/tests/proc_test && \
	build/tests/terminal_test && \
	build/tests/thread_test && \
	build/tests/pipe_test && \
	build/tests/screen_test && \
	build/tests/partition_test && \
	build/tests/usb_test && \
	build/tests/usb_2_test && \
	build/tests/disks_test && \
	build/tests/installer_test && \
	build/tests/big_file_test && \
	build/tests/swap_test && \
	build/tests/sound_test && \
	build/tests/buffers_test && \
	build/tests/cache_test && \
	build/tests/memory_test && \
	build/tests/uefi_test && \
	build/tests/login_test && \
	build/tests/elf_test && \
	build/tests/accounts_test

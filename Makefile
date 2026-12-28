# Use the cross-compiler if there is one, otherwise a normal Linux GCC
CC := $(shell command -v x86_64-elf-gcc || echo gcc -fno-pie -fno-stack-protector)
LD := $(shell command -v x86_64-elf-ld || echo ld)
GRUB := /usr/lib/grub/i386-pc
ISO := src/targets/x86_64/iso

kernel_source_files := $(shell find src/impl/kernel -name *.c)
kernel_object_files := $(patsubst src/impl/kernel/%.c, build/kernel/%.o, $(kernel_source_files))

x86_64_c_source_files := $(shell find src/impl/x86_64 -name *.c)
x86_64_c_object_files := $(patsubst src/impl/x86_64/%.c, build/x86_64/%.o, $(x86_64_c_source_files))

x86_64_asm_source_files := $(shell find src/impl/x86_64 -name *.asm)
x86_64_asm_object_files := $(patsubst src/impl/x86_64/%.asm, build/x86_64/%.o, $(x86_64_asm_source_files))

x86_64_object_files := $(x86_64_c_object_files) $(x86_64_asm_object_files)

$(kernel_object_files): build/kernel/%.o : src/impl/kernel/%.c
	mkdir -p $(dir $@) && \
	$(CC) -c -I src/intf -ffreestanding -mno-red-zone -mgeneral-regs-only -fno-omit-frame-pointer $(patsubst build/kernel/%.o, src/impl/kernel/%.c, $@) -o $@

$(x86_64_c_object_files): build/x86_64/%.o : src/impl/x86_64/%.c
	mkdir -p $(dir $@) && \
	$(CC) -c -I src/intf -ffreestanding -mno-red-zone -mgeneral-regs-only -fno-omit-frame-pointer $(patsubst build/x86_64/%.o, src/impl/x86_64/%.c, $@) -o $@

$(x86_64_asm_object_files): build/x86_64/%.o : src/impl/x86_64/%.asm
	mkdir -p $(dir $@) && \
	nasm -f elf64 $(patsubst build/x86_64/%.o, src/impl/x86_64/%.asm, $@) -o $@

.PHONY: build-x86_64
build-x86_64: $(kernel_object_files) $(x86_64_object_files)
	mkdir -p dist/x86_64 && \
	$(LD) -n -o dist/x86_64/kernel.bin -T src/targets/x86_64/linker.ld $(kernel_object_files) $(x86_64_object_files) && \
	cp dist/x86_64/kernel.bin $(ISO)/boot/kernel.bin && \
	mkdir -p $(ISO)/boot/install && \
	cp $(GRUB)/boot.img $(ISO)/boot/install/boot.img && \
	grub-mkimage -O i386-pc -d $(GRUB) -p "(,msdos1)/boot/grub" -c src/targets/x86_64/installed.cfg -o $(ISO)/boot/install/core.img biosdisk part_msdos fat multiboot2 boot && \
	grub-mkrescue -d $(GRUB) -o dist/x86_64/kernel.iso $(ISO)

# Test the file system, network and memory code on this computer, without booting
TEST_CC := gcc -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover -I src/intf

.PHONY: test
test:
	mkdir -p build/tests && \
	$(TEST_CC) tests/fat_test.c src/impl/kernel/fat.c src/impl/kernel/names.c -o build/tests/fat_test && \
	$(TEST_CC) tests/net_test.c src/impl/kernel/net.c src/impl/kernel/dhcp.c src/impl/kernel/dns.c src/impl/kernel/names.c -o build/tests/net_test && \
	$(TEST_CC) tests/memory_test.c src/impl/kernel/pages.c src/impl/kernel/memory.c -o build/tests/memory_test && \
	build/tests/fat_test && \
	build/tests/net_test && \
	build/tests/memory_test

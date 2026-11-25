BUILD_DIR := build
INITRAMFS := $(BUILD_DIR)/initramfs.cpio.gz
SOURCES   := init/init.c src/shell/shell.c scripts/build-initramfs.sh

.PHONY: all kernel run run-serial test clean

all: $(INITRAMFS)

# Rebuild the initramfs whenever a source file or the packaging script changes.
$(INITRAMFS): $(SOURCES)
	bash scripts/build-initramfs.sh

# Downloads, verifies and builds the pinned kernel into build/bzImage (takes minutes).
kernel:
	bash scripts/build-kernel.sh

run: $(INITRAMFS)
	bash scripts/run-qemu.sh

# Same, without a window: the console is the serial port in this terminal (exit: Ctrl+A, X).
run-serial: $(INITRAMFS)
	bash scripts/run-qemu.sh serial

# Boots headless, drives the shell over the serial port and checks its output.
test: $(INITRAMFS)
	bash scripts/boot-test.sh

# Removes only what `make` builds; build/bzImage is built outside the repo and kept.
clean:
	rm -f $(BUILD_DIR)/init $(BUILD_DIR)/sh $(INITRAMFS) $(BUILD_DIR)/boot-test.log

BUILD_DIR := build
INITRAMFS := $(BUILD_DIR)/initramfs.cpio.gz
SOURCES   := init/init.c src/shell/shell.c scripts/build-initramfs.sh

.PHONY: all run clean

all: $(INITRAMFS)

# Rebuild the initramfs whenever a source file or the packaging script changes.
$(INITRAMFS): $(SOURCES)
	bash scripts/build-initramfs.sh

run: $(INITRAMFS)
	bash scripts/run-qemu.sh

# Removes only what `make` builds; build/bzImage is built outside the repo and kept.
clean:
	rm -f $(BUILD_DIR)/init $(BUILD_DIR)/sh $(INITRAMFS)

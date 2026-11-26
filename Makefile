BUILD_DIR := build
INITRAMFS := $(BUILD_DIR)/initramfs.cpio.gz
C_SOURCES := init/init.c init/service.c src/shell/shell.c
TEST_SOURCES := tests/test_orphan_reap.c tests/test_signals.c tests/test_shutdown.c tests/test_kmsg.c tests/test_env.c tests/test_supervisor.c tests/test_consoles.c
SOURCES   := $(C_SOURCES) init/service.h etc/hostname $(wildcard etc/services.d/*.conf) scripts/build-initramfs.sh

.PHONY: all kernel run run-serial test check clean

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

# Boots headless, drives the shell over serial and runs integration tests.
test: $(INITRAMFS)
	bash scripts/boot-test.sh
	bash scripts/test-orphan-reap.sh
	bash scripts/test-signals.sh
	bash scripts/test-shutdown.sh
	bash scripts/test-kmsg.sh
	bash scripts/test-env.sh
	bash scripts/test-supervisor.sh
	bash scripts/test-consoles.sh

# Static analysis with GCC's built-in analyzer; any warning fails.
check:
	for f in $(C_SOURCES) $(TEST_SOURCES); do gcc -fanalyzer -Wall -Wextra -Werror -O2 -Iinit -c "$$f" -o /dev/null || exit 1; done

# Removes only what `make` builds; build/bzImage is built outside the repo and kept.
clean:
	rm -f $(BUILD_DIR)/init $(BUILD_DIR)/sh $(INITRAMFS) $(BUILD_DIR)/boot-test.log $(BUILD_DIR)/test_* $(BUILD_DIR)/test-*

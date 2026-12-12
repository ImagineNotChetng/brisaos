BUILD_DIR := build
INITRAMFS := $(BUILD_DIR)/initramfs.cpio.gz
DISK_IMG  := $(BUILD_DIR)/brisa.img
UTIL_SOURCES := $(wildcard src/utils/*.c)
UTIL_BINS    := $(addprefix $(BUILD_DIR)/,$(notdir $(basename $(UTIL_SOURCES))))
C_SOURCES    := init/init.c init/service.c init/rootdev.c init/fstab.c init/persistlog.c init/zram.c init/rtc.c src/devd/devd.c src/devd/uevent.c src/devd/rules.c src/devd/blkprobe.c src/net/nl.c src/net/dhcp.c src/net/dhcpc.c src/net/http.c src/net/netstate.c src/net/netd.c src/net/netctl.c src/net/fwrule.c src/net/fwctl.c src/gfx/drm.c src/gfx/drmtest.c src/gfx/keymap.c src/gfx/input.c src/gfx/inputtest.c src/shell/shell.c src/shell/parser.c src/shell/exec.c src/shell/lineedit.c $(UTIL_SOURCES)
UI_SOURCES   := src/ui/base.cpp src/ui/loop.cpp src/ui/app.cpp src/ui/widget.cpp src/ui/layout.cpp src/ui/font_manager.cpp src/ui/text_edit.cpp src/ui/theme.cpp src/ui/icons.cpp src/ui/animation.cpp src/ui/a11y.cpp src/ui/i18n.cpp src/ui/widgets_basic.cpp src/ui/widgets_views.cpp src/ui/widgets_overlay.cpp
UI_HEADERS   := src/ui/base.hpp src/ui/event.hpp src/ui/loop.hpp src/ui/app.hpp src/ui/widget.hpp src/ui/layout.hpp src/ui/font_manager.hpp src/ui/text_edit.hpp src/ui/theme.hpp src/ui/icons.hpp src/ui/animation.hpp src/ui/a11y.hpp src/ui/i18n.hpp src/ui/widgets.hpp
DESKTOP_SOURCES := src/desktop/wallpaper.cpp src/desktop/desktop_view.cpp src/desktop/shell_client.cpp src/desktop/taskbar.cpp src/desktop/start_menu.cpp src/desktop/app_registry.cpp src/desktop/alt_tab.cpp src/desktop/snap_layouts.cpp src/desktop/notify_store.cpp src/desktop/notify_ui.cpp src/desktop/sys_controls.cpp src/desktop/quick_settings.cpp src/desktop/auth.cpp src/desktop/lock_screen.cpp src/desktop/task_view.cpp src/desktop/main.cpp
DESKTOP_HEADERS := src/desktop/wallpaper.hpp src/desktop/desktop_view.hpp src/desktop/shell_client.hpp src/desktop/taskbar.hpp src/desktop/start_menu.hpp src/desktop/app_registry.hpp src/desktop/alt_tab.hpp src/desktop/snap_layouts.hpp src/desktop/notify_store.hpp src/desktop/notify_ui.hpp src/desktop/sys_controls.hpp src/desktop/quick_settings.hpp src/desktop/auth.hpp src/desktop/lock_screen.hpp src/desktop/task_view.hpp
CXX_SOURCES  := src/gfx/canvas.cpp src/gfx/text.cpp src/gfx/image.cpp src/gfx/cursor.cpp src/gfx/demo_scene.cpp src/gfx/gfxdemo.cpp src/compositor/region.cpp src/compositor/xkb_keymap.cpp src/compositor/decoration.cpp src/compositor/snap.cpp src/compositor/output.cpp src/compositor/drm_output.cpp src/compositor/gbm_output.cpp src/compositor/vt.cpp src/compositor/compositor.cpp src/compositor/xdg_wm.cpp src/compositor/layer_shell.cpp src/compositor/shell_proto.cpp src/compositor/session_lock.cpp src/compositor/workspace.cpp src/compositor/respawn.cpp src/compositor/main.cpp $(UI_SOURCES) src/ui/ui_gallery.cpp $(DESKTOP_SOURCES)
TEST_SOURCES := tests/test_init_logic.c tests/test_shell_parser.c tests/test_shell_exec.c tests/test_shell_lineedit.c tests/test_utils.c tests/test_orphan_reap.c tests/test_signals.c tests/test_shutdown.c tests/test_kmsg.c tests/test_env.c tests/test_supervisor.c tests/test_consoles.c tests/test_devd.c tests/test_input.c tests/test_net.c tests/test_dns.c tests/test_gfx.c tests/test_gfx_input.c tests/test_wl_client.c
CXX_TEST_SOURCES := tests/test_canvas.cpp tests/test_text.cpp tests/test_image.cpp tests/test_cursor.cpp tests/test_gfxdemo.cpp tests/test_compositor.cpp tests/test_ui_core.cpp tests/test_ui_layout.cpp tests/test_ui_widgets.cpp tests/test_ui_text_input.cpp tests/test_ui_theme.cpp tests/test_ui_animation.cpp tests/test_ui_a11y.cpp tests/test_ui_i18n.cpp tests/test_desktop.cpp
MUSL_CXX     := REALGCC=g++ musl-gcc
CXXFLAGS     := -std=c++17 -fno-exceptions -fno-rtti -nostdinc++ -Wall -Wextra -Werror -O2
TEXT_INC     := -isystem $(BUILD_DIR)/freetype/include -isystem $(BUILD_DIR)/harfbuzz/include
TEXT_LIBS    := $(BUILD_DIR)/freetype/lib/libfreetype.a $(BUILD_DIR)/harfbuzz/lib/libharfbuzz.a
IMAGE_INC    := -isystem $(BUILD_DIR)/imagelibs/include
IMAGE_LIBS   := $(BUILD_DIR)/imagelibs/lib/libplutosvg.a $(BUILD_DIR)/imagelibs/lib/libplutovg.a $(BUILD_DIR)/imagelibs/lib/libpng.a $(BUILD_DIR)/imagelibs/lib/libz.a $(BUILD_DIR)/imagelibs/lib/libjpeg.a
WAYLAND_INC  := -isystem $(BUILD_DIR)/wayland/include -isystem $(BUILD_DIR)/protocols
MESA_INC     := -isystem $(BUILD_DIR)/mesa/include
WAYLAND_PROTO_LIB := $(BUILD_DIR)/protocols/libwl_protocols.a
WAYLAND_SERVER_LIBS := $(WAYLAND_PROTO_LIB) $(BUILD_DIR)/wayland/lib/libwayland-server.a $(BUILD_DIR)/wayland/lib/libffi.a
WAYLAND_CLIENT_LIBS := $(WAYLAND_PROTO_LIB) $(BUILD_DIR)/wayland/lib/libwayland-client.a $(BUILD_DIR)/wayland/lib/libffi.a
XKB_INC := -isystem $(BUILD_DIR)/xkbcommon/include
XKB_LIBS := $(BUILD_DIR)/xkbcommon/lib/libxkbcommon.a
SOURCES      := $(C_SOURCES) $(CXX_SOURCES) $(UI_HEADERS) $(DESKTOP_HEADERS) src/utils/input_class.h src/net/nl.h src/net/dhcp.h src/net/http.h src/net/netstate.h src/net/fwrule.h src/gfx/drm.h src/gfx/keymap.h src/gfx/input.h src/gfx/canvas.hpp src/gfx/text.hpp src/gfx/image.hpp src/gfx/cursor.hpp src/gfx/demo_scene.hpp src/compositor/region.hpp src/compositor/xkb_keymap.hpp src/compositor/decoration.hpp src/compositor/snap.hpp src/compositor/output.hpp src/compositor/drm_output.hpp src/compositor/gbm_output.hpp src/compositor/vt.hpp src/compositor/compositor.hpp src/compositor/respawn.hpp init/service.h init/rootdev.h init/fstab.h init/persistlog.h init/zram.h init/rtc.h src/devd/uevent.h src/devd/rules.h src/devd/blkprobe.h src/shell/parser.h src/shell/exec.h src/shell/lineedit.h etc/hostname etc/hosts etc/fstab etc/devd.rules etc/keymap $(wildcard protocols/*.xml) $(wildcard share/keymaps/*.map) $(wildcard share/icons/*.svg) $(wildcard share/locale/*.lang) $(wildcard share/wallpapers/*.svg) $(wildcard share/apps/*.app) $(wildcard etc/services.d/*.conf) $(wildcard ../brisa-apps/*/Makefile ../brisa-apps/*/src/* ../brisa-apps/*/share/apps/*.app) $(wildcard apps/*/Makefile apps/*/src/* apps/*/share/apps/*.app) scripts/build-initramfs.sh scripts/build-apps.sh scripts/build-mbedtls.sh scripts/build-text-deps.sh scripts/build-image-libs.sh scripts/build-wayland.sh scripts/gen-wayland-protocols.sh scripts/build-havoc.sh scripts/build-mesa.sh scripts/uapi-headers.sh scripts/install-zoneinfo.sh $(wildcard $(BUILD_DIR)/modules/*/modules.dep)

.PHONY: all kernel disk run run-serial run-disk run-disk-serial list-apps build-app run-app unit-test screenshot-test update-screenshots test check clean

all: $(INITRAMFS)

# Rebuild the initramfs whenever a source file or the packaging script changes.
$(INITRAMFS): $(SOURCES)
	bash scripts/build-initramfs.sh

# Populates rootfs/ and creates a GPT disk image (EFI + ext4 root).
disk: $(DISK_IMG)

$(DISK_IMG): $(INITRAMFS) scripts/build-disk.sh
	bash scripts/build-disk.sh

# Downloads, verifies and builds the pinned kernel into build/bzImage (takes minutes).
kernel:
	bash scripts/build-kernel.sh

run: $(INITRAMFS)
	bash scripts/run-qemu.sh

# Same, without a window: the console is the serial port in this terminal (exit: Ctrl+A, X).
run-serial: $(INITRAMFS)
	bash scripts/run-qemu.sh serial

run-disk: $(DISK_IMG)
	bash scripts/run-qemu.sh disk

run-disk-serial: $(DISK_IMG)
	bash scripts/run-qemu.sh disk-serial

# Lists BrisaOS Wayland apps that can be built and run directly on the host.
list-apps:
	bash scripts/run-app.sh --list

# Incrementally builds libui.a and one Wayland app (e.g. make build-app APP=explorer).
build-app:
	bash scripts/run-app.sh --build-only $(APP)

# Builds and launches a BrisaOS Wayland app directly on the host desktop (no QEMU).
# Example: make run-app APP=explorer ARGS="--theme dark"
run-app:
	bash scripts/run-app.sh $(APP) $(ARGS)

# Host unit tests for init and shell logic that do not require PID 1.
unit-test: $(INITRAMFS)
	mkdir -p $(BUILD_DIR)
	musl-gcc -static -Wall -Wextra -Werror -O2 -isystem $(BUILD_DIR)/uapi -Iinit tests/test_init_logic.c init/service.c init/rootdev.c init/fstab.c init/persistlog.c init/zram.c init/rtc.c -o $(BUILD_DIR)/test_init_logic
	./$(BUILD_DIR)/test_init_logic
	musl-gcc -static -Wall -Wextra -Werror -O2 -Isrc/shell tests/test_shell_parser.c src/shell/parser.c -o $(BUILD_DIR)/test_shell_parser
	./$(BUILD_DIR)/test_shell_parser
	musl-gcc -static -Wall -Wextra -Werror -O2 -Isrc/shell tests/test_shell_exec.c src/shell/exec.c src/shell/parser.c -o $(BUILD_DIR)/test_shell_exec
	./$(BUILD_DIR)/test_shell_exec
	musl-gcc -static -Wall -Wextra -Werror -O2 -Isrc/shell tests/test_shell_lineedit.c src/shell/lineedit.c -o $(BUILD_DIR)/test_shell_lineedit
	./$(BUILD_DIR)/test_shell_lineedit
	musl-gcc -static -Wall -Wextra -Werror -O2 tests/test_utils.c -o $(BUILD_DIR)/test_utils
	./$(BUILD_DIR)/test_utils
	musl-gcc -static -Wall -Wextra -Werror -O2 -isystem $(BUILD_DIR)/uapi -Iinit -Isrc/devd tests/test_devd.c src/devd/uevent.c src/devd/rules.c src/devd/blkprobe.c init/rootdev.c -o $(BUILD_DIR)/test_devd
	./$(BUILD_DIR)/test_devd
	musl-gcc -static -Wall -Wextra -Werror -O2 -isystem $(BUILD_DIR)/uapi -Isrc/utils tests/test_input.c -o $(BUILD_DIR)/test_input
	./$(BUILD_DIR)/test_input
	musl-gcc -static -Wall -Wextra -Werror -O2 -isystem $(BUILD_DIR)/uapi -Isrc/net tests/test_net.c src/net/dhcp.c src/net/http.c src/net/netstate.c src/net/fwrule.c -o $(BUILD_DIR)/test_net
	./$(BUILD_DIR)/test_net
	musl-gcc -static -Wall -Wextra -Werror -O2 -isystem $(BUILD_DIR)/uapi -Isrc/gfx tests/test_gfx.c src/gfx/drm.c -o $(BUILD_DIR)/test_gfx
	./$(BUILD_DIR)/test_gfx
	musl-gcc -static -Wall -Wextra -Werror -O2 -isystem $(BUILD_DIR)/uapi -Isrc/utils -Isrc/gfx tests/test_gfx_input.c src/gfx/input.c src/gfx/keymap.c -o $(BUILD_DIR)/test_gfx_input
	./$(BUILD_DIR)/test_gfx_input
	$(MUSL_CXX) -static $(CXXFLAGS) -Isrc/gfx tests/test_canvas.cpp src/gfx/canvas.cpp -lm -o $(BUILD_DIR)/test_canvas
	./$(BUILD_DIR)/test_canvas
	$(MUSL_CXX) -static $(CXXFLAGS) -Wl,--gc-sections $(TEXT_INC) -Isrc/gfx tests/test_text.cpp src/gfx/text.cpp src/gfx/canvas.cpp $(TEXT_LIBS) -lm -o $(BUILD_DIR)/test_text
	./$(BUILD_DIR)/test_text
	bash scripts/build-image-libs.sh
	$(MUSL_CXX) -static $(CXXFLAGS) -Wl,--gc-sections $(IMAGE_INC) -Isrc/gfx tests/test_image.cpp src/gfx/image.cpp src/gfx/canvas.cpp $(IMAGE_LIBS) -lm -o $(BUILD_DIR)/test_image
	./$(BUILD_DIR)/test_image
	musl-gcc -Wall -Wextra -Werror -O2 -isystem $(BUILD_DIR)/uapi -Isrc/gfx -c src/gfx/drm.c -o $(BUILD_DIR)/drm_cursor_test.o
	$(MUSL_CXX) -static $(CXXFLAGS) -isystem $(BUILD_DIR)/uapi -Isrc/gfx tests/test_cursor.cpp src/gfx/cursor.cpp src/gfx/canvas.cpp $(BUILD_DIR)/drm_cursor_test.o -lm -o $(BUILD_DIR)/test_cursor
	./$(BUILD_DIR)/test_cursor
	$(MUSL_CXX) -static $(CXXFLAGS) -Wl,--gc-sections -isystem $(BUILD_DIR)/uapi $(TEXT_INC) -Isrc/gfx tests/test_gfxdemo.cpp src/gfx/demo_scene.cpp src/gfx/cursor.cpp src/gfx/text.cpp src/gfx/canvas.cpp $(BUILD_DIR)/drm_cursor_test.o $(TEXT_LIBS) -lm -o $(BUILD_DIR)/test_gfxdemo
	./$(BUILD_DIR)/test_gfxdemo
	rm -rf $(BUILD_DIR)/comp_test_obj && mkdir -p $(BUILD_DIR)/comp_test_obj
	for f in src/compositor/compositor.cpp src/compositor/respawn.cpp src/compositor/vt.cpp src/compositor/xdg_wm.cpp src/compositor/layer_shell.cpp src/compositor/shell_proto.cpp src/compositor/session_lock.cpp src/compositor/workspace.cpp src/compositor/decoration.cpp src/compositor/snap.cpp src/compositor/output.cpp src/compositor/drm_output.cpp src/compositor/gbm_output.cpp src/compositor/region.cpp src/compositor/xkb_keymap.cpp src/gfx/cursor.cpp src/gfx/text.cpp src/gfx/canvas.cpp; do $(MUSL_CXX) $(CXXFLAGS) -ffunction-sections -fdata-sections -isystem $(BUILD_DIR)/uapi $(TEXT_INC) $(WAYLAND_INC) $(XKB_INC) $(MESA_INC) -Isrc/gfx -Isrc/compositor -c "$$f" -o "$(BUILD_DIR)/comp_test_obj/$$(basename $${f%.cpp}).o" || exit 1; done
	$(MUSL_CXX) $(CXXFLAGS) -ffunction-sections -fdata-sections -isystem $(BUILD_DIR)/uapi $(TEXT_INC) $(WAYLAND_INC) $(XKB_INC) $(MESA_INC) -Isrc/gfx -Isrc/compositor -c tests/test_compositor.cpp -o $(BUILD_DIR)/test_compositor.o
	musl-gcc -no-pie -Wl,-rpath,$(CURDIR)/$(BUILD_DIR)/mesa/lib -Wl,--gc-sections $(BUILD_DIR)/test_compositor.o $(BUILD_DIR)/comp_test_obj/*.o $(BUILD_DIR)/gfx_drm.o $(BUILD_DIR)/gfx_input.o $(BUILD_DIR)/gfx_keymap.o $(WAYLAND_PROTO_LIB) $(BUILD_DIR)/wayland/lib/libwayland-server.a $(BUILD_DIR)/wayland/lib/libwayland-client.a $(BUILD_DIR)/wayland/lib/libffi.a $(XKB_LIBS) $(TEXT_LIBS) -lm -o $(BUILD_DIR)/test_compositor
	./$(BUILD_DIR)/test_compositor
	$(MUSL_CXX) $(CXXFLAGS) -ffunction-sections -fdata-sections -isystem $(BUILD_DIR)/uapi $(TEXT_INC) $(WAYLAND_INC) $(XKB_INC) $(MESA_INC) -Isrc/gfx -Isrc/compositor -Isrc/ui -c tests/test_ui_core.cpp -o $(BUILD_DIR)/test_ui_core.o
	musl-gcc -no-pie -Wl,-rpath,$(CURDIR)/$(BUILD_DIR)/mesa/lib -Wl,--gc-sections $(BUILD_DIR)/test_ui_core.o $(BUILD_DIR)/libui.a $(BUILD_DIR)/comp_test_obj/*.o $(BUILD_DIR)/gfx_drm.o $(BUILD_DIR)/gfx_input.o $(BUILD_DIR)/gfx_keymap.o $(WAYLAND_PROTO_LIB) $(BUILD_DIR)/wayland/lib/libwayland-server.a $(BUILD_DIR)/wayland/lib/libwayland-client.a $(BUILD_DIR)/wayland/lib/libffi.a $(XKB_LIBS) $(TEXT_LIBS) -lm -o $(BUILD_DIR)/test_ui_core
	./$(BUILD_DIR)/test_ui_core
	$(MUSL_CXX) -static $(CXXFLAGS) -ffunction-sections -fdata-sections -Wl,--gc-sections $(TEXT_INC) $(IMAGE_INC) -Isrc/gfx -Isrc/ui tests/test_ui_layout.cpp $(BUILD_DIR)/libui.a src/gfx/canvas.cpp src/gfx/text.cpp src/gfx/image.cpp $(WAYLAND_CLIENT_LIBS) $(XKB_LIBS) $(TEXT_LIBS) $(IMAGE_LIBS) -lm -o $(BUILD_DIR)/test_ui_layout
	./$(BUILD_DIR)/test_ui_layout
	$(MUSL_CXX) -static $(CXXFLAGS) -ffunction-sections -fdata-sections -Wl,--gc-sections -isystem $(BUILD_DIR)/uapi $(TEXT_INC) $(IMAGE_INC) -Isrc/gfx -Isrc/ui tests/test_ui_widgets.cpp $(BUILD_DIR)/libui.a src/gfx/canvas.cpp src/gfx/text.cpp src/gfx/image.cpp $(WAYLAND_CLIENT_LIBS) $(XKB_LIBS) $(TEXT_LIBS) $(IMAGE_LIBS) -lm -o $(BUILD_DIR)/test_ui_widgets
	./$(BUILD_DIR)/test_ui_widgets
	$(MUSL_CXX) -static $(CXXFLAGS) -ffunction-sections -fdata-sections -Wl,--gc-sections -isystem $(BUILD_DIR)/uapi $(TEXT_INC) $(IMAGE_INC) -Isrc/gfx -Isrc/ui tests/test_ui_text_input.cpp $(BUILD_DIR)/libui.a src/gfx/canvas.cpp src/gfx/text.cpp src/gfx/image.cpp $(WAYLAND_CLIENT_LIBS) $(XKB_LIBS) $(TEXT_LIBS) $(IMAGE_LIBS) -lm -o $(BUILD_DIR)/test_ui_text_input
	./$(BUILD_DIR)/test_ui_text_input
	$(MUSL_CXX) -static $(CXXFLAGS) -ffunction-sections -fdata-sections -Wl,--gc-sections -isystem $(BUILD_DIR)/uapi $(TEXT_INC) $(IMAGE_INC) -Isrc/gfx -Isrc/ui tests/test_ui_theme.cpp $(BUILD_DIR)/libui.a src/gfx/canvas.cpp src/gfx/text.cpp src/gfx/image.cpp $(WAYLAND_CLIENT_LIBS) $(XKB_LIBS) $(TEXT_LIBS) $(IMAGE_LIBS) -lm -o $(BUILD_DIR)/test_ui_theme
	./$(BUILD_DIR)/test_ui_theme
	$(MUSL_CXX) -static $(CXXFLAGS) -ffunction-sections -fdata-sections -Wl,--gc-sections -isystem $(BUILD_DIR)/uapi $(TEXT_INC) $(IMAGE_INC) -Isrc/gfx -Isrc/ui tests/test_ui_animation.cpp $(BUILD_DIR)/libui.a src/gfx/canvas.cpp src/gfx/text.cpp src/gfx/image.cpp $(WAYLAND_CLIENT_LIBS) $(XKB_LIBS) $(TEXT_LIBS) $(IMAGE_LIBS) -lm -o $(BUILD_DIR)/test_ui_animation
	./$(BUILD_DIR)/test_ui_animation
	$(MUSL_CXX) -static $(CXXFLAGS) -ffunction-sections -fdata-sections -Wl,--gc-sections -isystem $(BUILD_DIR)/uapi $(TEXT_INC) $(IMAGE_INC) -Isrc/gfx -Isrc/ui tests/test_ui_a11y.cpp $(BUILD_DIR)/libui.a src/gfx/canvas.cpp src/gfx/text.cpp src/gfx/image.cpp $(WAYLAND_CLIENT_LIBS) $(XKB_LIBS) $(TEXT_LIBS) $(IMAGE_LIBS) -lm -o $(BUILD_DIR)/test_ui_a11y
	./$(BUILD_DIR)/test_ui_a11y
	$(MUSL_CXX) -static $(CXXFLAGS) -ffunction-sections -fdata-sections -Wl,--gc-sections -isystem $(BUILD_DIR)/uapi $(TEXT_INC) $(IMAGE_INC) -Isrc/gfx -Isrc/ui tests/test_ui_i18n.cpp $(BUILD_DIR)/libui.a src/gfx/canvas.cpp src/gfx/text.cpp src/gfx/image.cpp $(WAYLAND_CLIENT_LIBS) $(XKB_LIBS) $(TEXT_LIBS) $(IMAGE_LIBS) -lm -o $(BUILD_DIR)/test_ui_i18n
	./$(BUILD_DIR)/test_ui_i18n
	$(MUSL_CXX) $(CXXFLAGS) -ffunction-sections -fdata-sections $(IMAGE_INC) -Isrc/gfx -c src/gfx/image.cpp -o $(BUILD_DIR)/comp_test_obj/image.o
	$(MUSL_CXX) $(CXXFLAGS) -ffunction-sections -fdata-sections -isystem $(BUILD_DIR)/uapi $(TEXT_INC) $(IMAGE_INC) $(WAYLAND_INC) $(XKB_INC) $(MESA_INC) -Isrc/gfx -Isrc/compositor -Isrc/ui -Isrc/desktop -c tests/test_desktop.cpp -o $(BUILD_DIR)/test_desktop.o
	musl-gcc -no-pie -Wl,-rpath,$(CURDIR)/$(BUILD_DIR)/mesa/lib -Wl,--gc-sections $(BUILD_DIR)/test_desktop.o $(BUILD_DIR)/desktop_obj/wallpaper.o $(BUILD_DIR)/desktop_obj/desktop_view.o $(BUILD_DIR)/desktop_obj/shell_client.o $(BUILD_DIR)/desktop_obj/taskbar.o $(BUILD_DIR)/desktop_obj/start_menu.o $(BUILD_DIR)/desktop_obj/app_registry.o $(BUILD_DIR)/desktop_obj/alt_tab.o $(BUILD_DIR)/desktop_obj/snap_layouts.o $(BUILD_DIR)/desktop_obj/notify_store.o $(BUILD_DIR)/desktop_obj/notify_ui.o $(BUILD_DIR)/desktop_obj/sys_controls.o $(BUILD_DIR)/desktop_obj/quick_settings.o $(BUILD_DIR)/desktop_obj/auth.o $(BUILD_DIR)/desktop_obj/lock_screen.o $(BUILD_DIR)/desktop_obj/task_view.o $(BUILD_DIR)/libui.a $(BUILD_DIR)/comp_test_obj/*.o $(BUILD_DIR)/gfx_drm.o $(BUILD_DIR)/gfx_input.o $(BUILD_DIR)/gfx_keymap.o $(WAYLAND_PROTO_LIB) $(BUILD_DIR)/wayland/lib/libwayland-server.a $(BUILD_DIR)/wayland/lib/libwayland-client.a $(BUILD_DIR)/wayland/lib/libffi.a $(XKB_LIBS) $(TEXT_LIBS) $(IMAGE_LIBS) -lm -o $(BUILD_DIR)/test_desktop
	./$(BUILD_DIR)/test_desktop
	python3 tests/test_screenshot_harness.py
	bash scripts/build-apps.sh test

# Headless QEMU screenshot regression tests against tests/screenshots/*.png.
screenshot-test: $(INITRAMFS)
	bash scripts/test-screenshots.sh
	bash scripts/test-ui-gallery.sh
	bash scripts/test-desktop.sh
	bash scripts/test-terminal.sh
	bash scripts/test-explorer.sh

# Captures and updates committed reference PNGs under tests/screenshots/.
update-screenshots: $(INITRAMFS)
	UPDATE_SCREENSHOT_REFS=1 bash scripts/test-screenshots.sh
	UPDATE_SCREENSHOT_REFS=1 bash scripts/test-ui-gallery.sh

# Runs host unit tests, headless boot test and QEMU integration tests.
test: unit-test $(DISK_IMG)
	bash scripts/boot-test.sh
	bash scripts/test-disk-boot.sh
	bash scripts/test-fsck-ro.sh
	bash scripts/test-orphan-reap.sh
	bash scripts/test-signals.sh
	bash scripts/test-shutdown.sh
	bash scripts/test-kmsg.sh
	bash scripts/test-env.sh
	bash scripts/test-supervisor.sh
	bash scripts/test-consoles.sh
	bash scripts/test-hotplug.sh
	bash scripts/test-time.sh
	bash scripts/test-keymap.sh
	bash scripts/test-dns.sh
	bash scripts/test-firewall.sh
	bash scripts/test-drm.sh
	bash scripts/test-gfx-input.sh
	bash scripts/test-gfxdemo.sh
	bash scripts/test-screenshots.sh
	bash scripts/test-compositor.sh
	bash scripts/test-thirdparty.sh
	bash scripts/test-compositor-service.sh
	bash scripts/test-compositor-gpu.sh
	bash scripts/test-ui-gallery.sh
	bash scripts/test-desktop.sh
	bash scripts/test-terminal.sh
	bash scripts/test-explorer.sh

# Static analysis with GCC's built-in analyzer; any warning fails.
check:
	bash scripts/uapi-headers.sh
	bash scripts/build-mbedtls.sh
	bash scripts/build-text-deps.sh
	bash scripts/build-image-libs.sh
	bash scripts/build-wayland.sh
	bash scripts/gen-wayland-protocols.sh
	bash scripts/build-havoc.sh
	bash scripts/build-mesa.sh
	for f in $(C_SOURCES) $(TEST_SOURCES); do musl-gcc -fanalyzer -Wall -Wextra -Werror -O2 -isystem $(BUILD_DIR)/uapi -isystem $(BUILD_DIR)/mbedtls/include $(WAYLAND_INC) -Iinit -Isrc/shell -Isrc/devd -Isrc/utils -Isrc/net -Isrc/gfx -c "$$f" -o /dev/null || exit 1; done
	for f in $(CXX_SOURCES) $(CXX_TEST_SOURCES); do $(MUSL_CXX) $(CXXFLAGS) -isystem $(BUILD_DIR)/uapi $(TEXT_INC) $(IMAGE_INC) $(WAYLAND_INC) $(XKB_INC) $(MESA_INC) -Isrc/gfx -Isrc/compositor -Isrc/ui -Isrc/desktop -c "$$f" -o /dev/null || exit 1; done

# Removes only what `make` builds; build/bzImage is built outside the repo and kept.
clean:
	rm -f $(BUILD_DIR)/init $(BUILD_DIR)/sh $(BUILD_DIR)/devd $(BUILD_DIR)/dhcpc $(BUILD_DIR)/netd $(BUILD_DIR)/netctl $(BUILD_DIR)/fwctl $(BUILD_DIR)/drmtest $(BUILD_DIR)/inputtest $(BUILD_DIR)/gfxdemo $(BUILD_DIR)/compositor $(BUILD_DIR)/ui-gallery $(BUILD_DIR)/desktop-shell $(BUILD_DIR)/libui.a $(BUILD_DIR)/drm_cursor_test.o $(BUILD_DIR)/gfx_*.o $(UTIL_BINS) $(INITRAMFS) $(DISK_IMG) $(BUILD_DIR)/boot-test.log $(BUILD_DIR)/measure-boot.log $(BUILD_DIR)/test_* $(BUILD_DIR)/test-*
	rm -rf rootfs $(BUILD_DIR)/uapi $(BUILD_DIR)/screenshots $(BUILD_DIR)/protocols $(BUILD_DIR)/comp_obj $(BUILD_DIR)/comp_test_obj $(BUILD_DIR)/ui_obj $(BUILD_DIR)/desktop_obj $(BUILD_DIR)/apps $(BUILD_DIR)/app-sandbox $(BUILD_DIR)/bterm $(BUILD_DIR)/terminal

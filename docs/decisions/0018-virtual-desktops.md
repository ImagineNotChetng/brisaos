# 0018: Virtual desktops in WinLinux 1.0

- **Status:** Accepted
- **Date:** 2026-12-08
- **Roadmap task:** 10.10

## Context

Task 10.10 asks us to decide whether WinLinux 1.0 should ship virtual desktops (multiple workspaces with a Windows 11-inspired Task View) or defer them until after 1.0.

Constraints and existing architecture:

- **Minimal RAM and ~0% idle CPU:** each extra feature must not allocate per-workspace framebuffers or run background polling timers.
- **Wayland compositor and shell protocol:** the compositor already implements `xdg-shell`, `wlr-layer-shell-unstable-v1`, `ext-foreign-toplevel-list-v1`, `ext-session-lock-v1`, and `zwinlinux_shell_v1` ([0013](0013-client-protocol.md)). In fact, `zwinlinux_shell_v1` already carries `workspace_id` in `toplevel_state`, a `move_toplevel_workspace` request, and `task_view` / `workspace_*` hotkey actions.
- **Pinned `wayland-protocols`:** our pinned `wayland-protocols` tree already ships the official staging protocol `ext-workspace-v1` (`staging/ext-workspace/ext-workspace-v1.xml`), so supporting it adds zero new external dependencies.
- **Windows 11-inspired workflow:** Task View (`Win+Tab`), quick desktop creation/switching (`Win+Ctrl+D`, `Win+Ctrl+Left`/`Right`, `Win+Ctrl+F4`), and moving windows between desktops are familiar core parts of the Windows 11 desktop workflow.

## Options considered

1. **Include virtual desktops in 1.0 using `ext-workspace-v1` + `zwinlinux_shell_v1` + Task View.**
   The compositor tags each `xdg_toplevel` with an integer `workspace_id` (defaulting to the active workspace) and filters visibility in `is_surface_visible()` without allocating extra framebuffers or textures. Workspaces are exposed over standard `ext-workspace-v1` (`ext_workspace_manager_v1`, one shared `ext_workspace_group_handle_v1`, and `ext_workspace_handle_v1` per desktop), while `zwinlinux_shell_v1` handles moving toplevels between workspaces and forwarding global hotkeys. `desktop-shell` hosts an on-demand Overlay-layer Task View (`Win+Tab` or taskbar button) and filters taskbar / Alt+Tab entries to the active desktop.
   *Pros:* standard Wayland protocol (`ext-workspace-v1`) usable by third-party bars/tools as well as our shell; zero new dependencies; negligible RAM (~1 KiB for up to 16 workspace records, zero extra render buffers) and 0% idle CPU; delivers the complete Windows 11 desktop workflow (`Win+Tab`, `Win+Ctrl+Arrows/D/F4`).
   *Cons:* moderate implementation scope across compositor visibility/focus, protocol state synchronization, and the Task View overlay; live GPU window thumbnails inside Task View are deferred (Task View renders clean Fluent cards with app icon, title, close button, and Move action).
2. **Defer virtual desktops until after 1.0.**
   Keep every window on a single implicit desktop (`workspace_id = 1`) and leave Task View hidden.
   *Pros:* smallest short-term code surface.
   *Cons:* leaves the Task View slot and workspace fields in `zwinlinux_shell_v1` unused; misses a staple multitasking workflow of the target Windows 11 desktop experience despite the low implementation cost.
3. **Custom WinLinux-only workspace protocol instead of `ext-workspace-v1`.**
   Extend `zwinlinux_shell_v1` with workspace create/remove/activate events and skip `ext-workspace-v1`.
   *Pros:* slightly fewer Wayland objects.
   *Cons:* unnecessary reinvention when `ext-workspace-v1` is already present in `build/wayland/share/wayland-protocols/staging/ext-workspace/`; breaks interoperability with standard Wayland workspace clients.

## Decision

**Include virtual desktops in WinLinux 1.0** (option 1), implemented in the compositor via standard **`ext-workspace-v1`** (one workspace group spanning active outputs, up to 16 workspaces, minimum 1 workspace always retained) paired with `zwinlinux_shell_v1.move_toplevel_workspace` and global workspace hotkeys (`Win+Tab`, `Win+Ctrl+Left`, `Win+Ctrl+Right`, `Win+Ctrl+D`, `Win+Ctrl+F4`).

## Consequences

- The compositor enables `ext-workspace-v1` in `scripts/gen-wayland-protocols.sh` and implements workspace management in `src/compositor/workspace.cpp`.
- Closing a workspace never drops windows: any toplevels on a removed workspace migrate automatically to an adjacent surviving workspace, and the last remaining workspace cannot be removed.
- New toplevel windows open on the currently active workspace; activating a window on another workspace automatically switches to its workspace.
- `desktop-shell` enables the taskbar Task View button, renders an on-demand full-screen `TaskView` overlay on `Win+Tab` or button click, and scopes taskbar running indicators and `Alt+Tab` to the active workspace.
- Live bitmap window thumbnails inside Task View cards are out of scope for 10.10 (cards show app icon, window title, close action, and move-to-desktop action); thumbnails can be added later via buffer capture without changing the protocol.

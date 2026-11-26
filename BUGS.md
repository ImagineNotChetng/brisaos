# Known and Resolved Bugs

Bugs discovered during WinLinux development and testing.

## BUG-001: Missing command in `PATH` returned exit code 126 instead of 127 when a `PATH` directory returned `EACCES`/`ENOTDIR`

- **Found in:** Phase 3 (`3.4`), `tests/test_shell_exec.c` (`test_exec_external_status`) on WSL
- **Symptom:** Running a non-existent command (`definitely_missing_winlinux_cmd`) returned `126` (`[ERR] Permission denied`) instead of `127` (`[ERR] Command not found`).
- **Cause:** `check_executable()` in `src/shell/exec.c` treated `stat()` failures with `EACCES` or `ENOTDIR` during `PATH` traversal as if the target binary existed without execute permissions. On WSL, `PATH` contains Windows directories where `stat()` can return `EACCES`.
- **Fix:** Only treat `S_ISDIR` or `access(..., X_OK)` failure after a successful `stat()` (or `EACCES` on an explicit `/`-containing path) as exit code `126`; skip inaccessible/non-directory `PATH` entries so missing commands return `127`.
- **Status:** Fixed (`3.4`)

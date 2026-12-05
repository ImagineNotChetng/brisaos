#include "fstab.h"
#include "persistlog.h"
#include "rootdev.h"
#include "rtc.h"
#include "service.h"
#include "zram.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static int tests_run = 0;

#define RUN_TEST(fn)                                                                               \
    do {                                                                                           \
        fn();                                                                                      \
        tests_run++;                                                                               \
        printf("[PASS] %s\n", #fn);                                                                \
    } while (0)

/* Writes text content to dir/name. */
static void write_unit(const char *dir, const char *name, const char *content) {
    char path[512];
    int n = snprintf(path, sizeof(path), "%s/%s", dir, name);
    assert(n > 0 && (size_t)n < sizeof(path));

    FILE *f = fopen(path, "w");
    assert(f != NULL);
    fputs(content, f);
    fclose(f);
}

/* Produces a real kernel waitpid() status for exit_code or fatal signal sig. */
static int real_wait_status(int exit_code, int sig) {
    pid_t pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        if (sig != 0) {
            raise(sig);
        }
        _exit(exit_code);
    }
    int status = 0;
    pid_t waited = waitpid(pid, &status, 0);
    assert(waited == pid);
    return status;
}

static void test_parse_valid_and_defaults(void) {
    char tmpdir[] = "/tmp/winlinux_unit_XXXXXX";
    assert(mkdtemp(tmpdir) != NULL);

    write_unit(tmpdir, "alpha.conf",
               "# comment\n"
               "\n"
               "  exec = /bin/sh -i  \n"
               "tty = /dev/tty2\n"
               "restart = on-failure\n"
               "after = syslog  udevd \n");

    char path[512];
    snprintf(path, sizeof(path), "%s/alpha.conf", tmpdir);
    struct service_def def;
    assert(service_parse_file(path, &def) == 0);
    assert(strcmp(def.name, "alpha") == 0);
    assert(strcmp(def.exec, "/bin/sh -i") == 0);
    assert(strcmp(def.tty, "/dev/tty2") == 0);
    assert(def.restart == RESTART_ON_FAILURE);
    assert(def.after_count == 2);
    assert(strcmp(def.after[0], "syslog") == 0);
    assert(strcmp(def.after[1], "udevd") == 0);

    /* Explicit name override and default restart=always */
    write_unit(tmpdir, "beta.conf", "name=custom_beta\nexec=/bin/worker\n");
    snprintf(path, sizeof(path), "%s/beta.conf", tmpdir);
    assert(service_parse_file(path, &def) == 0);
    assert(strcmp(def.name, "custom_beta") == 0);
    assert(def.restart == RESTART_ALWAYS);
    assert(def.condition == COND_ALWAYS);
    assert(def.tty[0] == '\0');
    assert(def.after_count == 0);

    /* Explicit condition=graphics and condition=text */
    write_unit(tmpdir, "gfx.conf",
               "exec=/bin/compositor -R\n"
               "tty=/dev/tty1\n"
               "condition=graphics\n");
    snprintf(path, sizeof(path), "%s/gfx.conf", tmpdir);
    assert(service_parse_file(path, &def) == 0);
    assert(def.condition == COND_GRAPHICS);
    unlink(path);

    write_unit(tmpdir, "txt.conf",
               "exec=/bin/sh\n"
               "tty=/dev/tty1\n"
               "condition=text\n");
    snprintf(path, sizeof(path), "%s/txt.conf", tmpdir);
    assert(service_parse_file(path, &def) == 0);
    assert(def.condition == COND_TEXT);
    unlink(path);

    write_unit(tmpdir, "any.conf", "exec=/bin/sh\ncondition=always\n");
    snprintf(path, sizeof(path), "%s/any.conf", tmpdir);
    assert(service_parse_file(path, &def) == 0);
    assert(def.condition == COND_ALWAYS);
    unlink(path);

    snprintf(path, sizeof(path), "%s/alpha.conf", tmpdir);
    unlink(path);
    snprintf(path, sizeof(path), "%s/beta.conf", tmpdir);
    unlink(path);
    rmdir(tmpdir);
}

static void test_parse_invalid_cases(void) {
    char tmpdir[] = "/tmp/winlinux_unit_XXXXXX";
    assert(mkdtemp(tmpdir) != NULL);

    char path[512];
    struct service_def def;

    /* Missing file */
    snprintf(path, sizeof(path), "%s/missing.conf", tmpdir);
    assert(service_parse_file(path, &def) == -1);

    /* Missing exec */
    write_unit(tmpdir, "noexec.conf", "tty=/dev/tty1\nrestart=always\n");
    snprintf(path, sizeof(path), "%s/noexec.conf", tmpdir);
    assert(service_parse_file(path, &def) == -1);
    unlink(path);

    /* Invalid restart policy */
    write_unit(tmpdir, "badrestart.conf", "exec=/bin/sh\nrestart=sometimes\n");
    snprintf(path, sizeof(path), "%s/badrestart.conf", tmpdir);
    assert(service_parse_file(path, &def) == -1);
    unlink(path);

    /* Invalid condition value */
    write_unit(tmpdir, "badcond.conf", "exec=/bin/sh\ncondition=maybe\n");
    snprintf(path, sizeof(path), "%s/badcond.conf", tmpdir);
    assert(service_parse_file(path, &def) == -1);
    unlink(path);

    /* Unknown key */
    write_unit(tmpdir, "badkey.conf", "exec=/bin/sh\nunknown=1\n");
    snprintf(path, sizeof(path), "%s/badkey.conf", tmpdir);
    assert(service_parse_file(path, &def) == -1);
    unlink(path);

    /* Malformed line without '=' */
    write_unit(tmpdir, "noeq.conf", "exec=/bin/sh\njust_a_token\n");
    snprintf(path, sizeof(path), "%s/noeq.conf", tmpdir);
    assert(service_parse_file(path, &def) == -1);
    unlink(path);

    rmdir(tmpdir);
}

static void test_load_dir_sorting_and_filtering(void) {
    char tmpdir[] = "/tmp/winlinux_unit_XXXXXX";
    assert(mkdtemp(tmpdir) != NULL);

    write_unit(tmpdir, "z_svc.conf", "exec=/bin/z\n");
    write_unit(tmpdir, "a_svc.conf", "exec=/bin/a\n");
    write_unit(tmpdir, "broken.conf", "restart=always\n");
    write_unit(tmpdir, "ignore.txt", "exec=/bin/ignored\n");

    struct service_runtime list[SVC_MAX_SERVICES];
    size_t count = 0;
    assert(service_load_dir(tmpdir, list, SVC_MAX_SERVICES, &count) == 0);
    assert(count == 2);
    assert(strcmp(list[0].def.name, "a_svc") == 0);
    assert(strcmp(list[1].def.name, "z_svc") == 0);
    assert(list[0].state == SVC_STOPPED);
    assert(list[0].pid == -1);

    char path[512];
    const char *files[] = {"z_svc.conf", "a_svc.conf", "broken.conf", "ignore.txt"};
    for (size_t i = 0; i < 4; i++) {
        snprintf(path, sizeof(path), "%s/%s", tmpdir, files[i]);
        unlink(path);
    }
    rmdir(tmpdir);

    assert(service_load_dir("/nonexistent_winlinux_dir", list, SVC_MAX_SERVICES, &count) == -1);
    assert(count == 0);
}

static void test_split_args(void) {
    char buf[128];
    char *argv[8];

    int argc = service_split_args("  /bin/sh   -i  --login ", buf, sizeof(buf), argv, 8);
    assert(argc == 3);
    assert(strcmp(argv[0], "/bin/sh") == 0);
    assert(strcmp(argv[1], "-i") == 0);
    assert(strcmp(argv[2], "--login") == 0);
    assert(argv[3] == NULL);

    assert(service_split_args("   ", buf, sizeof(buf), argv, 8) == -1);
    assert(service_split_args("/bin/a b c", buf, sizeof(buf), argv, 3) == -1);
}

static void test_dependencies_and_cycles(void) {
    struct service_runtime list[3];
    memset(list, 0, sizeof(list));

    snprintf(list[0].def.name, SVC_NAME_MAX, "db");
    snprintf(list[1].def.name, SVC_NAME_MAX, "api");
    snprintf(list[1].def.after[0], SVC_NAME_MAX, "db");
    list[1].def.after_count = 1;
    snprintf(list[2].def.name, SVC_NAME_MAX, "web");
    snprintf(list[2].def.after[0], SVC_NAME_MAX, "api");
    snprintf(list[2].def.after[1], SVC_NAME_MAX, "missing_optional");
    list[2].def.after_count = 2;

    assert(service_has_cycle(list, 3) == 0);
    assert(service_deps_ready(list, 3, 0) == 1);
    assert(service_deps_ready(list, 3, 1) == 0);

    list[0].state = SVC_RUNNING;
    assert(service_deps_ready(list, 3, 1) == 1);
    assert(service_deps_ready(list, 3, 2) == 0);

    list[1].state = SVC_DONE;
    assert(service_deps_ready(list, 3, 2) == 1);

    /* Introduce cycle db -> web -> api -> db */
    snprintf(list[0].def.after[0], SVC_NAME_MAX, "web");
    list[0].def.after_count = 1;
    assert(service_has_cycle(list, 3) == 1);
}

static void test_service_conditions(void) {
    assert(service_condition_matches(COND_ALWAYS, 0) == 1);
    assert(service_condition_matches(COND_ALWAYS, 1) == 1);
    assert(service_condition_matches(COND_GRAPHICS, 0) == 0);
    assert(service_condition_matches(COND_GRAPHICS, 1) == 1);
    assert(service_condition_matches(COND_TEXT, 0) == 1);
    assert(service_condition_matches(COND_TEXT, 1) == 0);
    assert(service_condition_matches((enum service_condition)99, 1) == 0);
}

static void test_restart_policy_and_backoff(void) {
    int st_ok = real_wait_status(0, 0);
    int st_err = real_wait_status(2, 0);
    int st_sig = real_wait_status(0, SIGKILL);

    assert(service_should_restart(RESTART_ALWAYS, st_ok) == 1);
    assert(service_should_restart(RESTART_ALWAYS, st_err) == 1);
    assert(service_should_restart(RESTART_ALWAYS, st_sig) == 1);

    assert(service_should_restart(RESTART_ON_FAILURE, st_ok) == 0);
    assert(service_should_restart(RESTART_ON_FAILURE, st_err) == 1);
    assert(service_should_restart(RESTART_ON_FAILURE, st_sig) == 1);

    assert(service_should_restart(RESTART_NEVER, st_ok) == 0);
    assert(service_should_restart(RESTART_NEVER, st_err) == 0);
    assert(service_should_restart(RESTART_NEVER, st_sig) == 0);

    /* Exponential backoff on repeated fast crashes (< SVC_STABLE_UPTIME_MS). */
    assert(service_next_backoff_ms(0, 100) == 1000);
    assert(service_next_backoff_ms(1000, 100) == 2000);
    assert(service_next_backoff_ms(2000, 100) == 4000);
    assert(service_next_backoff_ms(4000, 100) == 8000);
    assert(service_next_backoff_ms(8000, 100) == 16000);
    assert(service_next_backoff_ms(16000, 100) == 30000);
    assert(service_next_backoff_ms(30000, 100) == 30000);

    /* Stable uptime resets backoff back to minimum. */
    assert(service_next_backoff_ms(16000, SVC_STABLE_UPTIME_MS) == SVC_BACKOFF_MIN_MS);

    /* service_on_exit & service_next_wakeup_ms */
    struct service_runtime svcs[2];
    memset(svcs, 0, sizeof(svcs));
    svcs[0].def.restart = RESTART_ALWAYS;
    svcs[0].state = SVC_RUNNING;
    svcs[0].pid = 100;
    svcs[0].started_at_ms = 5000;

    svcs[1].def.restart = RESTART_ON_FAILURE;
    svcs[1].state = SVC_RUNNING;
    svcs[1].pid = 101;
    svcs[1].started_at_ms = 5000;

    service_on_exit(&svcs[0], st_err, 5200);
    assert(svcs[0].state == SVC_BACKOFF);
    assert(svcs[0].pid == -1);
    assert(svcs[0].backoff_ms == 1000);
    assert(svcs[0].next_start_ms == 6200);
    assert(svcs[0].restart_count == 1);

    service_on_exit(&svcs[1], st_ok, 5500);
    assert(svcs[1].state == SVC_DONE);
    assert(svcs[1].pid == -1);

    assert(service_next_wakeup_ms(svcs, 2) == 6200);
    svcs[0].state = SVC_RUNNING;
    assert(service_next_wakeup_ms(svcs, 2) == -1);
}

static void test_cmdline_and_ext4_super(void) {
    char root[128];

    assert(cmdline_get_root("console=ttyS0 quiet", root, sizeof(root)) == 0);
    assert(cmdline_get_root("console=ttyS0 root=LABEL=winlinux-root rw", root, sizeof(root)) == 1);
    assert(strcmp(root, "LABEL=winlinux-root") == 0);
    assert(cmdline_get_root("root=UUID=49a8d8e6-7c3b-4d21-9b1f-100000000001", root, sizeof(root)) == 1);
    assert(strcmp(root, "UUID=49a8d8e6-7c3b-4d21-9b1f-100000000001") == 0);
    assert(cmdline_get_root("root=LABEL=too_long", root, 8) == -1);

    char tmpfile[] = "/tmp/winlinux_ext4_XXXXXX";
    int fd = mkstemp(tmpfile);
    assert(fd >= 0);

    unsigned char img[2048];
    memset(img, 0, sizeof(img));
    img[1024 + 0x38] = 0x53;
    img[1024 + 0x39] = 0xEF;
    const unsigned char raw_uuid[16] = {
        0x49, 0xa8, 0xd8, 0xe6, 0x7c, 0x3b, 0x4d, 0x21,
        0x9b, 0x1f, 0x10, 0x00, 0x00, 0x00, 0x00, 0x01
    };
    memcpy(img + 1024 + 0x68, raw_uuid, 16);
    memcpy(img + 1024 + 0x78, "winlinux-root", 13);
    assert(write(fd, img, sizeof(img)) == (ssize_t)sizeof(img));

    char uuid[37];
    char label[17];
    assert(ext4_read_super_ids(fd, uuid, label) == 0);
    assert(strcmp(uuid, "49a8d8e6-7c3b-4d21-9b1f-100000000001") == 0);
    assert(strcmp(label, "winlinux-root") == 0);

    /* Corrupt magic should be rejected. */
    img[1024 + 0x38] = 0x00;
    assert(lseek(fd, 0, SEEK_SET) == 0);
    assert(write(fd, img, sizeof(img)) == (ssize_t)sizeof(img));
    assert(ext4_read_super_ids(fd, uuid, label) == -1);

    close(fd);
    unlink(tmpfile);
}

static void test_cmdline_flag_and_fsck_status(void) {
    assert(cmdline_has_flag("console=ttyS0 root=LABEL=winlinux-root rw", "rw") == 1);
    assert(cmdline_has_flag("console=ttyS0 ro", "ro") == 1);
    assert(cmdline_has_flag("console=ttyS0 root=LABEL=ro", "ro") == 0);
    assert(cmdline_has_flag("", "ro") == 0);

    assert(fsck_interpret_status(real_wait_status(0, 0)) == FSCK_OK);
    assert(fsck_interpret_status(real_wait_status(1, 0)) == FSCK_REPAIRED);
    assert(fsck_interpret_status(real_wait_status(2, 0)) == FSCK_REPAIRED);
    assert(fsck_interpret_status(real_wait_status(4, 0)) == FSCK_FAILED);
    assert(fsck_interpret_status(real_wait_status(8, 0)) == FSCK_FAILED);
    assert(fsck_interpret_status(real_wait_status(127, 0)) == FSCK_FAILED);
    assert(fsck_interpret_status(real_wait_status(0, SIGKILL)) == FSCK_FAILED);
}

static void test_fstab_parse_and_options(void) {
    char tmpfile[] = "/tmp/winlinux_fstab_XXXXXX";
    int fd = mkstemp(tmpfile);
    assert(fd >= 0);

    const char *sample =
        "# comment line\n"
        "\n"
        "tmpfs /tmp tmpfs nosuid,nodev,mode=1777 0 0\n"
        "/dev/vda1 /boot/efi vfat defaults,nofail,ro\n";
    assert(write(fd, sample, strlen(sample)) == (ssize_t)strlen(sample));
    close(fd);

    struct fstab_entry entries[8];
    size_t count = 0;
    assert(fstab_parse_file(tmpfile, entries, 8, &count) == 0);
    assert(count == 2);
    assert(strcmp(entries[0].fs_spec, "tmpfs") == 0);
    assert(strcmp(entries[0].mountpoint, "/tmp") == 0);
    assert(strcmp(entries[0].fstype, "tmpfs") == 0);
    assert(strcmp(entries[1].mountpoint, "/boot/efi") == 0);
    assert(entries[1].dump == 0 && entries[1].pass == 0);

    unsigned long flags = 0;
    char data[128];
    int nofail = 0;
    fstab_parse_options(entries[0].options, &flags, data, sizeof(data), &nofail);
    assert((flags & (MS_NOSUID | MS_NODEV)) == (MS_NOSUID | MS_NODEV));
    assert(strcmp(data, "mode=1777") == 0);
    assert(nofail == 0);

    fstab_parse_options(entries[1].options, &flags, data, sizeof(data), &nofail);
    assert((flags & MS_RDONLY) != 0);
    assert(data[0] == '\0');
    assert(nofail == 1);

    /* Malformed line (< 4 tokens) should fail cleanly. */
    FILE *f = fopen(tmpfile, "w");
    assert(f != NULL);
    fputs("tmpfs /tmp\n", f);
    fclose(f);
    assert(fstab_parse_file(tmpfile, entries, 8, &count) == -1);

    unlink(tmpfile);
}

static void test_persistlog_rotation(void) {
    char tmpdir[] = "/tmp/winlinux_log_XXXXXX";
    assert(mkdtemp(tmpdir) != NULL);

    char path[512];
    snprintf(path, sizeof(path), "%s/app.log", tmpdir);

    /* Small write (< 64 bytes) should append without rotating. */
    int fd = persistlog_open_append(path, 64, 3);
    assert(fd >= 0);
    assert(write(fd, "boot1\n", 6) == 6);
    close(fd);

    char r1[520], r2[520], r3[520], r4[520];
    snprintf(r1, sizeof(r1), "%s.1", path);
    snprintf(r2, sizeof(r2), "%s.2", path);
    snprintf(r3, sizeof(r3), "%s.3", path);
    snprintf(r4, sizeof(r4), "%s.4", path);
    assert(access(r1, F_OK) != 0);

    /* Exceed threshold across 4 rotations; keep_count=3 caps at .3. */
    for (int i = 0; i < 4; i++) {
        fd = persistlog_open_append(path, 64, 3);
        assert(fd >= 0);
        char block[80];
        memset(block, 'A' + i, sizeof(block));
        assert(write(fd, block, sizeof(block)) == (ssize_t)sizeof(block));
        close(fd);
    }

    assert(access(r1, F_OK) == 0);
    assert(access(r2, F_OK) == 0);
    assert(access(r3, F_OK) == 0);
    assert(access(r4, F_OK) != 0);

    unlink(path);
    unlink(r1);
    unlink(r2);
    unlink(r3);
    rmdir(tmpdir);
}

static void test_zram_calc_and_header(void) {
    assert(zram_calc_disksize(0) == 128ULL * 1024ULL * 1024ULL);
    assert(zram_calc_disksize(64ULL * 1024ULL) == 64ULL * 1024ULL * 1024ULL);
    assert(zram_calc_disksize(512ULL * 1024ULL) == 256ULL * 1024ULL * 1024ULL);
    assert(zram_calc_disksize(4096ULL * 1024ULL) == 512ULL * 1024ULL * 1024ULL);

    char tmpfile[] = "/tmp/winlinux_swap_XXXXXX";
    int fd = mkstemp(tmpfile);
    assert(fd >= 0);

    unsigned long long sz = 64ULL * 1024ULL * 1024ULL;
    assert(zram_write_swap_header(fd, sz, 4096) == 0);

    unsigned char page[4096];
    assert(lseek(fd, 0, SEEK_SET) == 0);
    assert(read(fd, page, sizeof(page)) == (ssize_t)sizeof(page));
    assert(memcmp(page + 4086, "SWAPSPACE2", 10) == 0);
    unsigned int ver = 0;
    unsigned int last_pg = 0;
    memcpy(&ver, page + 1024, sizeof(ver));
    memcpy(&last_pg, page + 1028, sizeof(last_pg));
    assert(ver == 1);
    assert(last_pg == (unsigned int)((sz / 4096ULL) - 1ULL));

    close(fd);
    unlink(tmpfile);
}

static void test_rtc_to_epoch(void) {
    struct rtc_time rt;
    time_t t = 0;

    memset(&rt, 0, sizeof(rt));
    rt.tm_year = 70;
    rt.tm_mday = 1;
    assert(rtc_to_epoch(&rt, &t) == 0 && t == 0);

    /* 2031-06-15 10:00:00 UTC */
    rt.tm_year = 131;
    rt.tm_mon = 5;
    rt.tm_mday = 15;
    rt.tm_hour = 10;
    assert(rtc_to_epoch(&rt, &t) == 0 && t == 1939284000);

    /* Leap day exists in 2028 but not in 2027. */
    rt.tm_year = 128;
    rt.tm_mon = 1;
    rt.tm_mday = 29;
    rt.tm_hour = 0;
    assert(rtc_to_epoch(&rt, &t) == 0);
    rt.tm_year = 127;
    assert(rtc_to_epoch(&rt, &t) == -1);

    /* Out-of-range fields from an unset or corrupt clock are rejected. */
    rt.tm_year = 69;
    rt.tm_mday = 1;
    assert(rtc_to_epoch(&rt, &t) == -1);
    rt.tm_year = 126;
    rt.tm_mon = 12;
    assert(rtc_to_epoch(&rt, &t) == -1);
    rt.tm_mon = 0;
    rt.tm_hour = 24;
    assert(rtc_to_epoch(&rt, &t) == -1);
    rt.tm_hour = 0;
    rt.tm_mday = 0;
    assert(rtc_to_epoch(&rt, &t) == -1);
}

int main(void) {
    RUN_TEST(test_rtc_to_epoch);
    RUN_TEST(test_parse_valid_and_defaults);
    RUN_TEST(test_parse_invalid_cases);
    RUN_TEST(test_load_dir_sorting_and_filtering);
    RUN_TEST(test_split_args);
    RUN_TEST(test_dependencies_and_cycles);
    RUN_TEST(test_service_conditions);
    RUN_TEST(test_restart_policy_and_backoff);
    RUN_TEST(test_cmdline_and_ext4_super);
    RUN_TEST(test_cmdline_flag_and_fsck_status);
    RUN_TEST(test_fstab_parse_and_options);
    RUN_TEST(test_persistlog_rotation);
    RUN_TEST(test_zram_calc_and_header);

    printf("All %d init unit tests passed.\n", tests_run);
    return 0;
}

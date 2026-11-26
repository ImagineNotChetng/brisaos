#define _GNU_SOURCE

#include "blkprobe.h"
#include "rules.h"
#include "uevent.h"

#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int tests_run = 0;

#define RUN_TEST(fn)                                                                               \
    do {                                                                                           \
        fn();                                                                                      \
        tests_run++;                                                                               \
        printf("[PASS] %s\n", #fn);                                                                \
    } while (0)

static void test_uevent_parse(void) {
    static const char msg[] = "add@/devices/pci0000:00/usb1/1-1/host0/block/sda\0"
                              "ACTION=add\0DEVPATH=/devices/pci0000:00/usb1/1-1/host0/block/sda\0"
                              "SUBSYSTEM=block\0MAJOR=8\0MINOR=0\0DEVNAME=sda\0DEVTYPE=disk\0"
                              "SEQNUM=1234\0";
    struct uevent ev;
    assert(uevent_parse(msg, sizeof(msg) - 1, &ev) == 0);
    assert(strcmp(ev.action, "add") == 0);
    assert(strcmp(ev.subsystem, "block") == 0);
    assert(strcmp(ev.devname, "sda") == 0);
    assert(strcmp(ev.devtype, "disk") == 0);
    assert(ev.major == 8 && ev.minor == 0);
    assert(ev.synthetic == 0);
    assert(ev.modalias[0] == '\0');

    static const char synth[] = "add@/devices/platform/i8042\0ACTION=add\0"
                                "DEVPATH=/devices/platform/i8042\0SUBSYSTEM=platform\0"
                                "MODALIAS=platform:i8042\0SYNTH_UUID=0\0";
    assert(uevent_parse(synth, sizeof(synth) - 1, &ev) == 0);
    assert(ev.synthetic == 1);
    assert(strcmp(ev.modalias, "platform:i8042") == 0);
    assert(ev.major == -1 && ev.devname[0] == '\0');

    static const char udev[] = "libudev\0ACTION=add\0DEVPATH=/x\0";
    assert(uevent_parse(udev, sizeof(udev) - 1, &ev) == -1);
    static const char no_action[] = "add@/x\0DEVPATH=/x\0";
    assert(uevent_parse(no_action, sizeof(no_action) - 1, &ev) == -1);
}

static void test_rules(void) {
    struct dev_rule r;
    assert(rules_parse_line("# comment\n", &r) == 0);
    assert(rules_parse_line("   \n", &r) == 0);
    assert(rules_parse_line("rtc0 0:0 0644 rtc\n", &r) == 1);
    assert(strcmp(r.pattern, "rtc0") == 0 && r.mode == 0644 && strcmp(r.symlink, "rtc") == 0);
    assert(rules_parse_line("input/* 0:13 0640\n", &r) == 1);
    assert(r.gid == 13 && r.symlink[0] == '\0');
    assert(rules_parse_line("sd* 0 0660\n", &r) == -1);
    assert(rules_parse_line("sd* 0:0 0999\n", &r) == -1);
    assert(rules_parse_line("sd* 0:0 0660 /etc/passwd\n", &r) == -1);
    assert(rules_parse_line("sd* 0:0 0660 ../x\n", &r) == -1);
    assert(rules_parse_line("sd* 0:0 0660 a b\n", &r) == -1);

    struct dev_rule list[3];
    assert(rules_parse_line("input/event* 0:0 0600\n", &list[0]) == 1);
    assert(rules_parse_line("input/* 0:0 0640\n", &list[1]) == 1);
    assert(rules_parse_line("sd* 0:6 0660\n", &list[2]) == 1);
    assert(rules_match(list, 3, "input/event3") == &list[0]);
    assert(rules_match(list, 3, "input/mice") == &list[1]);
    assert(rules_match(list, 3, "sda1") == &list[2]);
    assert(rules_match(list, 3, "tty1") == NULL);
    /* FNM_PATHNAME: '*' must not cross directories. */
    assert(rules_match(list, 3, "sdx/inner") == NULL);
}

/* Writes len bytes of buf at offset 0 of a fresh temporary file and returns its fd. */
static int temp_image(const unsigned char *buf, size_t len) {
    char path[] = "/tmp/winlinux_devd_XXXXXX";
    int fd = mkstemp(path);
    assert(fd >= 0);
    unlink(path);
    assert(write(fd, buf, len) == (ssize_t)len);
    return fd;
}

static void test_blkprobe(void) {
    static unsigned char img[4096];
    struct blk_info info;

    memset(img, 0, sizeof(img));
    img[1024 + 0x38] = 0x53;
    img[1024 + 0x39] = 0xEF;
    for (int i = 0; i < 16; i++) {
        img[1024 + 0x68 + i] = (unsigned char)(0x10 + i);
    }
    memcpy(img + 1024 + 0x78, "WLUSB", 5);
    int fd = temp_image(img, sizeof(img));
    assert(blkprobe_fd(fd, &info) == 0);
    close(fd);
    assert(strcmp(info.fstype, "ext4") == 0);
    assert(strcmp(info.label, "WLUSB") == 0);
    assert(strcmp(info.uuid, "10111213-1415-1617-1819-1a1b1c1d1e1f") == 0);

    memset(img, 0, sizeof(img));
    memcpy(img + 82, "FAT32   ", 8);
    img[67] = 0x78;
    img[68] = 0x56;
    img[69] = 0x34;
    img[70] = 0x12;
    memcpy(img + 71, "MY STICK   ", 11);
    img[510] = 0x55;
    img[511] = 0xAA;
    fd = temp_image(img, sizeof(img));
    assert(blkprobe_fd(fd, &info) == 0);
    close(fd);
    assert(strcmp(info.fstype, "vfat") == 0);
    assert(strcmp(info.uuid, "1234-5678") == 0);
    assert(strcmp(info.label, "MY STICK") == 0);

    memset(img, 0, sizeof(img));
    memcpy(img + 54, "FAT16   ", 8);
    memcpy(img + 43, "NO NAME    ", 11);
    img[510] = 0x55;
    img[511] = 0xAA;
    fd = temp_image(img, sizeof(img));
    assert(blkprobe_fd(fd, &info) == 0);
    close(fd);
    assert(info.label[0] == '\0');

    /* An MBR partition table alone is not a filesystem. */
    memset(img, 0, sizeof(img));
    img[510] = 0x55;
    img[511] = 0xAA;
    fd = temp_image(img, sizeof(img));
    assert(blkprobe_fd(fd, &info) == -1);
    close(fd);

    char name[32];
    assert(blkprobe_safe_name("MY STICK", name, sizeof(name)) == 8);
    assert(strcmp(name, "MY_STICK") == 0);
    assert(blkprobe_safe_name("a/b", name, sizeof(name)) == 3 && strcmp(name, "a_b") == 0);
    assert(blkprobe_safe_name("..", name, sizeof(name)) == 0);
    assert(blkprobe_safe_name("", name, sizeof(name)) == 0);
}

int main(void) {
    RUN_TEST(test_uevent_parse);
    RUN_TEST(test_rules);
    RUN_TEST(test_blkprobe);
    printf("All %d devd unit tests passed.\n", tests_run);
    return 0;
}

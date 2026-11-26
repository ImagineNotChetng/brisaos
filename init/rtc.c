#define _GNU_SOURCE

#include "rtc.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

int rtc_to_epoch(const struct rtc_time *rt, time_t *out) {
    if (rt->tm_year < 70 || rt->tm_year > 1100 || rt->tm_mon < 0 || rt->tm_mon > 11 ||
        rt->tm_mday < 1 || rt->tm_mday > 31 || rt->tm_hour < 0 || rt->tm_hour > 23 ||
        rt->tm_min < 0 || rt->tm_min > 59 || rt->tm_sec < 0 || rt->tm_sec > 60) {
        return -1;
    }

    struct tm tm;
    memset(&tm, 0, sizeof(tm));
    tm.tm_year = rt->tm_year;
    tm.tm_mon = rt->tm_mon;
    tm.tm_mday = rt->tm_mday;
    tm.tm_hour = rt->tm_hour;
    tm.tm_min = rt->tm_min;
    tm.tm_sec = rt->tm_sec;
    time_t t = timegm(&tm);
    if (t == (time_t)-1 || tm.tm_mday != rt->tm_mday) {
        return -1; /* e.g. February 30th was normalised to March */
    }
    *out = t;
    return 0;
}

int rtc_set_system_clock(const char *rtc_dev, time_t *out) {
    int fd = open(rtc_dev, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return -1;
    }
    struct rtc_time rt;
    memset(&rt, 0, sizeof(rt));
    int rc = ioctl(fd, RTC_RD_TIME, &rt);
    int saved = errno;
    close(fd);
    if (rc < 0) {
        errno = saved;
        return -1;
    }

    time_t t;
    if (rtc_to_epoch(&rt, &t) < 0) {
        errno = EINVAL;
        return -1;
    }
    struct timespec ts = {.tv_sec = t, .tv_nsec = 0};
    if (clock_settime(CLOCK_REALTIME, &ts) < 0) {
        return -1;
    }
    *out = t;
    return 0;
}

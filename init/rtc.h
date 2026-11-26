#ifndef WINLINUX_RTC_H
#define WINLINUX_RTC_H

#include <linux/rtc.h>
#include <time.h>

/* Converts an RTC reading (kept in UTC) to seconds since the epoch.
 * Returns 0 on success, -1 if a field is out of range (e.g. an unset or corrupt clock).
 */
int rtc_to_epoch(const struct rtc_time *rt, time_t *out);

/* Reads the hardware clock from rtc_dev and sets CLOCK_REALTIME from it.
 * Returns 0 on success and stores the time in *out, -1 on failure (errno set).
 */
int rtc_set_system_clock(const char *rtc_dev, time_t *out);

#endif

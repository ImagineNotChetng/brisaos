#ifndef WINLINUX_SERVICE_H
#define WINLINUX_SERVICE_H

#include <stddef.h>
#include <sys/types.h>

#define SVC_MAX_SERVICES     32
#define SVC_NAME_MAX         64
#define SVC_EXEC_MAX         256
#define SVC_TTY_MAX          64
#define SVC_DEPS_MAX         8
#define SVC_ARGS_MAX         16

#define SVC_BACKOFF_MIN_MS   1000
#define SVC_BACKOFF_MAX_MS   30000
#define SVC_STABLE_UPTIME_MS 10000

enum restart_policy {
    RESTART_ALWAYS = 0,
    RESTART_ON_FAILURE = 1,
    RESTART_NEVER = 2,
};

enum service_condition {
    COND_ALWAYS = 0,
    COND_GRAPHICS = 1,
    COND_TEXT = 2,
};

enum service_state {
    SVC_STOPPED = 0,
    SVC_RUNNING = 1,
    SVC_BACKOFF = 2,
    SVC_DONE = 3,
};

struct service_def {
    char name[SVC_NAME_MAX];
    char exec[SVC_EXEC_MAX];
    char tty[SVC_TTY_MAX];
    char after[SVC_DEPS_MAX][SVC_NAME_MAX];
    size_t after_count;
    enum restart_policy restart;
    enum service_condition condition;
};

struct service_runtime {
    struct service_def def;
    enum service_state state;
    pid_t pid;
    int last_status;
    long long started_at_ms;
    long long next_start_ms;
    int backoff_ms;
    int restart_count;
};

/* Parses a single .conf unit file into a service definition. Returns 0 on success, -1 on error. */
int service_parse_file(const char *path, struct service_def *out);

/* Loads all valid *.conf unit files from dirpath, sorted deterministically by name. */
int service_load_dir(const char *dirpath, struct service_runtime *list, size_t max_count,
                     size_t *out_count);

/* Splits an exec command line into argv tokens inside buf. Returns argc or -1 on error. */
int service_split_args(const char *exec_line, char *buf, size_t buf_size, char *argv[],
                       size_t max_args);

/* Returns 1 if all declared after= dependencies of list[idx] have already started. */
int service_deps_ready(const struct service_runtime *list, size_t count, size_t idx);

/* Returns 1 if service dependencies contain a cycle, 0 otherwise. */
int service_has_cycle(const struct service_runtime *list, size_t count);

/* Returns 1 if a service's boot condition is satisfied for the current graphics state. */
int service_condition_matches(enum service_condition cond, int graphics_available);

/* Returns 1 if a service with the given policy should restart after wait_status. */
int service_should_restart(enum restart_policy policy, int wait_status);

/* Computes the next exponential backoff delay in milliseconds based on prior uptime. */
int service_next_backoff_ms(int current_backoff_ms, long long uptime_ms);

/* Updates service runtime state after process termination at now_ms. */
void service_on_exit(struct service_runtime *svc, int wait_status, long long now_ms);

/* Returns the earliest wakeup timestamp in ms among SVC_BACKOFF services, or -1 if none. */
long long service_next_wakeup_ms(const struct service_runtime *list, size_t count);

#endif

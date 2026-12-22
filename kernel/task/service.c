/* Kernel-hosted service manager (F2).
 *
 * Configuration is read from /persist/services.conf on the writable NovaT
 * Btrfs data volume. Each configured service runs as an ordinary ring-3 task
 * whose stdout/stderr (fd 1 and 2) is redirected to /persist/log/<name>.log.
 * Configuration, logging, or startup failures never prevent the recovery
 * shell from running. */

#include <task/service.h>
#include <task/task.h>
#include <task/signal.h>
#include <fs/vfs.h>
#include <fs/btrfs.h>
#include <exec/elf.h>
#include <drivers/console.h>
#include <drivers/serial.h>
#include <mm/heap.h>
#include <lib/string.h>
#include <stddef.h>

#define SERVICE_MAX            4
#define SERVICE_NAME_MAX       32
#define SERVICE_PATH_MAX       128
#define SERVICE_ARGS_MAX       4
#define SERVICE_ARG_MAX        64
#define SERVICE_CONFIG_PATH    "/persist/services.conf"
#define SERVICE_LOG_DIR        "/persist/log"
#define SERVICE_CONFIG_BYTES   4096
#define SERVICE_LOG_PATH_MAX   96

typedef struct {
    char name[SERVICE_NAME_MAX];
    char path[SERVICE_PATH_MAX];
    char args[SERVICE_ARGS_MAX][SERVICE_ARG_MAX];
    int arg_count;                 /* arguments after argv[0] */
    uint32_t pid;                  /* 0 when not running */
} service_entry_t;

static service_entry_t service_table[SERVICE_MAX];
static int service_count;
static int service_log_dir_ok;

static inline uint64_t service_irq_save(void) {
    uint64_t flags;
    __asm__ __volatile__("pushfq; popq %0; cli" : "=r"(flags) :: "memory");
    return flags;
}

static inline void service_irq_restore(uint64_t flags) {
    __asm__ __volatile__("pushq %0; popfq" :: "r"(flags) : "memory", "cc");
}

static int valid_service_name(const char* name) {
    if (!name || !name[0]) return 0;
    size_t len = 0;
    for (const char* p = name; *p; p++, len++) {
        char c = *p;
        if (len >= SERVICE_NAME_MAX - 1) return 0;
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                 (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
        if (!ok) return 0;
    }
    return 1;
}

static service_entry_t* find_service(const char* name) {
    if (!name || !name[0]) return NULL;
    for (int i = 0; i < service_count; i++) {
        if (strcmp(service_table[i].name, name) == 0) return &service_table[i];
    }
    return NULL;
}

static void make_log_path(const char* name, char* out, size_t cap) {
    size_t used = 0;
    const char* prefix = SERVICE_LOG_DIR "/";
    size_t plen = strlen(prefix);
    if (plen >= cap) { out[0] = '\0'; return; }
    memcpy(out, prefix, plen);
    used = plen;
    for (const char* p = name; *p && used + 1 < cap; p++) out[used++] = *p;
    if (used + 5 < cap) {
        memcpy(out + used, ".log", 5);
        used += 4;
    }
    out[used] = '\0';
}

static int ensure_log_dir(void) {
    if (service_log_dir_ok) return 0;
    vfs_stat_t st;
    if (vfs_stat(SERVICE_LOG_DIR, &st) == 0) {
        if ((st.mode & 0xF000) != VFS_TYPE_DIR) {
            serial_puts("[service] /persist/log is not a directory\n");
            return -1;
        }
        service_log_dir_ok = 1;
        return 0;
    }
    if (vfs_mkdir(SERVICE_LOG_DIR, 0755) != 0) {
        serial_puts("[service] cannot create /persist/log\n");
        return -1;
    }
    service_log_dir_ok = 1;
    return 0;
}

static int open_service_log(const char* name) {
    char path[SERVICE_LOG_PATH_MAX];
    make_log_path(name, path, sizeof(path));
    if (!path[0]) return -1;
    if (ensure_log_dir() != 0) return -1;

    vfs_stat_t st;
    if (vfs_stat(path, &st) == 0) {
        if ((st.mode & 0xF000) == VFS_TYPE_DIR) return -1;
        if (vfs_truncate(path, 0) != 0) {
            serial_printf("[service] cannot truncate log %s\n", path);
            return -1;
        }
    } else if (vfs_create(path, 0644) != 0) {
        serial_puts("[service] cannot create service log\n");
        return -1;
    }
    int fd = vfs_open_mode(path, 1);
    if (fd < 0) {
        serial_printf("[service] cannot open log %s\n", path);
        return -1;
    }
    (void)vfs_fsync(fd);
    return fd;
}

/* Return the live task for a service, clearing stale state and detaching the
 * log descriptor if the task has already exited. */
static task_t* service_live_task(service_entry_t* entry) {
    if (!entry || entry->pid == 0) return NULL;
    task_t* task = task_get(entry->pid);
    if (!task || task->state == TASK_EXITING) {
        if (task && task->service_log_fd >= 0) {
            int fd = task->service_log_fd;
            task->service_log_fd = -1;
            vfs_close(fd);
        }
        entry->pid = 0;
        return NULL;
    }
    return task;
}

static int start_service(service_entry_t* entry, int print_error) {
    if (!entry) return -1;
    if (service_live_task(entry)) {
        if (print_error)
            console_printf("service: %s is already running\n", entry->name);
        return -1;
    }

    int log_fd = open_service_log(entry->name);
    if (log_fd < 0) {
        if (print_error)
            console_printf("service: cannot open log for %s\n", entry->name);
        return -1;
    }

    /* Keep the new task out of the ready queue until its image, stack and log
     * descriptor are fully initialized. */
    uint64_t flags = service_irq_save();
    task_t* task = task_create(entry->name);
    if (task) task->state = TASK_BLOCKED;
    service_irq_restore(flags);
    if (!task) {
        vfs_close(log_fd);
        if (print_error) console_write("service: task_create failed\n");
        return -1;
    }

    if (task_set_usermode(task) != 0) {
        vfs_close(log_fd);
        task_delete(task->pid);
        if (print_error) console_printf("service: %s address space failed\n",
                                        entry->name);
        return -1;
    }

    char* argv[SERVICE_ARGS_MAX + 2];
    int argc = 0;
    argv[argc++] = entry->path;
    for (int i = 0; i < entry->arg_count && argc < SERVICE_ARGS_MAX + 1; i++)
        argv[argc++] = entry->args[i];
    argv[argc] = NULL;

    uint64_t entry_pc = 0;
    if (elf_load_with_args_env(entry->path, task, &entry_pc, argc,
                               (const char**)argv, 0, NULL) != 0) {
        vfs_close(log_fd);
        task_delete(task->pid);
        serial_printf("[service] failed to load %s for %s\n",
                      entry->path, entry->name);
        if (print_error)
            console_printf("service: failed to load %s\n", entry->path);
        return -1;
    }

    task->priority = 20;
    task->parent = NULL;
    task->service_log_fd = log_fd;
    task->tty_fd = -1;
    entry->pid = task->pid;
    serial_printf("[service] started %s pid=%u program=%s args=%d\n",
                  entry->name, entry->pid, entry->path, entry->arg_count);
    task_unblock(task);
    return 0;
}

/* Parse a single configuration line in place. */
static int parse_config_line(char* line) {
    char* tokens[3 + SERVICE_ARGS_MAX];
    int count = 0;
    char* p = line;
    while (*p) {
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '\0' || *p == '#') break;
        if (count >= (int)(sizeof(tokens) / sizeof(tokens[0]))) return -1;
        tokens[count++] = p;
        while (*p && *p != ' ' && *p != '\t') p++;
        if (*p) *p++ = '\0';
    }
    if (count < 2) return -1;
    if (!valid_service_name(tokens[0])) return -1;
    if (tokens[1][0] != '/' || strlen(tokens[1]) >= SERVICE_PATH_MAX) return -1;
    if (find_service(tokens[0])) return -1;
    if (service_count >= SERVICE_MAX) {
        serial_printf("[service] ignoring %s: service table full\n", tokens[0]);
        return 0;
    }

    service_entry_t* entry = &service_table[service_count];
    memset(entry, 0, sizeof(*entry));
    strlcpy(entry->name, tokens[0], sizeof(entry->name));
    strlcpy(entry->path, tokens[1], sizeof(entry->path));
    int argc = count - 2;
    if (argc > SERVICE_ARGS_MAX) argc = SERVICE_ARGS_MAX;
    for (int i = 0; i < argc; i++) {
        if (strlen(tokens[2 + i]) >= SERVICE_ARG_MAX) {
            serial_printf("[service] argument too long for %s\n", entry->name);
            entry->name[0] = '\0';
            return 0;
        }
        strlcpy(entry->args[i], tokens[2 + i], sizeof(entry->args[i]));
    }
    entry->arg_count = argc;
    service_count++;
    return 0;
}

static void parse_config_buffer(char* buffer) {
    char* line = buffer;
    while (line && *line) {
        char* next = strchr(line, '\n');
        if (next) *next++ = '\0';
        size_t len = strlen(line);
        if (len && line[len - 1] == '\r') line[len - 1] = '\0';
        (void)parse_config_line(line);
        line = next;
    }
}

static int read_config(void) {
    vfs_stat_t st;
    if (vfs_stat(SERVICE_CONFIG_PATH, &st) != 0) {
        serial_puts("[service] no /persist/services.conf; no services configured\n");
        return -1;
    }
    if (st.size == 0 || st.size > SERVICE_CONFIG_BYTES) {
        serial_printf("[service] invalid services.conf size=%llu\n",
                      (unsigned long long)st.size);
        return -1;
    }
    char* buffer = (char*)malloc((uint32_t)st.size + 1);
    if (!buffer) {
        serial_puts("[service] OOM reading services.conf\n");
        return -1;
    }
    int fd = vfs_open_mode(SERVICE_CONFIG_PATH, 0);
    if (fd < 0) {
        serial_puts("[service] cannot open services.conf\n");
        free(buffer);
        return -1;
    }
    uint32_t total = 0;
    while (total < (uint32_t)st.size) {
        int n = vfs_read(fd, buffer + total, (uint32_t)st.size - total);
        if (n <= 0) break;
        total += (uint32_t)n;
    }
    vfs_close(fd);
    buffer[total] = '\0';
    if (total != (uint32_t)st.size) {
        serial_puts("[service] short read of services.conf\n");
        free(buffer);
        return -1;
    }
    parse_config_buffer(buffer);
    free(buffer);
    return 0;
}

void service_manager_init(void) {
    memset(service_table, 0, sizeof(service_table));
    service_count = 0;
    service_log_dir_ok = 0;

    if (read_config() != 0) return;
    serial_printf("[service] configured %d service(s)\n", service_count);
    for (int i = 0; i < service_count; i++) {
        if (start_service(&service_table[i], 0) != 0) {
            serial_printf("[service] boot start failed for %s\n",
                          service_table[i].name);
        }
    }
}

void service_manager_shutdown(void) {
    for (int i = 0; i < service_count; i++) {
        service_entry_t* entry = &service_table[i];
        if (!entry->pid) continue;
        uint64_t flags = service_irq_save();
        task_t* task = task_get(entry->pid);
        int fd = -1;
        if (task && task->state != TASK_EXITING) {
            if (task->service_log_fd >= 0) {
                fd = task->service_log_fd;
                task->service_log_fd = -1;
            }
            (void)signal_send(task->pid, SIGKILL);
        }
        entry->pid = 0;
        service_irq_restore(flags);
        if (fd >= 0) vfs_close(fd);
    }
}

int service_manager_start(const char* name) {
    service_entry_t* entry = find_service(name);
    if (!entry) {
        console_printf("service: unknown service %s\n", name ? name : "(none)");
        return -1;
    }
    if (start_service(entry, 1) != 0) {
        console_printf("service: start failed for %s\n", entry->name);
        return -1;
    }
    console_printf("service: started %s (pid %u)\n", entry->name, entry->pid);
    return 0;
}

int service_manager_stop(const char* name) {
    service_entry_t* entry = find_service(name);
    if (!entry) {
        console_printf("service: unknown service %s\n", name ? name : "(none)");
        return -1;
    }
    uint32_t pid = 0;
    int fd = -1;
    uint64_t flags = service_irq_save();
    task_t* task = task_get(entry->pid);
    if (task && task->state != TASK_EXITING) {
        pid = task->pid;
        if (task->service_log_fd >= 0) {
            fd = task->service_log_fd;
            task->service_log_fd = -1;
        }
        (void)signal_send(pid, SIGKILL);
    }
    entry->pid = 0;
    service_irq_restore(flags);
    if (fd >= 0) vfs_close(fd);
    if (!pid) {
        console_printf("service: %s is not running\n", entry->name);
        return -1;
    }
    serial_printf("[service] stopped %s pid=%u\n", entry->name, pid);
    console_printf("service: stopped %s\n", entry->name);
    return 0;
}

int service_manager_restart(const char* name) {
    service_entry_t* entry = find_service(name);
    if (!entry) {
        console_printf("service: unknown service %s\n", name ? name : "(none)");
        return -1;
    }
    if (entry->pid) (void)service_manager_stop(entry->name);
    if (start_service(entry, 1) != 0) {
        console_printf("service: restart failed for %s\n", entry->name);
        return -1;
    }
    console_printf("service: restarted %s (pid %u)\n", entry->name, entry->pid);
    return 0;
}

int service_manager_list(void) {
    if (service_count == 0) {
        console_write("service: no services configured\n");
        return 0;
    }
    console_write("Services:\n");
    for (int i = 0; i < service_count; i++) {
        service_entry_t* entry = &service_table[i];
        task_t* task = service_live_task(entry);
        const char* state = "stopped";
        if (task) {
            if (task->state == TASK_RUNNING || task->state == TASK_READY)
                state = "running";
            else
                state = "blocked";
        }
        console_printf("  [%s] state=%s pid=%u program=%s", entry->name, state,
                       entry->pid, entry->path);
        for (int a = 0; a < entry->arg_count; a++)
            console_printf(" %s", entry->args[a]);
        console_write("\n");
    }
    return 0;
}

int service_manager_log(const char* name) {
    service_entry_t* entry = find_service(name);
    if (!entry) {
        console_printf("service: unknown service %s\n", name ? name : "(none)");
        return -1;
    }
    char path[SERVICE_LOG_PATH_MAX];
    make_log_path(entry->name, path, sizeof(path));
    vfs_stat_t st;
    if (!path[0] || vfs_stat(path, &st) != 0) {
        console_printf("service: no log for %s\n", entry->name);
        return -1;
    }
    int fd = vfs_open_mode(path, 0);
    if (fd < 0) {
        console_printf("service: cannot open log for %s\n", entry->name);
        return -1;
    }
    char buf[512];
    uint64_t remaining = st.size > 1024ULL * 1024ULL ? 1024ULL * 1024ULL : st.size;
    while (remaining > 0) {
        uint32_t chunk = remaining > sizeof(buf) ? (uint32_t)sizeof(buf)
                                                 : (uint32_t)remaining;
        int n = vfs_read(fd, buf, chunk);
        if (n <= 0) break;
        console_write_n(buf, (size_t)n);
        remaining -= (uint64_t)n;
    }
    if (st.size > 1024ULL * 1024ULL)
        console_write("\nservice: log truncated at 1 MiB\n");
    vfs_close(fd);
    return 0;
}

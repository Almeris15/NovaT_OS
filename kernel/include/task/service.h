#ifndef _TASK_SERVICE_H
#define _TASK_SERVICE_H

#include <stdint.h>

/* Kernel-hosted service manager (F2).
 *
 * Reads `/persist/services.conf` when the persistent volume is mounted.
 * Configuration lines are:
 *
 *     # comment
 *     name /path/to/program [arg ...]
 *
 * Each configured service is started at boot by `service_manager_init()`.
 * Output from the service's stdout/stderr (fd 1 and 2) is captured to
 * `/persist/log/<name>.log`. Shell commands start, stop, restart, list, and
 * print captured logs. Services are never required: a missing, rejected, or
 * read-only `/persist` leaves the kernel recovery shell untouched. */

void service_manager_init(void);
void service_manager_shutdown(void);

int service_manager_list(void);
int service_manager_start(const char* name);
int service_manager_stop(const char* name);
int service_manager_restart(const char* name);
int service_manager_log(const char* name);

#endif

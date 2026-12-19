#ifndef _SYNC_H
#define _SYNC_H

#include <stdint.h>
#include "task.h"

/* Simple spinlock (non-reentrant) */
typedef struct {
    volatile uint8_t locked;
} spinlock_t;

void spinlock_init(spinlock_t* l);
void spin_lock(spinlock_t* l);
void spin_unlock(spinlock_t* l);
int  spin_try_lock(spinlock_t* l);

/* Mutex with blocking waiters (owner tracked). Mutexes are recursive for the
 * owning task: mutex_lock() increments depth and mutex_unlock() drops one
 * level, releasing the mutex only when depth reaches zero. try_lock remains
 * non-recursive so callers can probe ownership. */
typedef struct {
    spinlock_t lock;
    task_t* owner;
    uint32_t depth;
    task_t* wait_head;
    task_t* wait_tail;
} mutex_t;

void mutex_init(mutex_t* m);
void mutex_lock(mutex_t* m);
int  mutex_try_lock(mutex_t* m);
void mutex_unlock(mutex_t* m);

/* Counting semaphore with blocking wait queue */
typedef struct {
    volatile int32_t count;
    spinlock_t lock;
    task_t* wait_head;
    task_t* wait_tail;
} semaphore_t;

void semaphore_init(semaphore_t* s, int32_t initial);
int  semaphore_wait(semaphore_t* s);      /* Blocks current task until count>0, then decrements */
int  semaphore_try_wait(semaphore_t* s);  /* returns 0 on success, -1 if count == 0 */
void semaphore_signal(semaphore_t* s);    /* increments count or wakes a waiter */

#endif

#include "sync.h"
#include <task/task.h>
#include <drivers/serial.h>
#include <stddef.h>

/* x86_64 pause hint */
static inline void cpu_pause(void) {
    __asm__ __volatile__("pause" ::: "memory");
}

/* Spinlock implementation */
void spinlock_init(spinlock_t* l) {
    l->locked = 0;
}

/* Try to acquire: returns 0 on success, 1 if already locked */
int spin_try_lock(spinlock_t* l) {
    uint8_t old;
    __asm__ __volatile__(
        "xchg %0, %1"
        : "=q"(old), "+m"(l->locked)
        : "0"((uint8_t)1)
        : "memory");
    return old; /* old == 0 means we acquired */
}

void spin_lock(spinlock_t* l) {
    while (spin_try_lock(l)) {
        cpu_pause();
    }
}

void spin_unlock(spinlock_t* l) {
    __asm__ __volatile__("movb $0, %0" : "=m"(l->locked) : : "memory");
}

/* Mutex (binary lock) built on spinlock */
void mutex_init(mutex_t* m) {
    spinlock_init(&m->lock);
    m->owner = NULL;
    m->wait_head = NULL;
    m->wait_tail = NULL;
}

void mutex_lock(mutex_t* m) {
    for (;;) {
        spin_lock(&m->lock);
        if (m->owner == NULL) {
            task_t* current = task_current();
            m->owner = current ? current : (task_t*)1; /* Sentinel when scheduler not ready */
            spin_unlock(&m->lock);
            return;
        }

        task_t* current = task_current();
        if (!current) {
            spin_unlock(&m->lock);
            cpu_pause();
            continue;
        }

        current->wait_next = NULL;
        if (m->wait_tail) {
            m->wait_tail->wait_next = current;
            m->wait_tail = current;
        } else {
            m->wait_head = m->wait_tail = current;
        }
        spin_unlock(&m->lock);

        task_block_current(m);
    }
}

int mutex_try_lock(mutex_t* m) {
    int ret = -1;
    spin_lock(&m->lock);
    if (m->owner == NULL) {
        task_t* current = task_current();
        m->owner = current ? current : (task_t*)1;
        ret = 0;
    }
    spin_unlock(&m->lock);
    return ret;
}

void mutex_unlock(mutex_t* m) {
    spin_lock(&m->lock);
    
    /* Sanity check: only the owner should unlock */
    task_t* current = task_current();
    if (m->owner && m->owner != current && m->owner != (task_t*)1) {
        spin_unlock(&m->lock);
        /* Log warning but do not unlock if not the owner */
        if (current) {
            serial_printf("[sync] WARNING: Task %d tried to unlock mutex owned by %p\n", current->pid, (void*)m->owner);
        }
        return;
    }
    
    if (m->wait_head) {
        task_t* t = m->wait_head;
        m->wait_head = t->wait_next;
        if (!m->wait_head) {
            m->wait_tail = NULL;
        }
        t->wait_next = NULL;
        m->owner = t;
        spin_unlock(&m->lock);
        task_unblock(t);
    } else {
        m->owner = NULL;
        spin_unlock(&m->lock);
    }
}


/* Counting semaphore (busy-wait) */
void semaphore_init(semaphore_t* s, int32_t initial) {
    spinlock_init(&s->lock);
    s->count = initial;
    s->wait_head = NULL;
    s->wait_tail = NULL;
}

int semaphore_try_wait(semaphore_t* s) {
    int ret = -1;
    spin_lock(&s->lock);
    if (s->count > 0) {
        s->count--;
        ret = 0;
    }
    spin_unlock(&s->lock);
    return ret;
}

int semaphore_wait(semaphore_t* s) {
    for (;;) {
        spin_lock(&s->lock);
        if (s->count > 0) {
            s->count--;
            spin_unlock(&s->lock);
            return 0;
        }

        task_t* current = task_current();
        if (!current) {
            /* No scheduler yet: fall back to spinning */
            spin_unlock(&s->lock);
            cpu_pause();
            continue;
        }

        current->wait_next = NULL;
        if (s->wait_tail) {
            s->wait_tail->wait_next = current;
            s->wait_tail = current;
        } else {
            s->wait_head = s->wait_tail = current;
        }
        spin_unlock(&s->lock);

        task_block_current(s);
    }
}

void semaphore_signal(semaphore_t* s) {
    spin_lock(&s->lock);
    if (s->wait_head) {
        task_t* t = s->wait_head;
        s->wait_head = t->wait_next;
        if (!s->wait_head) {
            s->wait_tail = NULL;
        }
        t->wait_next = NULL;
        spin_unlock(&s->lock);
        task_unblock(t);
    } else {
        s->count++;
        spin_unlock(&s->lock);
    }
}

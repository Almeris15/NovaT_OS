#include <task/sync.h>
#include <task/io_lock.h>
#include <task/task.h>
#include <drivers/serial.h>
#include <arch/x86_64/syscall.h>
#include <stddef.h>

/* x86_64 pause hint */
static inline void cpu_pause(void) {
    __asm__ __volatile__("pause" ::: "memory");
}

static inline uint64_t irq_save_disable(void) {
    uint64_t flags;
    __asm__ __volatile__("pushfq; popq %0; cli" : "=r"(flags) : : "memory");
    return flags;
}

static inline void irq_restore(uint64_t flags) {
    if (flags & (1ULL << 9)) __asm__ __volatile__("sti" ::: "memory");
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

/* Shared driver-stack locks (see task/io_lock.h). */
static mutex_t io_stack_mutex;
static mutex_t net_stack_mutex;

void io_lock_init(void) {
    mutex_init(&io_stack_mutex);
    mutex_init(&net_stack_mutex);
}

void io_lock(void) { mutex_lock(&io_stack_mutex); }
void io_unlock(void) { mutex_unlock(&io_stack_mutex); }
void net_lock(void) { mutex_lock(&net_stack_mutex); }
void net_unlock(void) { mutex_unlock(&net_stack_mutex); }

/* Mutex (binary lock) built on spinlock */
void mutex_init(mutex_t* m) {
    spinlock_init(&m->lock);
    m->owner = NULL;
    m->depth = 0;
    m->wait_head = NULL;
    m->wait_tail = NULL;
}

void mutex_lock(mutex_t* m) {
    for (;;) {
        uint64_t flags = irq_save_disable();
        spin_lock(&m->lock);
        task_t* current = task_current();
        if (m->owner != NULL &&
            ((current && m->owner == current) ||
             (!current && m->owner == (task_t*)1))) {
            m->depth++;
            spin_unlock(&m->lock);
            irq_restore(flags);
            return;
        }
        if (m->owner == NULL) {
            m->owner = current ? current : (task_t*)1; /* Sentinel when scheduler not ready */
            m->depth = 1;
            spin_unlock(&m->lock);
            irq_restore(flags);
            return;
        }

        if (!current) {
            spin_unlock(&m->lock);
            irq_restore(flags);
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
        task_block_current(m);
        spin_unlock(&m->lock);
        irq_restore(flags);
        sys_yield();
    }
}

int mutex_try_lock(mutex_t* m) {
    int ret = -1;
    uint64_t flags = irq_save_disable();
    spin_lock(&m->lock);
    if (m->owner == NULL) {
        task_t* current = task_current();
        m->owner = current ? current : (task_t*)1;
        m->depth = 1;
        ret = 0;
    }
    spin_unlock(&m->lock);
    irq_restore(flags);
    return ret;
}

void mutex_unlock(mutex_t* m) {
    uint64_t flags = irq_save_disable();
    spin_lock(&m->lock);
    
    /* Sanity check: only the owner should unlock */
    task_t* current = task_current();
    if (m->owner && m->owner != current && m->owner != (task_t*)1) {
        spin_unlock(&m->lock);
        irq_restore(flags);
        /* Log warning but do not unlock if not the owner */
        if (current) {
            serial_printf("[sync] WARNING: Task %d tried to unlock mutex owned by %p\n", current->pid, (void*)m->owner);
        }
        return;
    }
    if (m->depth > 1) {
        m->depth--;
        spin_unlock(&m->lock);
        irq_restore(flags);
        return;
    }
    
    if (m->wait_head) {
        task_t* t = m->wait_head;
        m->wait_head = t->wait_next;
        if (!m->wait_head) {
            m->wait_tail = NULL;
        }
        t->wait_next = NULL;
        /* Clear ownership before waking the waiter: the waiter retries
         * mutex_lock() and must acquire at depth 1, not observe itself as the
         * recursive owner and bump the depth to 2. */
        m->owner = NULL;
        m->depth = 0;
        spin_unlock(&m->lock);
        task_unblock(t);
        irq_restore(flags);
    } else {
        m->owner = NULL;
        m->depth = 0;
        spin_unlock(&m->lock);
        irq_restore(flags);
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
    uint64_t flags = irq_save_disable();
    spin_lock(&s->lock);
    if (s->count > 0) {
        s->count--;
        ret = 0;
    }
    spin_unlock(&s->lock);
    irq_restore(flags);
    return ret;
}

int semaphore_wait(semaphore_t* s) {
    for (;;) {
        uint64_t flags = irq_save_disable();
        spin_lock(&s->lock);
        if (s->count > 0) {
            s->count--;
            spin_unlock(&s->lock);
            irq_restore(flags);
            return 0;
        }

        task_t* current = task_current();
        if (!current) {
            /* No scheduler yet: fall back to spinning */
            spin_unlock(&s->lock);
            irq_restore(flags);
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
        task_block_current(s);
        spin_unlock(&s->lock);
        irq_restore(flags);
        sys_yield();
    }
}

void semaphore_signal(semaphore_t* s) {
    uint64_t flags = irq_save_disable();
    spin_lock(&s->lock);
    s->count++;
    if (s->wait_head) {
        task_t* t = s->wait_head;
        s->wait_head = t->wait_next;
        if (!s->wait_head) {
            s->wait_tail = NULL;
        }
        t->wait_next = NULL;
        spin_unlock(&s->lock);
        task_unblock(t);
        irq_restore(flags);
    } else {
        spin_unlock(&s->lock);
        irq_restore(flags);
    }
}

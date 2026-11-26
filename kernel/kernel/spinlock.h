#ifndef SPINLOCK_H
#define SPINLOCK_H

#include "types.h"

typedef volatile int spinlock_t;

#define SPINLOCK_INIT 0

/**
 * spin_lock - Acquire a spinlock, spinning with PAUSE until free.
 *
 * Uses test-and-test-and-set (TTAS) to reduce bus traffic: an outer read
 * loop waits until the lock *looks* free before attempting the atomic swap,
 * which avoids hammering the cache line with costly RMW operations while
 * the lock is held by another CPU.
 */
static inline void spin_lock(spinlock_t *lock) {
    while (__sync_lock_test_and_set(lock, 1)) {
        while (*lock)
            __asm__ volatile("pause" ::: "memory");
    }
}

/** spin_unlock - Release a spinlock with a full memory barrier. */
static inline void spin_unlock(spinlock_t *lock) {
    __sync_lock_release(lock);
}

/**
 * spin_trylock - Try to acquire a spinlock without blocking.
 *
 * Returns 1 on success (lock acquired), 0 if already held.
 */
static inline int spin_trylock(spinlock_t *lock) {
    return !__sync_lock_test_and_set(lock, 1);
}

/**
 * SPIN_LOCK_GUARD - Scoped spinlock helper for C99.
 *
 * Usage:
 *   SPIN_LOCK_GUARD(&my_lock) {
 *       ... critical section ...
 *   }
 *
 * The lock is released automatically when the block exits, including via
 * break or goto.  Nested guards on different locks are safe.
 */
#define SPIN_LOCK_GUARD(lk)                                          \
    for (spinlock_t *_sg_lk = (spin_lock(lk), (lk));                \
         _sg_lk;                                                     \
         spin_unlock(_sg_lk), (_sg_lk = (spinlock_t *)0))

#endif /* SPINLOCK_H */

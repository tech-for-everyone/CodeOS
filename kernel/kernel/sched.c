#include "sched.h"
#include "pmm.h"
#include "vmm.h"
#include "kprintf.h"
#include "string.h"
#include "../drivers/timer.h"
#include "idt.h"
#include "process.h"
#include "umode.h"
#include "gdt.h"
#include "spinlock.h"

static thread_t threads[THREAD_MAX] __attribute__((aligned(64)));
static thread_t *current_thread;
static thread_t *idle_thread;
static uint64_t g_sched_busy_ticks;
static int next_tid = 1;
static int thread_count = 0;
static int preemption_enabled;
static int sched_in_yield;
static spinlock_t sched_lock = SPINLOCK_INIT;
volatile int need_resched;

extern char kernel_stack[];
extern char kernel_stack_top[];

/* A saved thread context's return slot must point into real kernel text.
 * Addresses in the kernel's .bss/.data half are data, not code: returning
 * there raises #UD and looks like a scheduler bug only because that is where
 * the corrupt pointer was noticed.  The old test (>= 0xffffffff80000000)
 * accepted every kernel data address, so it could not catch this. */
#if defined(__x86_64__)
extern char _kernel_text_start[];
extern char _kernel_text_end[];
#define SCHED_RETADDR_IS_CODE(ra) \
    ((ra) >= (uint64_t)_kernel_text_start && (ra) < (uint64_t)_kernel_text_end)
#else
#define SCHED_RETADDR_IS_CODE(ra) ((ra) >= 0xffffffff80000000ULL)
#endif

/* Ring buffer of recent context switches, dumped by the PF handler to
 * identify the execution path immediately before a fault. */
#define SCHED_TRACE_MAX 32
typedef struct {
    const char *prev_name;
    const char *next_name;
    int prev_tid;
    int next_tid;
    uint64_t prev_sp_before;
    uint64_t prev_sp_after; /* value saved for prev */
    uint64_t next_sp;       /* value loaded for next */
    uint64_t next_retaddr;  /* next_sp[15], what ctx_switch will ret to */
    uint64_t cur_rsp;       /* approximate RSP at log point */
} sched_trace_t;
static sched_trace_t sched_trace[SCHED_TRACE_MAX];
static volatile unsigned sched_trace_head;

void sched_dump_trace(void) {
    unsigned head = sched_trace_head;
    kprintf("sched trace (last %d, newest first):\n", SCHED_TRACE_MAX);
    for (unsigned n = 0; n < SCHED_TRACE_MAX; n++) {
        unsigned i = (head + SCHED_TRACE_MAX - 1 - n) % SCHED_TRACE_MAX;
        sched_trace_t *e = &sched_trace[i];
        if (!e->prev_name && !e->next_name) continue;
        kprintf("  %s[%d] sp'=%lx->%lx => %s[%d] sp=%lx ret=%lx @rsp~%lx\n",
                e->prev_name ? e->prev_name : "?", e->prev_tid,
                e->prev_sp_before, e->prev_sp_after,
                e->next_name ? e->next_name : "?", e->next_tid,
                e->next_sp, e->next_retaddr, e->cur_rsp);
    }
}

static void fpu_reset_image(char *img);

void sched_preempt_disable(void) { preemption_enabled = 0; }
void sched_preempt_enable(void)  { preemption_enabled = 1; }

static void idle_thread_entry(void) {
    while (1) {
        __asm__ volatile("sti; hlt; cli");
        sched_yield();
    }
}

/* ── Per-priority ready queues for O(1) scheduling ── */
static thread_t *ready_head[SCHED_PRIO_COUNT];
static thread_t *ready_tail[SCHED_PRIO_COUNT];

static void ready_queue_push(thread_t *t) {
    int p = t->priority;
    if (p < 0) p = 0;
    if (p >= SCHED_PRIO_COUNT) p = SCHED_PRIO_COUNT - 1;
    t->ready_next = 0;
    if (!ready_head[p]) {
        ready_head[p] = t;
        ready_tail[p] = t;
    } else {
        ready_tail[p]->ready_next = t;
        ready_tail[p] = t;
    }
}

static thread_t *ready_queue_pop(int prio) {
    thread_t *t = ready_head[prio];
    if (t) {
        ready_head[prio] = t->ready_next;
        if (!ready_head[prio]) ready_tail[prio] = 0;
        t->ready_next = 0;
    }
    return t;
}

static void ready_queue_remove(thread_t *t) {
    int p = t->priority;
    if (p < 0) p = 0;
    if (p >= SCHED_PRIO_COUNT) p = SCHED_PRIO_COUNT - 1;

    /* Track the predecessor link so we can splice t out in O(n) but
     * without a separate "find tail" walk when we remove the last node.
     * We walk with a pointer-to-pointer; *prev always points to the node we
     * are about to test, so updating *prev splices t out in one store. */
    thread_t **prev = &ready_head[p];
    while (*prev) {
        if (*prev == t) {
            *prev = t->ready_next;
            /* If t was the tail, the new tail is the node whose
             * ready_next we just nulled via *prev = t->ready_next.
             * That node is *prev (now t->ready_next, i.e. NULL when t
             * was last) or the last node of the remaining list when t was
             * not last.  The simplest correct fix: only walk when needed. */
            if (ready_tail[p] == t) {
                if (!ready_head[p]) {
                    /* List became empty. */
                    ready_tail[p] = NULL;
                } else {
                    /* Find the new last node. */
                    thread_t *last = ready_head[p];
                    while (last->ready_next) last = last->ready_next;
                    ready_tail[p] = last;
                }
            }
            t->ready_next = NULL;
            return;
        }
        prev = &(*prev)->ready_next;
    }
}

static uint64_t *alloc_stack(void) {
    uint64_t phys = (uint64_t)pmm_alloc_pages(STACK_SIZE / PAGE_SIZE);
    if (!phys) return 0;
    uint64_t *stack = (uint64_t *)phys_to_virt(phys);
    memset(stack, 0, STACK_SIZE);
    return (uint64_t *)((uint64_t)stack + STACK_SIZE);
}

static uint64_t *alloc_syscall_stack(void) {
    uint64_t phys = (uint64_t)pmm_alloc_pages(SYSCALL_STACK_SIZE / PAGE_SIZE);
    if (!phys) return 0;
    uint64_t *page = (uint64_t *)phys_to_virt(phys);
    memset(page, 0, SYSCALL_STACK_SIZE);
    return (uint64_t *)((uint64_t)page + SYSCALL_STACK_SIZE);
}

void sched_init(void) {
    memset(threads, 0, sizeof(threads));
    /* Every thread needs a valid FPU image, not an all-zero one -- see
     * fpu_reset_image().  Slots 0 (idle) and 1 (boot) are never created
     * through sched_create_thread_prio(), so initialise all slots here. */
    for (int i = 0; i < THREAD_MAX; i++)
        fpu_reset_image(threads[i].fpu_state);
    for (int i = 0; i < SCHED_PRIO_COUNT; i++)
        ready_head[i] = ready_tail[i] = 0;

    /* Slot 0: the real idle thread. It runs idle_thread_entry() on its own
     * allocated kernel stack and is the scheduler sentinel/fallback. It is
     * NOT the initial current_thread: the CPU is still executing kernel init
     * on the static boot stack (boot.S BSS). Making that boot execution be
     * "idle" caused the first ctx_switch away from it to overwrite
     * idle_thread->stack with a boot-stack RSP, so idle's saved context and
     * kstack/sysstack metadata no longer described the stack actually in use;
     * corruption of that boot-stack frame then surfaced as `ret` to 0
     * (RIP=CR2=0, err=16, I/D instruction fetch, cur=idle, RSP outside both
     * declared stacks). Keep idle on its own kstack so its context is isolated. */
    idle_thread = &threads[0];
    idle_thread->state = THREAD_READY;
    idle_thread->tid = 0;
    idle_thread->priority = SCHED_PRIO_IDLE;
    idle_thread->kernel_stack_top = alloc_stack();
    idle_thread->syscall_stack_top = alloc_syscall_stack();
    if (!idle_thread->kernel_stack_top || !idle_thread->syscall_stack_top) {
        kprintf("sched: FATAL: cannot allocate idle stacks\n");
        while (1) asm volatile("cli; hlt");
    }
    idle_thread->next = idle_thread;
    strlcpy(idle_thread->name, "idle", sizeof(idle_thread->name));

    uint64_t *sp = idle_thread->kernel_stack_top;
    sp--; *sp = (uint64_t)idle_thread_entry;
    for (int i = 0; i < 15; i++) { sp--; *sp = 0; }
    idle_thread->stack = sp;

    /* Slot 1: the boot/init thread. This represents the CPU's current
     * execution continuing main() on the boot BSS stack. It owns no allocated
     * kernel stack (kernel_stack_top stays 0 so reap_zombies never frees the
     * static boot stack); ctx_switch saves its live RSP here on the first
     * switch away. A syscall stack is allocated so syscall_kernel_rsp and
     * syscall-entry paths have a valid target if this context is resumed. */
    thread_t *boot_thread = &threads[1];
    boot_thread->state = THREAD_RUNNING;
    boot_thread->tid = next_tid++;
    boot_thread->priority = SCHED_PRIO_NORMAL;
    boot_thread->kernel_stack_top = 0;
    boot_thread->syscall_stack_top = alloc_syscall_stack();
    if (!boot_thread->syscall_stack_top) {
        kprintf("sched: FATAL: cannot allocate boot syscall stack\n");
        while (1) asm volatile("cli; hlt");
    }
    strlcpy(boot_thread->name, "kboot", sizeof(boot_thread->name));
    boot_thread->next = idle_thread->next;
    idle_thread->next = boot_thread;

    current_thread = boot_thread;
    thread_count = 2;
    preemption_enabled = 1;
    sched_in_yield = 0;

    kprintf("sched: idle tid=%d entry=%lx kstack=[%lx,%lx) sysstack=[%lx,%lx) saved_sp=%lx\n",
            idle_thread->tid, (uint64_t)idle_thread_entry,
            (uint64_t)idle_thread->kernel_stack_top - STACK_SIZE,
            (uint64_t)idle_thread->kernel_stack_top,
            (uint64_t)idle_thread->syscall_stack_top - SYSCALL_STACK_SIZE,
            (uint64_t)idle_thread->syscall_stack_top,
            (uint64_t)idle_thread->stack);
    kprintf("sched: kboot tid=%d cont=main kstack=[%lx,%lx) sysstack=[%lx,%lx) cur_rsp~%lx\n",
            boot_thread->tid,
            (uint64_t)kernel_stack, (uint64_t)kernel_stack_top,
            (uint64_t)boot_thread->syscall_stack_top - SYSCALL_STACK_SIZE,
            (uint64_t)boot_thread->syscall_stack_top,
            (uint64_t)__builtin_frame_address(0));
    /* Scheduler initialized */
}

static void reap_zombies(void) {
    for (int i = 0; i < THREAD_MAX; i++) {
        thread_t *t = &threads[i];
        if (t->state == THREAD_ZOMBIE && t != idle_thread && t != current_thread) {
            thread_t *prev = idle_thread;
            while (prev->next != t) {
                prev = prev->next;
                if (prev == idle_thread) break;
            }
            if (prev->next == t) prev->next = t->next;
            /* A zombie can still be linked in a ready queue (a timer
             * tick pushed it there while it was running, and it exited
             * before a yield consumed the entry).  Dequeue it before
             * the memset below, or the queue later hands out a zeroed
             * thread_t as the next thread to run. */
            ready_queue_remove(t);
            if (t->kernel_stack_top)
                pmm_free_pages((uint64_t)virt_to_phys((uint64_t)t->kernel_stack_top - STACK_SIZE),
                               STACK_SIZE / PAGE_SIZE);
            if (t->syscall_stack_top)
                pmm_free_pages((uint64_t)virt_to_phys((uint64_t)t->syscall_stack_top - SYSCALL_STACK_SIZE),
                               SYSCALL_STACK_SIZE / PAGE_SIZE);
            if (t->rsp0_top)
                pmm_free_pages(virt_to_phys(t->rsp0_top - UMODE_KSTACK_SIZE),
                               UMODE_KSTACK_SIZE / PAGE_SIZE);
            memset(t, 0, sizeof(thread_t));
            thread_count--;
        }
    }
}

int sched_create_thread(const char *name, void (*entry)(void)) {
    return sched_create_thread_prio(name, entry, SCHED_PRIO_NORMAL);
}

int sched_create_thread_proc(const char *name, void (*entry)(void),
                             process_t *proc) {
    int tid = sched_create_thread_prio(name, entry, SCHED_PRIO_NORMAL);
    if (tid < 0) return -1;
    for (int i = 0; i < THREAD_MAX; i++) {
        if (threads[i].tid == tid) {
            threads[i].proc = proc;
            threads[i].owns_proc = 1;
            break;
        }
    }
    return tid;
}

int sched_create_thread_prio(const char *name, void (*entry)(void), int priority) {
    /* Reclaim exited threads before testing capacity.  sched_exit() leaves the
     * exiting thread as THREAD_ZOMBIE until a later sched_yield() reaps it
     * (reap_zombies() deliberately skips current_thread), so checking
     * thread_count first could reject a create while a perfectly good slot was
     * still occupied by a zombie. */
    reap_zombies();
    if (thread_count >= THREAD_MAX) return -1;

    int tid = next_tid++;
    thread_t *t = 0;
    for (int i = 0; i < THREAD_MAX; i++) {
        /* THREAD_READY == 0, so idle (slot 0, state=READY) would match the
         * `state == 0` free-slot test and get reused. Always keep idle. */
        if (&threads[i] == idle_thread) continue;
        if (threads[i].state == 0 && threads[i].tid == 0) {
            t = &threads[i];
            break;
        }
    }
    if (!t) return -1;

    memset(t, 0, sizeof(thread_t));
    fpu_reset_image(t->fpu_state);
    strncpy_safe(t->name, name, THREAD_NAME_MAX);
    t->state = THREAD_READY;
    t->tid = tid;
    t->priority = priority;
    t->cpu_time = 0;
    t->kernel_stack_top = alloc_stack();
    if (!t->kernel_stack_top) return -1;
    t->syscall_stack_top = alloc_syscall_stack();
    if (!t->syscall_stack_top) {
        pmm_free_pages((uint64_t)virt_to_phys((uint64_t)t->kernel_stack_top - STACK_SIZE),
                       STACK_SIZE / PAGE_SIZE);
        return -1;
    }

    t->next = idle_thread->next;
    idle_thread->next = t;

    uint64_t *sp = t->kernel_stack_top;
    sp--; *sp = (uint64_t)entry;
    for (int i = 0; i < 15; i++) { sp--; *sp = 0; }
    t->stack = sp;

    ready_queue_push(t);
    thread_count++;
    return tid;
}

extern uint64_t syscall_kernel_rsp;

/* The architectural reset image of the x87/SSE unit, which is what a new
 * thread must start with.  An all-zero 512-byte FXSAVE area is NOT "FPU
 * idle": FXRSTOR from zeros loads FCW=0x0000 -- every x87 exception
 * unmasked, including precision -- FTW=0x00 (all eight x87 registers
 * *valid*, not empty) and MXCSR=0x0000 (rather than the 0x1F80 default).
 * The first inexact user computation then leaves an unmasked precision
 * exception pending, and the very next x87 instruction re-raises #MF
 * forever.  TCG does not model that delivery, so a zeroed image boots;
 * KVM runs real x87 and wedges -- which is why the ZircApp self-test
 * stalled at phone_event's `fucomcoip` only under -accel kvm.  These are
 * FINIT's defaults: FCW=0x037F (all exceptions masked, extended
 * precision), FTW=0xFF (all empty), MXCSR=0x1F80. */
static void fpu_reset_image(char *img) {
    *((uint16_t *)(void *)(img + 0))  = 0x037F; /* FCW */
    *(uint8_t  *)(void *)(img + 4)    = 0xFF;   /* FTW (abridged) */
    *(uint32_t *)(void *)(img + 24)   = 0x1F80; /* MXCSR */
    *(uint32_t *)(void *)(img + 28)   = 0xFFFF; /* MXCSR_MASK */
}

static inline void fpu_save(thread_t *t) {
    __asm__ volatile("fxsave64 %0" : "=m"(*t->fpu_state) : : "memory");
}

static inline void fpu_restore(thread_t *t) {
    __asm__ volatile("fxrstor64 %0" : : "m"(*t->fpu_state) : "memory");
}

static volatile int fpu_initialized;

void fpu_init_early(void) {
    uint64_t cr0;
    __asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
    cr0 &= ~(1ULL << 2);
    cr0 |= (1ULL << 1);
    __asm__ volatile("mov %0, %%cr0" : : "r"(cr0));

    uint64_t cr4;
    __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
    cr4 |= (1 << 9) | (1 << 10);
    __asm__ volatile("mov %0, %%cr4" : : "r"(cr4));

    __asm__ volatile("fninit");
    fpu_initialized = 1;
}

/* Naked leaf context switch. Must have NO stack frame of its own so the
 * 15-register save sits directly above the return address pushed by the
 * `call ctx_switch` in sched_yield. Saves 15 GPRs onto the old stack, stores
 * the resulting SP through old_sp, restores SP from new_sp, pops the 15 GPRs
 * (in reverse of the push order) and returns. Restore order must be the exact
 * reverse of the save order (pop rax first since rax is the lowest slot). */
__attribute__((naked)) static void ctx_switch(uint64_t **old_sp __attribute__((unused)),
                                              uint64_t *new_sp __attribute__((unused))) {
    __asm__ volatile(
        "push %r15\n"
        "push %r14\n"
        "push %r13\n"
        "push %r12\n"
        "push %r11\n"
        "push %r10\n"
        "push %r9\n"
        "push %r8\n"
        "push %rbp\n"
        "push %rdi\n"
        "push %rsi\n"
        "push %rdx\n"
        "push %rcx\n"
        "push %rbx\n"
        "push %rax\n"
        "mov %rsp, (%rdi)\n"
        "mov %rsi, %rsp\n"
        "pop %rax\n"
        "pop %rbx\n"
        "pop %rcx\n"
        "pop %rdx\n"
        "pop %rsi\n"
        "pop %rdi\n"
        "pop %rbp\n"
        "pop %r8\n"
        "pop %r9\n"
        "pop %r10\n"
        "pop %r11\n"
        "pop %r12\n"
        "pop %r13\n"
        "pop %r14\n"
        "pop %r15\n"
        "sti\n"
        "ret\n"
    );
}

/* True while the running thread is inside the scheduler.  The IRQ path must
 * not preempt it there (see thread_t::in_yield). */
int sched_current_in_yield(void) {
    return current_thread ? current_thread->in_yield : 0;
}

void sched_yield(void) {
    __asm__ volatile("cli" : : : "memory");

    thread_t *me = current_thread;
    if (me && me->in_yield) {
        __asm__ volatile("sti" : : : "memory");
        return;
    }
    if (me) me->in_yield = 1;

    spin_lock(&sched_lock);

    if (sched_in_yield) {
        spin_unlock(&sched_lock);
        if (me) me->in_yield = 0;
        __asm__ volatile("sti" : : : "memory");
        return;
    }
    sched_in_yield = 1;

    reap_zombies();

    /* Pick highest-priority ready thread — O(SCHED_PRIO_COUNT) = O(1) */
    thread_t *next = 0;
    for (int p = SCHED_PRIO_COUNT - 1; p >= 0; p--) {
        next = ready_queue_pop(p);
        if (next) break;
    }

    if (!next) next = idle_thread;

    thread_t *prev = current_thread;
    if (next->state == THREAD_READY || next == idle_thread) {
        if (prev->state == THREAD_RUNNING) {
            prev->state = THREAD_READY;
            ready_queue_push(prev);
        }
        next->state = THREAD_RUNNING;

        if (fpu_initialized) fpu_save(prev);

        if (prev != next) {
            current_thread = next;
            syscall_kernel_rsp = (uint64_t)next->syscall_stack_top;

            /* The user-mode session state (return leaf, ring-3 entry stack,
             * saved registers) belongs to the thread that is running, not to
             * the machine: a fork()ed child and its parent are both inside a
             * user session at the same time.  Swap before the pages are
             * touched so the incoming thread's own session is restored. */
            umode_switch_save(prev);
            umode_switch_load(next);

            /* Address space, ring-0 stack and "who is running" all move with
             * the thread.  The steps below run on the outgoing thread's
             * kernel stack until ctx_switch, and every kernel stack lives in
             * the shared kernel half, so it is still mapped after the CR3
             * change.  next->proc is 0 for a pure kernel thread: it keeps
             * running in the kernel address space and leaves current_process
             * alone (the same "stale value" the kernel has always had there,
             * and what systemm's fail-closed level check relies on).  A reaped
             * process (proc_wait memsets it and frees its tables) has
             * pml4 == 0: adopting it would load a freed CR3, so it is treated
             * as a kernel thread. */
            int next_has_proc = next->proc && next->proc->pml4;
            if (next_has_proc) {
                current_process = next->proc;
                next->proc->state = PROC_RUNNING;
            }
            if (prev->proc && prev->proc->pml4 &&
                prev->proc != next->proc &&
                prev->proc->state == PROC_RUNNING)
                prev->proc->state = PROC_READY;
            vmm_switch_pml4((uint64_t *)(next_has_proc
                                             ? (uint64_t)next->proc->pml4
                                             : vmm_kernel_pml4_phys()));
            if (next->rsp0_top)
                gdt_set_rsp0(next->rsp0_top);

            sched_in_yield = 0;
            spin_unlock(&sched_lock);

            if (fpu_initialized) fpu_restore(next);

            uint64_t next_retaddr = 0;
            if (next->stack)
                next_retaddr = ((uint64_t *)next->stack)[15];
            unsigned si = sched_trace_head % SCHED_TRACE_MAX;
            {
                uint64_t rsp_now;
                __asm__ volatile("mov %%rsp, %0" : "=r"(rsp_now));
                sched_trace[si].prev_name = prev->name;
                sched_trace[si].next_name = next->name;
                sched_trace[si].prev_tid = prev->tid;
                sched_trace[si].next_tid = next->tid;
                sched_trace[si].prev_sp_before = (uint64_t)prev->stack;
                sched_trace[si].prev_sp_after = 0;
                sched_trace[si].next_sp = (uint64_t)next->stack;
                sched_trace[si].next_retaddr = next_retaddr;
                sched_trace[si].cur_rsp = rsp_now;
                sched_trace_head++;
            }
            if (next == idle_thread && next->kernel_stack_top &&
                !SCHED_RETADDR_IS_CODE(next_retaddr)) {
                /* Idle's saved context was overwritten while it was
                 * suspended.  Idle is the one thread whose context is fully
                 * deterministic -- entry point plus zeroed registers, no
                 * session state -- so rebuild it in place and switch normally
                 * instead of returning into kernel data.  Report the bad
                 * context so the writer can be identified. */
                uint64_t *isp = next->kernel_stack_top;
                isp--; *isp = (uint64_t)idle_thread_entry;
                for (int i = 0; i < 15; i++) { isp--; *isp = 0; }
                kprintf("sched: reinitialized idle context (ret=%lx sp=%lx -> %lx)\n",
                        next_retaddr, (uint64_t)next->stack, (uint64_t)isp);
                next->stack = isp;
                next_retaddr = (uint64_t)idle_thread_entry;
            }
            if (!next->stack || !SCHED_RETADDR_IS_CODE(next_retaddr)) {
                kprintf("\n!!! SCHED: ctx_switch to %s tid=%d invalid context !!!\n",
                        next->name, next->tid);
                kprintf("  prev=%s tid=%d prev_sp=%lx next_sp=%lx next_ret=%lx proc=%lx\n",
                        prev->name, prev->tid, (uint64_t)prev->stack,
                        (uint64_t)next->stack, next_retaddr, (uint64_t)next->proc);
                kprintf("  next kstack=[%lx,%lx) sysstack=[%lx,%lx) rsp0=%lx\n",
                        (uint64_t)next->kernel_stack_top - 131072UL,
                        (uint64_t)next->kernel_stack_top,
                        (uint64_t)next->syscall_stack_top - 16384UL,
                        (uint64_t)next->syscall_stack_top, next->rsp0_top);
                if (next->stack) {
                    uint64_t *sp = (uint64_t *)next->stack;
                    kprintf("  next saved:");
                    for (int i = 0; i < 18; i++) kprintf(" %lx", sp[i]);
                    kprintf("\n");
                }
                sched_dump_trace();
                for (;;) __asm__ volatile("cli; hlt");
            }
            ctx_switch(&prev->stack, next->stack);

            /* Resumed here when this thread is scheduled again. The scheduler
             * lock was released on the switching-out path before ctx_switch,
             * so it is not held now. */
            sched_trace[si].prev_sp_after = (uint64_t)prev->stack;
            if (me) me->in_yield = 0;
            __asm__ volatile("sti" : : : "memory");
            return;
        }
    }

    sched_in_yield = 0;
    spin_unlock(&sched_lock);
    if (me) me->in_yield = 0;
    __asm__ volatile("sti" : : : "memory");
}

void sched_exit(int code) {
    (void)code;
    current_thread->state = THREAD_ZOMBIE;
    sched_yield();
    while (1) asm volatile("cli; hlt");
}

/* Retire the thread that owns @proc on behalf of proc_kill().  A process may
 * not be reaped while a thread that can still be scheduled points at it: the
 * parent would memset the process_t and free its page tables under a live
 * thread, and the next switch-in would load a freed (or zero) CR3.  The
 * caller is another thread on this single CPU, so @proc's thread is only
 * blocked or sitting in a ready queue; dequeuing it and marking it zombie is
 * enough, and reap_zombies() collects it. */
void sched_retire_proc_thread(process_t *proc) {
    if (!proc) return;
    spin_lock(&sched_lock);
    for (int i = 0; i < THREAD_MAX; i++) {
        thread_t *t = &threads[i];
        if (t == idle_thread || t->proc != proc) continue;
        /* A borrowed thread (owns_proc == 0) is a kernel thread that entered
         * user mode on behalf of this process and still has a live C frame
         * waiting to be resumed.  Retiring it here strands the launcher: it
         * will never be requeued after the program returns.  Borrowed
         * processes have ppid == 0, so no parent reaps them out from under
         * the thread either. */
        if (!t->owns_proc) continue;
        if (t->state == THREAD_READY) ready_queue_remove(t);
        t->state = THREAD_ZOMBIE;
        t->proc = 0;
        t->owns_proc = 0;
    }
    spin_unlock(&sched_lock);
}

void sched_sleep_ms(uint64_t ms) {
    uint32_t hz = timer_get_frequency();
    if (hz == 0) hz = 100;
    uint64_t wake = timer_get_ticks() + (ms * (uint64_t)hz) / 1000ULL;

    spin_lock(&sched_lock);
    current_thread->state = THREAD_BLOCKED;
    current_thread->sleep_until = wake;
    spin_unlock(&sched_lock);

    while (current_thread->state == THREAD_BLOCKED) {
        __asm__ volatile("sti; hlt; cli" : : : "memory");
        sched_yield();
    }
}

thread_t *sched_current(void) { return current_thread; }

int sched_thread_count(void) { return thread_count; }

/* ── CPU utilization sampling ────────────────────────────────────────────
   Delta-based busy percentage between calls: busy scheduler ticks over
   total timer ticks since the previous sample.  Returns -1 on the first
   call (no delta yet). */
uint64_t sched_busy_ticks(void) { return g_sched_busy_ticks; }

void sched_set_priority(int tid, int priority) {
    if (priority < 0 || priority >= SCHED_PRIO_COUNT) return;
    for (int i = 0; i < THREAD_MAX; i++) {
        if (threads[i].tid == tid) {
            /* Remove from old ready queue if currently ready */
            if (threads[i].state == THREAD_READY)
                ready_queue_remove(&threads[i]);
            threads[i].priority = priority;
            /* Re-add to new ready queue */
            if (threads[i].state == THREAD_READY)
                ready_queue_push(&threads[i]);
            return;
        }
    }
}

void sched_timer_tick(int_frame_t *frame) {
    (void)frame;
    uint64_t now = timer_get_ticks();
    if (!spin_trylock(&sched_lock)) {
        return;
    }
    for (int i = 0; i < THREAD_MAX; i++) {
        thread_t *t = &threads[i];
        if (t->state == THREAD_BLOCKED && now >= t->sleep_until) {
            t->state = THREAD_READY;
            ready_queue_push(t);
        }
    }

    if (preemption_enabled && current_thread && current_thread != idle_thread) {
        current_thread->cpu_time++;
        g_sched_busy_ticks++;
        if (current_thread->state == THREAD_RUNNING) {
            current_thread->state = THREAD_READY;
            ready_queue_push(current_thread);
            need_resched = 1;
        }
    }
    spin_unlock(&sched_lock);
}

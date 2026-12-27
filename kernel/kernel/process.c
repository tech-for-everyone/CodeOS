#include "process.h"
#include "vfs.h"
#include "pmm.h"
#include "kprintf.h"
#include "string.h"
#include "sched.h"
#include "vmm.h"
#include "idt.h"
#include "umode.h"
#include "elf.h"
#include "fs.h"
#include "ext2.h"
#include "syscall.h"
#include "vfs.h"

process_t proc_table[PROC_MAX];
process_t *current_process;
int next_pid = 1;

/* Drop one stale TLB entry for the current address space.
 *
 * proc_fork() rewrites the *live parent's* page tables (clearing PAGE_WRITE,
 * setting PAGE_COW) and the CPU keeps running on them immediately afterwards.
 * A cached translation that still says writable lets the parent's very next
 * store skip the COW fault entirely -- no trap, no page copy -- and land in
 * the physical page the child is still sharing, silently corrupting the
 * child's memory. */
static inline void invlpg_va(uint64_t virt) {
    __asm__ volatile("invlpg (%0)" : : "r"(virt) : "memory");
}

static void setup_fds(process_t *p) {
    /* memset is correct: all zero fields happen to equal the initial state
     * (used=0, PROC_FD_NONE=0, inode=0, pos=0, flags=0, pipe=NULL).
     * The only exception is file=-1, so fix that in a single pass. */
    memset(p->fds, 0, sizeof(p->fds));
    for (int i = 0; i < PROC_FD_MAX; i++)
        p->fds[i].file = -1;
}

static int find_proc_slot(void) {
    for (int i = 0; i < PROC_MAX; i++)
        if (proc_table[i].state == PROC_DEAD || proc_table[i].state == 0)
            return i;
    return -1;
}

int proc_init(void) {
    memset(proc_table, 0, sizeof(proc_table));
    current_process = 0;
    return 0;
}

int proc_create(const char *name, uint64_t entry, uint64_t stack_top,
                proc_level_t level) {
    int slot = find_proc_slot();
    if (slot < 0) return -1;

    process_t *p = &proc_table[slot];
    /* Zero the whole struct first; then fill in non-zero fields. */
    memset(p, 0, sizeof(*p));
    p->pid       = next_pid++;
    p->state     = PROC_READY;
    p->entry     = entry;
    p->stack_top = stack_top;
    p->pml4      = vmm_current_pml4();
    p->brk       = PROC_BRK_BASE;
    p->mmap_base = PROC_MMAP_BASE;
    p->level     = level;
    strncpy_safe(p->name, name ? name : "(unnamed)", PROC_NAME_MAX);
    if (current_process && current_process->cwd[0])
        strncpy_safe(p->cwd, current_process->cwd, sizeof(p->cwd));
    else
        strncpy_safe(p->cwd, "/", sizeof(p->cwd));
    if (current_process && current_process->username[0])
        strncpy_safe(p->username, current_process->username, sizeof(p->username));
    else
        strncpy_safe(p->username, vfs_default_user(), sizeof(p->username));
    setup_fds(p);

    if (!current_process)
        current_process = p;

    return p->pid;
}

int proc_create_level(const char *name, uint64_t entry, uint64_t stack_top,
                proc_level_t level) {
    /* Legacy alias kept for call sites that pre-date proc_create's level arg. */
    return proc_create(name, entry, stack_top, level);
}

int proc_fork(void) {
    process_t *parent = current_process;
    if (!parent) return -1;

    int slot = find_proc_slot();
    if (slot < 0) return -1;

    process_t *child = &proc_table[slot];
    memcpy(child, parent, sizeof(process_t));
    child->pid = next_pid++;
    child->ppid = parent->pid;
    child->state = PROC_READY;
    child->parent = parent;
    child->children = 0;
    child->sibling = 0;
    child->next = 0;
    child->preempt_ticks = 0;

    strncpy_safe(child->name, parent->name, PROC_NAME_MAX);

    /* Clone page tables with COW.
     *
     * Every table allocated here is a *physical* address from pmm_alloc_page(),
     * and process_t::pml4 is likewise physical -- it is the CR3 value:
     * vmm_current_pml4() returns read_page_table_base() and vmm_switch_pml4()
     * writes its argument straight into CR3. A physical address is not
     * dereferenceable, and at this point CR3 is not even our own: the low half
     * of the running address space is the user program, whose text is mapped at
     * 0x400000 (elf.c). So a raw dereference of pmm_alloc_page()'s result reads
     * user text as if it were a page table, and the write back into it lands on
     * a read-only user page:
     *     !!! PF at RIP=proc_fork+0x3bb CR2=0x400128 err=3
     * err=3 is present+write+supervisor, i.e. the "page table" at 0x400000 was
     * the process image. Reach every table through the HHDM (phys_to_virt) and
     * store physical addresses into the entries; never run virt_to_phys() over
     * a value that is already physical (it walks the current page tables). */
    uint64_t new_pml4_phys = pmm_alloc_page();
    if (!new_pml4_phys) { goto fork_fail; }
    uint64_t *new_pml4 = (uint64_t *)phys_to_virt(new_pml4_phys);
    uint64_t *old_pml4 = (uint64_t *)phys_to_virt((uint64_t)child->pml4);
    memset(new_pml4, 0, 0x1000);

    /* Share the kernel half instead of copying it.
     *
     * The top half of the address space belongs to the kernel: the direct map
     * at phys_to_virt_base, the kernel image, and the identity map. It used to
     * be deep-copied and copy-on-written exactly like user pages, and that is
     * why fork() reset the machine. The COW pass wrote
     *     old_pt[l] = (old_pt[l] & ~PAGE_WRITE) | PAGE_COW
     * into the *parent's* tables, and for the kernel half those are the live
     * tables the CPU is using at that instant -- 0xffffffff80000000, the
     * kernel image, is PML4[256] -> PDPT[0] -> PD[0] -> PT[0]. So fork cleared
     * PAGE_WRITE on the running kernel's own code and data, the next write
     * faulted, and the fault handler's stack was in that same read-only memory:
     * double fault into triple fault, i.e. a silent reset with not one
     * "PF at RIP" line reaching the serial port.
     *
     * Confirmed by instrumenting proc_fork: it walked all of PML4[0..255] and
     * died entering i=256 j=1, with 209941 pages still free. Sharing is also
     * what the rest of the kernel assumes -- vmm_kernel_pml4() exists so kernel
     * threads run on one shared kernel half rather than a private copy. */
    const int kernel_half = (int)((phys_to_virt_base >> 39) & 0x1FF); /* 39 == PML4_SHIFT, private to vmm.c */

    int fork_err = 0;
    for (int i = 0; i < kernel_half; i++) {
        if (!(old_pml4[i] & PAGE_PRESENT)) continue;

        uint64_t *old_pdp = (uint64_t *)phys_to_virt(old_pml4[i] & ~0xFFF);

        uint64_t new_pdp_phys = pmm_alloc_page();
        if (!new_pdp_phys) { fork_err = 1; break; }
        uint64_t *new_pdp = (uint64_t *)phys_to_virt(new_pdp_phys);
        memset(new_pdp, 0, 0x1000);

        for (int j = 0; j < 512; j++) {
            if (!(old_pdp[j] & PAGE_PRESENT)) continue;
            uint64_t *old_pd = (uint64_t *)phys_to_virt(old_pdp[j] & ~0xFFF);

            uint64_t new_pd_phys = pmm_alloc_page();
            if (!new_pd_phys) { fork_err = 1; break; }
            uint64_t *new_pd = (uint64_t *)phys_to_virt(new_pd_phys);
            memset(new_pd, 0, 0x1000);

            for (int k = 0; k < 512; k++) {
                if (!(old_pd[k] & PAGE_PRESENT)) continue;

                if (old_pd[k] & PAGE_HUGE) {
                    new_pd[k] = old_pd[k];
                    continue;
                }

                uint64_t *old_pt = (uint64_t *)phys_to_virt(old_pd[k] & ~0xFFF);

                uint64_t new_pt_phys = pmm_alloc_page();
                if (!new_pt_phys) { fork_err = 1; break; }
                uint64_t *new_pt = (uint64_t *)phys_to_virt(new_pt_phys);
                memcpy(new_pt, old_pt, 0x1000);

                for (int l = 0; l < 512; l++) {
                    if (!(new_pt[l] & PAGE_PRESENT)) continue;
                    if (new_pt[l] & PAGE_WRITE) {
                        new_pt[l] = (new_pt[l] & ~PAGE_WRITE) | PAGE_COW;
                    }
                    if (new_pt[l] & PAGE_COW) {
                        uint64_t was = old_pt[l];
                        old_pt[l] = (was & ~PAGE_WRITE) | PAGE_COW;
                        /* Writing the PTE is not enough: the parent is
                         * executing on these tables at this instant and its
                         * TLB still holds the writable translation we just
                         * revoked, so the parent's next store would bypass
                         * the fault and write into the page the child is
                         * still sharing. That is not theoretical: it made
                         * the very first Zircon compositor child resume
                         * from fork() at a stale address -- the parent's
                         * own printf() had overwritten the child's shared
                         * stack slot -- and re-run the launch loop instead
                         * of execl(). Flush the parent's translation for
                         * every page whose write permission changed. */
                        if (was & PAGE_WRITE)
                            invlpg_va(((uint64_t)i << 39) | ((uint64_t)j << 30) |
                                      ((uint64_t)k << 21) | ((uint64_t)l << 12));
                    }
                }

                new_pd[k] = new_pt_phys | (old_pd[k] & 0xFFF);
            }
            if (fork_err) { pmm_free_page(new_pd_phys); break; }

            new_pdp[j] = new_pd_phys | (old_pdp[j] & (PAGE_PRESENT | PAGE_WRITE | PAGE_USER));
        }
        if (fork_err) { pmm_free_page(new_pdp_phys); break; }

        new_pml4[i] = new_pdp_phys | (old_pml4[i] & (PAGE_PRESENT | PAGE_WRITE | PAGE_USER));
    }

    /* Kernel half is shared verbatim, never cloned or COW'd: those entries are
     * the live page tables the CPU is executing on (the direct map, the kernel
     * image). proc_wait() stops at kernel_half for the same reason. */
    for (int i = kernel_half; i < 512; i++)
        new_pml4[i] = old_pml4[i];

    if (fork_err) {
        /* Walk and free everything we allocated so far (user half only: the
         * kernel half is shared, not ours to free). */
        for (int i = 0; i < kernel_half; i++) {
            if (!(new_pml4[i] & PAGE_PRESENT)) continue;
            uint64_t *pdp = (uint64_t *)phys_to_virt(new_pml4[i] & ~0xFFF);
            for (int j = 0; j < 512; j++) {
                if (!(pdp[j] & PAGE_PRESENT)) continue;
                uint64_t *pd = (uint64_t *)phys_to_virt(pdp[j] & ~0xFFF);
                for (int k = 0; k < 512; k++) {
                    if (!(pd[k] & PAGE_PRESENT)) continue;
                    if (pd[k] & PAGE_HUGE) continue;
                    pmm_free_page(pd[k] & ~0xFFF);
                }
                pmm_free_page(pdp[j] & ~0xFFF);
            }
            pmm_free_page(new_pml4[i] & ~0xFFF);
        }
        pmm_free_page(new_pml4_phys);
        goto fork_fail;
    }

    child->pml4 = (uint64_t *)new_pml4_phys;

    /* The child inherits the parent's descriptors.
     *
     * A descriptor is a small per-process number; what it points at is
     * shared, and that is what the refcounts are for.  Two kinds:
     *
     *   - a file: the same open-file description, so the file offset is
     *     shared too, exactly as POSIX says.  The description is refcounted.
     *   - a pipe endpoint: the same buffer, never a copy -- a byte written
     *     in one has to be visible in the other.  The old deep copy gave
     *     every descriptor a private pipe, which made the readers/writers
     *     counts meaningless and let either side's close tear down a
     *     buffer the other still held.
     */
    for (int i = 0; i < PROC_FD_MAX; i++) {
        if (!parent->fds[i].used) continue;
        child->fds[i] = parent->fds[i];
        if (child->fds[i].type == PROC_FD_FILE) {
            file_table_ref(child->fds[i].file);
        } else if (child->fds[i].pipe) {
            if (child->fds[i].type == PROC_FD_PIPE_R) child->fds[i].pipe->readers++;
            else if (child->fds[i].type == PROC_FD_PIPE_W) child->fds[i].pipe->writers++;
        }
    }

    /* Add as child of parent */
    child->sibling = parent->children;
    parent->children = child;

    /* Inherit parent's linux file descriptors */
    linux_fd_fork_update(parent->pid, child->pid);

    /* Give the child a way to run: capture its user context from the fork()
     * trapframe and start a thread on it.  Before this, fork() built the
     * process and returned its pid, and nothing could ever make the child
     * run -- there was no process scheduler.  The thread *is* the scheduler
     * now (see process.h).
     *
     * Nothing can run the child before this function returns: syscall
     * handlers execute with preemption off and this path never yields, so
     * the child's state is complete by the time the scheduler can pick it.
     *
     * No frame (or a kernel-mode frame) means fork() was called from kernel
     * context -- container_launch_console() does that -- and there is no user
     * context to resume: the child is left without a thread, inert, which is
     * the behaviour every forked child had before. */
    thread_t *self = sched_current();
    int_frame_t *fr = self ? self->syscall_frame : 0;
    if (fr && (fr->cs & 3) == 3) {
        child->ctx.rax = 0;          /* fork() returns 0 in the child */
        child->ctx.rbx = fr->rbx;
        child->ctx.rcx = fr->rcx;
        child->ctx.rdx = fr->rdx;
        child->ctx.rsi = fr->rsi;
        child->ctx.rdi = fr->rdi;
        child->ctx.rbp = fr->rbp;
        child->ctx.r8  = fr->r8;
        child->ctx.r9  = fr->r9;
        child->ctx.r10 = fr->r10;
        child->ctx.r11 = fr->r11;
        child->ctx.r12 = fr->r12;
        child->ctx.r13 = fr->r13;
        child->ctx.r14 = fr->r14;
        child->ctx.r15 = fr->r15;
        child->ctx.rip = fr->rip;     /* the instruction after `int $0x80` */
        child->ctx.cs = fr->cs;       /* ring 3 */
        child->ctx.rflags = fr->rflags;
        child->ctx.rsp = fr->rsp;     /* parent's user stack, COW-cloned */
        child->ctx.ss = fr->ss;
        child->has_ctx = 1;

        int tid = sched_create_thread_proc(child->name, proc_resume_child, child);
        if (tid < 0)
            kprintf("proc: fork: no thread slot for pid %d\n", child->pid);
    }

    return child->pid;

fork_fail:
    /* The slot was filled in from the parent before any allocation was
     * attempted.  Leaving it there would expose a PROC_READY process whose
     * pml4 is the *parent's* live CR3 but which has no thread; a later
     * proc_wait() would then free the parent's page tables.  Discard the
     * whole reservation on every allocation-failure path. */
    memset(child, 0, sizeof(*child));
    child->state = PROC_DEAD;
    return -1;
}

uint64_t proc_exec(uint64_t entry, uint64_t stack_top, int argc, char **argv, char **envp, elf_auxv_info_t *auxv) {
    process_t *p = current_process;
    if (!p) return 0;

    int envc = 0;
    if (envp) {
        while (envp[envc] && envc < 64) envc++;
    }

    uint64_t rsp = elf_setup_stack(stack_top, entry, argc, argv, envc, envp, auxv);

    p->entry = entry;
    p->stack_top = stack_top;
    p->state = PROC_READY;
    strncpy_safe(p->name, argv && argv[0] ? argv[0] : "process", PROC_NAME_MAX);
    return rsp;
}

/* Close a process's descriptors.
 *
 * A process that dies still holds its files and its pipe ends, and the
 * counts those keep are what tells a reader that nobody is going to write
 * any more: the end of a pipe is its writer count reaching zero.  A
 * process that exits without closing them leaves the reader waiting for a
 * writer that no longer exists, so a pipeline never finishes.
 *
 * The descriptors are released by hand rather than through proc_fd_close(),
 * which works on the *current* process -- and this runs for a process that
 * is on its way out. */
static void close_process_fds(process_t *p) {
    /* VFS descriptors are owned by PID independently of the legacy process
     * fd table.  Close them before releasing the legacy descriptors so a
     * dying process cannot leak mount references. */
    vfs_close_for_pid(p->pid);
    for (int i = 0; i < PROC_FD_MAX; i++) {
        if (!p->fds[i].used) continue;
        proc_fd_t fd = p->fds[i];
        p->fds[i].used = 0;
        p->fds[i].type = PROC_FD_NONE;
        p->fds[i].pipe = 0;
        p->fds[i].file = -1;
        if (fd.type == PROC_FD_FILE) {
            file_table_unref(fd.file);
        } else if (fd.pipe && (fd.type == PROC_FD_PIPE_R || fd.type == PROC_FD_PIPE_W)) {
            pipe_close(fd.pipe, fd.type == PROC_FD_PIPE_W);
        }
        /* A shared-memory descriptor (PROC_FD_SHM) keeps its segment: the
         * segment's lifetime is the mapper's business, not the fd's. */
    }
}

int proc_exit(int status) {
    process_t *p = current_process;
    if (!p) return -1;

    close_process_fds(p);
    p->state = PROC_ZOMBIE;
    p->exit_status = status;

    /* Wake parent if waiting */
    if (p->parent && p->parent->state == PROC_SLEEPING) {
        p->parent->state = PROC_READY;
    }

    sched_yield();
    return 0;
}

/* Exit path of a fork()ed child: the process and the thread that owns it die
 * together.  Reached at the end of SYSCALL_EXIT (syscall_irq calls it), from
 * user_mode_force_return via the LSTAR path, and from nowhere else; never
 * returns.
 *
 * Order is the whole point.  The parent waits on the *process*, so the
 * process becomes zombie here -- but it may only do so once this thread can
 * no longer be scheduled, or proc_wait() would free the page tables under a
 * live thread and the next switch-in would load a freed CR3.  Detaching the
 * thread from the process, then marking process and thread zombie in one
 * uninterrupted sequence (no yield between), closes that window: sched_exit()
 * is what finally switches away, and by then both halves are dead. */
void proc_thread_exit_leaf(void) {
    process_t *p = current_process;
    thread_t *t = sched_current();

    if (t) {
        t->proc = 0;
        t->owns_proc = 0;
    }
    current_process = 0;

    if (p) {
        close_process_fds(p);
        p->state = PROC_ZOMBIE;
        p->exit_status = user_mode_last_exit_status();
        if (p->parent && p->parent->state == PROC_SLEEPING)
            p->parent->state = PROC_READY;
    }
    sched_exit(0);
}

/* First entry of a fork()ed child.  The thread was created with the child's
 * process in thread_t::proc, so the scheduler has already made it
 * current_process and loaded its CR3; from here the child is an ordinary user
 * program.  proc_fork() captured the user context from the parent's int $0x80
 * trapframe with rax = 0, so the child returns 0 from fork(). */
void proc_resume_child(void) {
    thread_t *t = sched_current();
    process_t *p = t ? t->proc : 0;
    if (!p || !p->has_ctx) {
        kprintf("proc: child thread without a context\n");
        sched_exit(1);
        return;
    }

    /* This thread's ring-0 entry stack (every int $0x80 and IRQ from the
     * child's user mode lands there), and the exit record: a fork()ed child
     * has no enclosing kernel frame to unwind to, so its user mode returns
     * through proc_thread_exit_leaf. */
    if (!umode_rsp0_alloc()) {
        kprintf("proc: child without a ring-0 stack\n");
        sched_exit(1);
        return;
    }
    umode_child_set_return(proc_thread_exit_leaf, (uint64_t)t->kernel_stack_top);
    user_mode_begin();

    user_mode_enter_ctx(&p->ctx);
    /* Not reached: user_mode_enter_ctx iretqs into the child. */
    for (;;) asm volatile("cli; hlt");
}

/* Send a signal to a process. Returns 0 on success.
 * SIGSTOP -> PROC_SLEEPING (suspended), SIGCONT -> PROC_READY,
 * SIGTERM/SIGKILL -> PROC_ZOMBIE (reaped by parent). */
int proc_kill(int pid, int sig) {
    if (pid <= 0) return -1;
    process_t *target = NULL;
    for (int i = 0; i < PROC_MAX; i++) {
        if (proc_table[i].pid == pid && proc_table[i].state != PROC_DEAD) {
            target = &proc_table[i];
            break;
        }
    }
    if (!target) return -1;
    if (target == current_process) return proc_exit(0);

    switch (sig) {
    case KILL_SIGSTOP:
        target->state = PROC_SLEEPING;
        break;
    case KILL_SIGCONT:
        if (target->state == PROC_SLEEPING)
            target->state = PROC_READY;
        break;
    case KILL_SIGTERM:
    case KILL_SIGKILL:
    default:
        /* Retire the process's thread before it becomes reapable: the parent
         * frees the page tables on reap, and a thread that can still be
         * scheduled must not be left pointing at them. */
        sched_retire_proc_thread(target);
        target->state = PROC_ZOMBIE;
        target->exit_status = 0;
        if (target->parent && target->parent->state == PROC_SLEEPING)
            target->parent->state = PROC_READY;
        break;
    }
    return 0;
}

int proc_wait(int pid, int *status) {
    process_t *p = current_process;
    if (!p) return -1;

    /* A wait for a pid that is not one of our live children can never be
     * satisfied: the table is not going to change, so the loop below used to
     * sleep forever.  POSIX returns -1 for an unknown child; do the same
     * check here so a bad pid (or a second wait after the child was reaped)
     * fails instead of hanging the caller. */
    if (pid > 0) {
        int found = 0;
        for (int i = 0; i < PROC_MAX; i++) {
            process_t *child = &proc_table[i];
            if (child->state == PROC_DEAD) continue;
            if (child->ppid == p->pid && child->pid == pid) { found = 1; break; }
        }
        if (!found) return -1;
    }

    for (;;) {
        for (int i = 0; i < PROC_MAX; i++) {
            process_t *child = &proc_table[i];
            if (child->state == PROC_DEAD) continue;
            if (child->ppid == p->pid && child->state == PROC_ZOMBIE) {
                if (pid > 0 && child->pid != pid) continue;
                if (status) *status = child->exit_status;
                int cpid = child->pid;

                if (child->pml4) {
                    /* Walk and free page tables without vmm_lock (single-threaded).
                     * The kernel half is shared with the parent since fork()
                     * stopped copying it, so freeing it here would pull the
                     * running kernel's own page tables out from under it. */
                    const int kernel_half = (int)((phys_to_virt_base >> 39) & 0x1FF);
                    uint64_t *pml4 = (uint64_t *)phys_to_virt((uint64_t)child->pml4);
                    for (int pt = 0; pt < kernel_half; pt++) {
                        if (!(pml4[pt] & PAGE_PRESENT)) continue;
                        uint64_t *pdp = (uint64_t *)phys_to_virt(pml4[pt] & ~0xFFF);
                        for (int pd = 0; pd < 512; pd++) {
                            if (!(pdp[pd] & PAGE_PRESENT)) continue;
                            uint64_t *pd_t = (uint64_t *)phys_to_virt(pdp[pd] & ~0xFFF);
                            for (int pt2 = 0; pt2 < 512; pt2++) {
                                if (!(pd_t[pt2] & PAGE_PRESENT)) continue;
                                if (pd_t[pt2] & (1ULL << 7)) continue;
                                uint64_t *pt_t = (uint64_t *)phys_to_virt(pd_t[pt2] & ~0xFFF);
                                for (int l = 0; l < 512; l++) {
                                    if (pt_t[l] & PAGE_PRESENT) {
                                        /* Skip COW pages — sibling may still reference them */
                                        if (pt_t[l] & PAGE_COW) continue;
                                        uint64_t leaf_phys = pt_t[l] & ~0xFFF;
                                        /* Free only the pages the child
                                         * owns.  The fork marked the
                                         * *writable* pages COW, so the
                                         * read-only ones — the program
                                         * text — were inherited as the
                                         * very same physical page.  Those
                                         * are still mapped by the parent,
                                         * and freeing one pulls the
                                         * parent's code out from under
                                         * the running kernel: the parent's
                                         * text page came back zeroed and
                                         * the parent died executing it.
                                         * The child's exec() had already
                                         * replaced its mapping for the
                                         * text, so the page it still
                                         * shares with the parent is
                                         * exactly the one the parent
                                         * needs. */
                                        uint64_t vaddr = ((uint64_t)pt << 39) |
                                                        ((uint64_t)pd << 30) |
                                                        ((uint64_t)pt2 << 21) |
                                                        ((uint64_t)l << 12);
                                        uint64_t parent_phys = 0;
                                        if (vmm_get_mapping(vaddr, &parent_phys, 0) == 0 &&
                                            parent_phys == leaf_phys)
                                            continue;
                                        pmm_free_page(leaf_phys);
                                    }
                                }
                                pmm_free_page(virt_to_phys((uint64_t)pt_t));
                            }
                            pmm_free_page(virt_to_phys((uint64_t)pd_t));
                        }
                        pmm_free_page(virt_to_phys((uint64_t)pdp));
                    }
                    pmm_free_page((uint64_t)child->pml4);
                }
                memset(child, 0, sizeof(process_t));
                return cpid;
            }
        }
        /* A fork()ed child runs on its own thread, so nothing wakes the
         * parent's *thread* when it exits: proc_exit() only ever set the
         * parent process ready, while the parent's thread sat in
         * THREAD_BLOCKED with sleep_until = -1 -- never woken, which is why
         * the parent used to hang here forever.  Poll a tick at a time
         * instead; 10ms is the scheduler's own granularity and it is what
         * lets both sides make progress. */
        p->state = PROC_SLEEPING;
        sched_sleep_ms(10);
    }
}

void proc_reap(void) {
    for (int i = 0; i < PROC_MAX; i++) {
        if (proc_table[i].state == PROC_ZOMBIE) {
            proc_table[i].state = PROC_DEAD;
        }
    }
}

process_t *proc_current(void) { return current_process; }
int proc_getpid(void) { return current_process ? current_process->pid : 0; }
int proc_getppid(void) { return current_process ? current_process->ppid : 0; }

process_t *proc_get(int pid) {
    for (int i = 0; i < PROC_MAX; i++)
        if (proc_table[i].pid == pid && proc_table[i].state != PROC_DEAD)
            return &proc_table[i];
    return 0;
}

int proc_fd_alloc(void) {
    process_t *p = current_process;
    if (!p) return -1;
    /* fds 0-2 are the console by convention: sys_read() treats fd 0 as the
     * tty and sys_write() prints, both without consulting this table.  A
     * pipe that lands there can never be read -- the probe in the shell
     * measured exactly that as "sys_pipe read returns 1 garbage byte" --
     * so allocation starts at 3, the way POSIX reserves 0-2. */
    for (int i = 3; i < PROC_FD_MAX; i++) {
        if (!p->fds[i].used) {
            p->fds[i].used = 1;
            p->fds[i].type = PROC_FD_NONE;
            p->fds[i].file = -1;
            return i;
        }
    }
    return -1;
}

int proc_fd_close(int fd) {
    process_t *p = current_process;
    if (!p || fd < 0 || fd >= PROC_FD_MAX) return -1;
    if (!p->fds[fd].used) return 0;
    if (p->fds[fd].type == PROC_FD_FILE) {
        /* A file descriptor holds a reference to the open-file description;
         * the description goes away with the last one. */
        file_table_unref(p->fds[fd].file);
    } else if (p->fds[fd].pipe) {
        /* Only real pipe endpoints (types 1/2) go through pipe_close.  shm
         * descriptors (type 3) hold a shm_segment_t in the same field; a
         * pipe_close() there decrements "readers" 0x1000 bytes past the
         * 16-byte header -- inside the mapped data -- and can free a page
         * another process is still using. */
        if (p->fds[fd].type == PROC_FD_PIPE_R || p->fds[fd].type == PROC_FD_PIPE_W)
            pipe_close(p->fds[fd].pipe, p->fds[fd].type == PROC_FD_PIPE_W);
        p->fds[fd].pipe = 0;
    }
    p->fds[fd].used = 0;
    p->fds[fd].type = PROC_FD_NONE;
    p->fds[fd].inode = 0;
    p->fds[fd].pos = 0;
    p->fds[fd].file = -1;
    return 0;
}

proc_fd_t *proc_fd_get(int fd) {
    process_t *p = current_process;
    if (!p || fd < 0 || fd >= PROC_FD_MAX) return 0;
    if (!p->fds[fd].used) return 0;
    return &p->fds[fd];
}

int proc_fd_dup(int oldfd) {
    /* The syscall passes the user's fd straight through.  Without a range
     * check a negative or huge oldfd indexes outside the descriptor array
     * (fds[-1] lands on unrelated process_t fields), and a garbage "type"
     * can send file_table_ref()/pipe_close() through a bogus pointer. */
    if (!current_process || oldfd < 0 || oldfd >= PROC_FD_MAX ||
        !current_process->fds[oldfd].used) return -1;
    int newfd = proc_fd_alloc();
    if (newfd < 0) return -1;
    current_process->fds[newfd] = current_process->fds[oldfd];
    current_process->fds[newfd].used = 1;
    if (current_process->fds[newfd].type == PROC_FD_FILE)
        file_table_ref(current_process->fds[newfd].file);
    pipe_t *p = current_process->fds[newfd].pipe;
    if (p) {
        if (current_process->fds[newfd].type == PROC_FD_PIPE_R) p->readers++;
        if (current_process->fds[newfd].type == PROC_FD_PIPE_W) p->writers++;
    }
    return newfd;
}

int proc_fd_dup2(int oldfd, int newfd) {
    if (!current_process || oldfd < 0 || oldfd >= PROC_FD_MAX ||
        !current_process->fds[oldfd].used) return -1;
    if (oldfd == newfd) return newfd;
    if (newfd < 0 || newfd >= PROC_FD_MAX) return -1;
    /* Close the target fd first if open */
    proc_fd_close(newfd);
    current_process->fds[newfd] = current_process->fds[oldfd];
    current_process->fds[newfd].used = 1;
    if (current_process->fds[newfd].type == PROC_FD_FILE)
        file_table_ref(current_process->fds[newfd].file);
    pipe_t *p = current_process->fds[newfd].pipe;
    if (p) {
        if (current_process->fds[newfd].type == PROC_FD_PIPE_R) p->readers++;
        if (current_process->fds[newfd].type == PROC_FD_PIPE_W) p->writers++;
    }
    return newfd;
}

/* ── Shared memory ── */

#define FD_SHM 3

typedef struct shm_segment {
    uint64_t phys;    /* physical address of first data page */
    int pages;        /* number of 4K pages */
    int refcount;
} __attribute__((packed)) shm_segment_t;

int shm_create(int size) {
    if (size <= 0 || size > 1024 * 1024) return -1;
    int pages = (size + 0xFFF) / 0x1000;

    uint64_t seg_phys = pmm_alloc_page();
    if (!seg_phys) return -1;
    shm_segment_t *seg = (shm_segment_t *)phys_to_virt(seg_phys);
    memset(seg, 0, sizeof(shm_segment_t));
    seg->pages = pages;
    seg->refcount = 0;
    seg->phys = 0;

    seg->phys = pmm_alloc_pages(pages);
    if (!seg->phys) {
        pmm_free_page(seg_phys);
        return -1;
    }

    int fd = proc_fd_alloc();
    if (fd < 0) {
        pmm_free_pages(seg->phys, pages);
        pmm_free_page(seg_phys);
        return -1;
    }
    current_process->fds[fd].type = FD_SHM;
    current_process->fds[fd].pipe = (pipe_t *)seg;
    return fd;
}

void *shm_map(int fd) {
    process_t *p = current_process;
    if (!p || fd < 0 || fd >= PROC_FD_MAX) return 0;
    if (p->fds[fd].type != FD_SHM) return 0;
    shm_segment_t *seg = (shm_segment_t *)p->fds[fd].pipe;
    if (!seg || !seg->phys) return 0;

    uint64_t base = p->mmap_base;
    uint64_t cur = base;
    for (int i = 0; i < seg->pages; i++) {
        uint64_t page_phys = seg->phys + i * 0x1000;
        /* PAGE_USER matters: vmm_map_page() stores the caller's flags
         * verbatim, so without it the page is supervisor-only and the
         * first user access faults (err=7, CR2 at mmap_base). */
        if (vmm_map_page(cur, page_phys, PAGE_PRESENT | PAGE_WRITE | PAGE_USER) < 0)
            return 0;
        cur += 0x1000;
    }
    seg->refcount++;
    p->mmap_base = cur;
    return (void *)base;
}

/* ── Pipe implementation ── */

int pipe_create(int fd[2]) {
    /* The pipe is 4 KiB of buffer plus five counters, so it does NOT fit in
     * a page: allocating one page for it put the counters in the *next*
     * page.  That page is whatever the allocator handed out next -- a
     * process's page table, once -- and a pipe's writer count inside a
     * PML4 entry is how the reaper ended up walking a corrupted page
     * table and taking a general protection fault.  The same mistake as
     * the one in xs_screen_create() (see AGENTS.md): allocate the pages
     * the struct actually needs. */
    uint64_t p_phys = pmm_alloc_pages(PIPE_PAGES);
    if (!p_phys) return -1;
    pipe_t *p = (pipe_t *)p_phys;
    /* Reach the page through the HHDM: p is a *physical* address and the low
     * half of the address space is the caller's program (see proc_fork's
     * note). Writing p->field directly faults on the user image at 0x400000+
     * with err=present+write, e.g. CR2=0x405000 for the first field past the
     * buffer, which is why sys_pipe() never survived a first call. */
    pipe_t *pipe_virt = (pipe_t *)phys_to_virt((uint64_t)p);
    memset(pipe_virt, 0, sizeof(pipe_t));
    pipe_virt->readers = 1;
    pipe_virt->writers = 1;
    pipe_virt->open = 1;

    int r = proc_fd_alloc();
    int w = proc_fd_alloc();
    if (r < 0 || w < 0) {
        /* proc_fd_alloc() marks the slot used before we know whether the
         * second one is available.  Leave it allocated and the failed pipe
         * permanently eats the last free descriptor. */
        if (r >= 0) proc_fd_close(r);
        pmm_free_pages(p_phys, PIPE_PAGES);
        return -1;
    }

    current_process->fds[r].type = 1;
    current_process->fds[r].pipe = pipe_virt;
    current_process->fds[w].type = 2;
    current_process->fds[w].pipe = pipe_virt;

    fd[0] = r;
    fd[1] = w;
    return 0;
}

/* Read from a pipe.
 *
 * A pipe read blocks while there is nothing to read and the pipe still has
 * a writer, and reports end-of-file when the last writer is gone.
 * We copy contiguous spans from the circular buffer in one memcpy rather than
 * one byte at a time, which matters when transferring large outputs (e.g. the
 * shell's command output via pipeline). */
int pipe_read(pipe_t *p, uint8_t *buf, int len) {
    if (!p || !p->open || len <= 0) return 0;
    int total = 0;
    while (total < len) {
        int rpos = p->rpos, wpos = p->wpos;
        if (rpos != wpos) {
            /* How many contiguous bytes are available before wrap-around? */
            int avail = (wpos > rpos) ? (wpos - rpos)
                                      : (PROC_PIPE_BUF - rpos);
            int want  = len - total;
            int chunk = avail < want ? avail : want;
            memcpy(buf + total, p->buf + rpos, (size_t)chunk);
            p->rpos = (rpos + chunk) % PROC_PIPE_BUF;
            total  += chunk;
            continue;
        }
        /* Buffer empty. */
        if (p->writers <= 0) break;   /* EOF: last writer closed */
        sched_yield();
        if (!p->open) break;
    }
    return total;
}

int pipe_write(pipe_t *p, const uint8_t *buf, int len) {
    if (!p || !p->open || len <= 0) return -1;
    if (!p->readers) return -1;
    int total = 0;
    while (total < len) {
        int wpos = p->wpos, rpos = p->rpos;
        int next = (wpos + 1) % PROC_PIPE_BUF;
        if (next == rpos) {
            /* Buffer full — yield and retry. */
            sched_yield();
            if (!p->readers) return total;
            continue;
        }
        /* How many contiguous free slots before wrap-around or the read cursor? */
        int free_contig = (rpos > wpos) ? (rpos - wpos - 1)
                                        : (PROC_PIPE_BUF - wpos - (rpos == 0 ? 1 : 0));
        if (free_contig <= 0) free_contig = 1; /* at least the one slot we know is free */
        int want  = len - total;
        int chunk = free_contig < want ? free_contig : want;
        memcpy(p->buf + wpos, buf + total, (size_t)chunk);
        p->wpos  = (wpos + chunk) % PROC_PIPE_BUF;
        total   += chunk;
    }
    return total;
}

void pipe_close(pipe_t *p, int writer) {
    if (!p) return;
    if (writer) p->writers--;
    else p->readers--;
    if (p->readers == 0 && p->writers == 0) {
        p->open = 0;
        pmm_free_pages(virt_to_phys((uint64_t)p), PIPE_PAGES);
    }
}

/* ── Task / security levels ── */

int proc_set_level(int pid, proc_level_t level) {
    if (level < LEVEL_CONTAINER || level > LEVEL_KERNEL) return -1;
    for (int i = 0; i < PROC_MAX; i++) {
        if (proc_table[i].pid == pid && proc_table[i].state != PROC_DEAD) {
            proc_table[i].level = level;
            return 0;
        }
    }
    return -1;
}

proc_level_t proc_get_level(int pid) {
    for (int i = 0; i < PROC_MAX; i++) {
        if (proc_table[i].pid == pid && proc_table[i].state != PROC_DEAD)
            return proc_table[i].level;
    }
    /* Unreachable pid.  Report LEVEL_KERNEL rather than LEVEL_CONTAINER: the
     * authorization check must never be handed a low level for a pid that
     * does not exist, or `kill <any number>` would always be permitted.
     * Denying is the safe direction.  systemm_level_of() checks existence
     * separately and reports -1, so this fallback is only reached by callers
     * that did not. */
    return LEVEL_KERNEL;
}

/* Does a live task with this pid exist?  Needed to tell "no such task" apart
 * from "that task is above your level" -- without it, an unreachable pid
 * reports the fallback level and the error message blames the wrong thing. */
int proc_exists(int pid) {
    for (int i = 0; i < PROC_MAX; i++) {
        if (proc_table[i].pid == pid && proc_table[i].state != PROC_DEAD)
            return 1;
    }
    return 0;
}

/* Look up a task by pid and copy its name into buf.
 * Returns 0 on success, -1 if not found. */
int proc_get_pid_name(int pid, char *buf, int len) {
    for (int i = 0; i < PROC_MAX; i++) {
        if (proc_table[i].pid == pid && proc_table[i].state != PROC_DEAD) {
            strncpy_safe(buf, proc_table[i].name, len);
            return 0;
        }
    }
    return -1;
}

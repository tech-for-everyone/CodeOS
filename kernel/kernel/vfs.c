#include "vfs.h"
#include "process.h"
#include "kprintf.h"
#include "string.h"
#include "spinlock.h"

static vfs_mount_t mounts[VFS_MAX_MOUNTS];
static vfs_fd_t    fds[VFS_MAX_FDS];
static int         mount_count;
static spinlock_t  vfs_lock = SPINLOCK_INIT;

void vfs_init(void) {
    spin_lock(&vfs_lock);
    memset(mounts, 0, sizeof(mounts));
    memset(fds, 0, sizeof(fds));
    mount_count = 0;
    spin_unlock(&vfs_lock);
    kprintf("vfs: initialized (%d fds, %d mounts)\n", VFS_MAX_FDS, VFS_MAX_MOUNTS);
}

/* Return the index of the longest-prefix mount that covers @path, -1 if none.
 * Caller must hold vfs_lock. */
static int find_mount_locked(const char *path) {
    int best = -1, best_len = 0;
    for (int i = 0; i < mount_count; i++) {
        if (!mounts[i].in_use) continue;
        int len = (int)strlen(mounts[i].path);
        /* Accept "/mnt/foo" as a prefix of "/mnt/foo/bar" but not "/mnt/foobar". */
        if (strncmp(path, mounts[i].path, len) == 0 &&
            (path[len] == '/' || path[len] == '\0' || len == 1) &&
            len > best_len) {
            best = i;
            best_len = len;
        }
    }
    return best;
}

int vfs_open(const char *path, int flags, ...) {
    if (!path) return -1;

    spin_lock(&vfs_lock);
    int mi = find_mount_locked(path);
    if (mi < 0) { spin_unlock(&vfs_lock); return -1; }

    int id = -1;
    for (int i = 0; i < VFS_MAX_FDS; i++) {
        if (!fds[i].in_use) { id = i; break; }
    }
    if (id < 0) { spin_unlock(&vfs_lock); return -1; }

    memset(&fds[id], 0, sizeof(vfs_fd_t));
    fds[id].id       = id;
    fds[id].flags    = flags;
    fds[id].mount_id = mi;
    fds[id].pos      = 0;
    fds[id].in_use   = 1;
    fds[id].pid      = current_process ? current_process->pid : 0;
    strncpy_safe(fds[id].path, path, VFS_MAX_PATH);
    spin_unlock(&vfs_lock);

    if (mounts[mi].ops && mounts[mi].ops->open) {
        int r = mounts[mi].ops->open(path, flags);
        if (r < 0) {
            spin_lock(&vfs_lock);
            fds[id].in_use = 0;
            spin_unlock(&vfs_lock);
            return r;
        }
    }
    return id;
}

int vfs_close(int fd) {
    if (fd < 0 || fd >= VFS_MAX_FDS) return -1;

    spin_lock(&vfs_lock);
    if (!fds[fd].in_use) { spin_unlock(&vfs_lock); return -1; }
    int mi = fds[fd].mount_id;
    fds[fd].in_use = 0;
    spin_unlock(&vfs_lock);

    if (mi >= 0 && mi < VFS_MAX_MOUNTS &&
        mounts[mi].ops && mounts[mi].ops->close)
        mounts[mi].ops->close(fd);
    return 0;
}

int vfs_read(int fd, void *buf, int count) {
    if (fd < 0 || fd >= VFS_MAX_FDS || !buf || count <= 0) return -1;
    if (!fds[fd].in_use) return -1;
    int mi = fds[fd].mount_id;
    if (mi >= 0 && mi < VFS_MAX_MOUNTS && mounts[mi].ops && mounts[mi].ops->read)
        return mounts[mi].ops->read(fd, buf, count);
    return -1;
}

int vfs_write(int fd, const void *buf, int count) {
    if (fd < 0 || fd >= VFS_MAX_FDS || !buf || count <= 0) return -1;
    if (!fds[fd].in_use) return -1;
    int mi = fds[fd].mount_id;
    if (mi >= 0 && mi < VFS_MAX_MOUNTS && mounts[mi].ops && mounts[mi].ops->write)
        return mounts[mi].ops->write(fd, buf, count);
    return -1;
}

int vfs_seek(int fd, int offset, int whence) {
    if (fd < 0 || fd >= VFS_MAX_FDS || !fds[fd].in_use) return -1;
    int mi = fds[fd].mount_id;
    if (mi >= 0 && mi < VFS_MAX_MOUNTS && mounts[mi].ops && mounts[mi].ops->seek)
        return mounts[mi].ops->seek(fd, offset, whence);
    return -1;
}

int vfs_fstat(int fd, void *buf) {
    if (fd < 0 || fd >= VFS_MAX_FDS || !fds[fd].in_use || !buf) return -1;
    int mi = fds[fd].mount_id;
    if (mi >= 0 && mi < VFS_MAX_MOUNTS && mounts[mi].ops && mounts[mi].ops->fstat)
        return mounts[mi].ops->fstat(fd, buf);
    return -1;
}

int vfs_stat(const char *path, void *buf) {
    if (!path || !buf) return -1;
    int fd = vfs_open(path, O_RDONLY);
    if (fd < 0) return -1;
    int r = vfs_fstat(fd, buf);
    vfs_close(fd);
    return r;
}

int vfs_mkdir(const char *path, uint32_t mode) {
    if (!path) return -1;
    spin_lock(&vfs_lock);
    int mi = find_mount_locked(path);
    spin_unlock(&vfs_lock);
    if (mi < 0) return -1;
    if (mounts[mi].ops && mounts[mi].ops->mkdir_vfs)
        return mounts[mi].ops->mkdir_vfs(path);
    (void)mode;
    return -1;
}

int vfs_unlink(const char *path) {
    if (!path) return -1;
    spin_lock(&vfs_lock);
    int mi = find_mount_locked(path);
    spin_unlock(&vfs_lock);
    if (mi < 0) return -1;
    if (mounts[mi].ops && mounts[mi].ops->unlink)
        return mounts[mi].ops->unlink(path);
    return -1;
}

int vfs_rename(const char *oldp, const char *newp) {
    if (!oldp || !newp) return -1;
    spin_lock(&vfs_lock);
    int mi = find_mount_locked(oldp);
    spin_unlock(&vfs_lock);
    if (mi < 0) return -1;
    if (mounts[mi].ops && mounts[mi].ops->rename)
        return mounts[mi].ops->rename(oldp, newp);
    return -1;
}

int vfs_readdir(int fd, void *buf) {
    if (fd < 0 || fd >= VFS_MAX_FDS || !fds[fd].in_use || !buf) return -1;
    int mi = fds[fd].mount_id;
    if (mi >= 0 && mi < VFS_MAX_MOUNTS && mounts[mi].ops && mounts[mi].ops->readdir)
        return mounts[mi].ops->readdir(fd, buf);
    return -1;
}

int vfs_ioctl(int fd, int req, void *arg) {
    if (fd < 0 || fd >= VFS_MAX_FDS || !fds[fd].in_use) return -1;
    int mi = fds[fd].mount_id;
    if (mi >= 0 && mi < VFS_MAX_MOUNTS && mounts[mi].ops && mounts[mi].ops->ioctl)
        return mounts[mi].ops->ioctl(fd, req, arg);
    return -1;
}

int vfs_mount(const char *path, vfs_ops_t *ops, const char *name) {
    if (!path || !ops) return -1;

    spin_lock(&vfs_lock);
    /* Reject duplicate mount points. */
    for (int i = 0; i < mount_count; i++) {
        if (mounts[i].in_use && strcmp(mounts[i].path, path) == 0) {
            spin_unlock(&vfs_lock);
            return -1;
        }
    }
    for (int i = 0; i < VFS_MAX_MOUNTS; i++) {
        if (!mounts[i].in_use) {
            memset(&mounts[i], 0, sizeof(vfs_mount_t));
            strncpy_safe(mounts[i].path, path, VFS_MAX_PATH);
            if (name) strncpy_safe(mounts[i].name, name, sizeof(mounts[i].name));
            mounts[i].ops    = ops;
            mounts[i].in_use = 1;
            if (i >= mount_count) mount_count = i + 1;
            spin_unlock(&vfs_lock);
            kprintf("vfs: mount %s at %s\n", name ? name : "?", path);
            return 0;
        }
    }
    spin_unlock(&vfs_lock);
    return -1;
}

int vfs_umount(const char *path) {
    if (!path) return -1;
    spin_lock(&vfs_lock);
    for (int i = 0; i < mount_count; i++) {
        if (mounts[i].in_use && strcmp(mounts[i].path, path) == 0) {
            mounts[i].in_use = 0;
            spin_unlock(&vfs_lock);
            kprintf("vfs: umount %s\n", path);
            return 0;
        }
    }
    spin_unlock(&vfs_lock);
    return -1;
}

/** vfs_fd_pid - Return the PID that owns @fd, or 0 if none. */
int vfs_fd_pid(int fd) {
    if (fd < 0 || fd >= VFS_MAX_FDS || !fds[fd].in_use) return 0;
    return fds[fd].pid;
}

/** vfs_close_for_pid - Close all VFS file descriptors owned by @pid.
 *
 * Called from proc_exit() so that dying processes do not leak fds and
 * starve future open() calls.
 */
void vfs_close_for_pid(int pid) {
    for (int i = 0; i < VFS_MAX_FDS; i++) {
        if (fds[i].in_use && fds[i].pid == pid)
            vfs_close(i);
    }
}

/** vfs_dump_mounts - Print the mount table to the kernel log. */
void vfs_dump_mounts(void) {
    kprintf("VFS mounts (%d/%d):\n", mount_count, VFS_MAX_MOUNTS);
    for (int i = 0; i < mount_count; i++) {
        if (!mounts[i].in_use) continue;
        kprintf("  [%d] %s -> %s\n", i, mounts[i].path, mounts[i].name);
    }
}

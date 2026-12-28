#include "vfs.h"
#include "process.h"
#include "fs.h"
#include "ext2.h"
#include "mm.h"
#include "kprintf.h"
#include "string.h"
#include "spinlock.h"
#include "compat.h"

/*
 * CodeOS VFS core
 * ----------------
 *
 * The VFS owns the namespace and the kernel-visible descriptor table.  A
 * storage driver only sees a canonical path and a driver-private handle.  The
 * first mount is the CodeOS merged filesystem (the in-memory image over an
 * optional ext2 volume); future filesystems can register a more-specific
 * mount without changing callers.
 */

#define VFS_ROOT_IO_MAX FS_CONTENT_MAX

static vfs_mount_t mounts[VFS_MAX_MOUNTS];
static vfs_fd_t    fds[VFS_MAX_FDS];
static int         mount_count;
static spinlock_t  vfs_lock = SPINLOCK_INIT;

static char active_user[PROC_USER_MAX] = "liveuser";
static char active_home[VFS_MAX_PATH] = "/root/home/liveuser";
static char kernel_cwd[VFS_MAX_PATH] = "/";

static int vfs_root_open(const char *path, int flags);
static int vfs_root_close(int fd);
static int vfs_root_read(int fd, void *buf, int count);
static int vfs_root_write(int fd, const void *buf, int count);
static int vfs_root_seek(int fd, int offset, int whence);
static int vfs_root_fstat(int fd, void *buf);
static int vfs_root_mkdir(const char *path);
static int vfs_root_unlink(const char *path);
static int vfs_root_rename(const char *oldp, const char *newp);
static int vfs_root_readdir(int fd, void *ent);

static vfs_ops_t root_ops = {
    .open = vfs_root_open,
    .close = vfs_root_close,
    .read = vfs_root_read,
    .write = vfs_root_write,
    .seek = vfs_root_seek,
    .fstat = vfs_root_fstat,
    .mkdir_vfs = vfs_root_mkdir,
    .unlink = vfs_root_unlink,
    .rename = vfs_root_rename,
    .readdir = vfs_root_readdir,
    .ioctl = NULL,
};

static int valid_user_component(const char *name) {
    int n = 0;
    if (!name || !name[0]) return 0;
    for (; name[n]; n++) {
        char c = name[n];
        if (n >= PROC_USER_MAX - 1) return 0;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.'))
            return 0;
    }
    return n > 0;
}

const char *vfs_default_user(void) {
    return active_user;
}

const char *vfs_active_home(void) {
    return active_home;
}

static const char *context_user(void) {
    if (current_process && current_process->username[0] &&
        valid_user_component(current_process->username))
        return current_process->username;
    return active_user;
}

static int make_home_for_user(const char *user, char *out, size_t out_size) {
    static const char prefix[] = "/root/home/";
    size_t plen = sizeof(prefix) - 1;
    size_t ulen = strlen(user);
    if (!out || out_size == 0 || plen + ulen + 1 > out_size) return -1;
    memcpy(out, prefix, plen);
    memcpy(out + plen, user, ulen);
    out[plen + ulen] = 0;
    return 0;
}

int vfs_set_active_user(const char *name) {
    if (!valid_user_component(name)) return -1;
    if (strlcpy(active_user, name, sizeof(active_user)) >= sizeof(active_user))
        return -1;
    if (make_home_for_user(active_user, active_home, sizeof(active_home)) < 0)
        return -1;

    /* A login selection happens after fs_init(), so make the selected home
     * available when the backing filesystem is ready.  Failure is harmless
     * during early boot, before fs_init() has created the root node. */
    (void)fs_path_mkdir(active_home);
    if (current_process)
        strncpy_safe(current_process->username, active_user,
                     sizeof(current_process->username));
    return 0;
}

/* Append one normalized path component.  @starts stores component starts so
 * '..' can remove a component without rescanning or accidentally escaping /. */
static int append_component(char *out, int *pos, int *depth, int starts[],
                            const char *component, int len) {
    if (len == 0) return 0;
    if (len == 1 && component[0] == '.') return 0;
    if (len == 2 && component[0] == '.' && component[1] == '.') {
        if (*depth > 0) {
            *pos = starts[--(*depth)];
            out[*pos] = 0;
        }
        return 0;
    }
    if (*depth >= 128 || *pos + len + 2 >= VFS_MAX_PATH) return -1;
    starts[(*depth)++] = *pos;
    out[(*pos)++] = '/';
    memcpy(out + *pos, component, (size_t)len);
    *pos += len;
    out[*pos] = 0;
    return 0;
}

int vfs_resolve_path(const char *path, char *out, size_t out_size) {
    char joined[VFS_MAX_PATH * 2];
    char normalized[VFS_MAX_PATH];
    char aliased[VFS_MAX_PATH];
    char legacy[VFS_MAX_PATH];
    char home[VFS_MAX_PATH];
    char tilde_path[VFS_MAX_PATH * 2];
    int starts[128];
    int pos = 0;
    int depth = 0;
    const char *base = kernel_cwd;
    const char *user = context_user();

    if (!path || !out || out_size < 2) return -1;
    if (current_process && current_process->cwd[0]) base = current_process->cwd;
    if (make_home_for_user(user, home, sizeof(home)) < 0) return -1;

    /* Expand a leading '~' before component normalization.  `$USER` is
     * expanded as a component below, so both /root/home/$USER and ~/ work. */
    const char *input = path;
    if (path[0] == '~' && (path[1] == 0 || path[1] == '/')) {
        int n = snprintf(tilde_path, sizeof(tilde_path), "%s%s", home, path + 1);
        if (n < 0 || n >= (int)sizeof(tilde_path)) return -1;
        input = tilde_path;
    }

    if (input[0] == '/') {
        if (strlcpy(joined, input, sizeof(joined)) >= sizeof(joined)) return -1;
    } else if (input[0] == 0) {
        if (strlcpy(joined, base, sizeof(joined)) >= sizeof(joined)) return -1;
    } else {
        int n = snprintf(joined, sizeof(joined), "%s/%s", base, input);
        if (n < 0 || n >= (int)sizeof(joined)) return -1;
    }

    normalized[0] = 0;
    const char *p = joined;
    while (*p) {
        while (*p == '/') p++;
        if (!*p) break;
        const char *component = p;
        while (*p && *p != '/') p++;
        int len = (int)(p - component);
        const char *replacement = component;
        int replacement_len = len;
        if (len == 5 && strncmp(component, "$USER", 5) == 0) {
            replacement = user;
            replacement_len = (int)strlen(user);
        }
        if (append_component(normalized, &pos, &depth, starts,
                             replacement, replacement_len) < 0)
            return -1;
    }
    if (pos == 0) {
        normalized[0] = '/';
        normalized[1] = 0;
    }

    /* /home remains a compatibility alias, but the canonical namespace is
     * /root/home.  Direct kernel fs_mkdir() calls are not rewritten; only VFS
     * clients use this compatibility mapping. */
    if (strcmp(normalized, "/home") == 0) {
        strlcpy(aliased, "/root/home", sizeof(aliased));
    } else if (strncmp(normalized, "/home/", 6) == 0) {
        int n = snprintf(aliased, sizeof(aliased), "/root/home/%s",
                         normalized + 6);
        if (n < 0 || n >= (int)sizeof(aliased)) return -1;
    } else {
        if (strlcpy(aliased, normalized, sizeof(aliased)) >= sizeof(aliased))
            return -1;
    }

    /* Legacy CodeOS app compatibility: translate old home-layout assumptions
     * to the modern /root/home/$USER namespace. */
    if (compat_resolve_legacy_path(aliased, legacy, (int)sizeof(legacy)) < 0)
        return -1;

    if (strlen(legacy) + 1 > out_size) return -1;
    memcpy(out, legacy, strlen(legacy) + 1);
    return 0;
}

int vfs_set_cwd(const char *path) {
    char canonical[VFS_MAX_PATH];
    int size = 0;
    int is_dir = 0;
    if (vfs_resolve_path(path, canonical, sizeof(canonical)) < 0) return -1;
    if (fs_path_info(canonical, &size, &is_dir) < 0 || !is_dir) return -1;
    if (current_process) {
        strncpy_safe(current_process->cwd, canonical,
                     sizeof(current_process->cwd));
        return 0;
    }
    if (strlcpy(kernel_cwd, canonical, sizeof(kernel_cwd)) >= sizeof(kernel_cwd))
        return -1;
    return 0;
}

int vfs_get_cwd(char *out, size_t out_size) {
    const char *cwd = kernel_cwd;
    if (current_process && current_process->cwd[0]) cwd = current_process->cwd;
    if (!out || out_size == 0 || strlen(cwd) + 1 > out_size) return -1;
    memcpy(out, cwd, strlen(cwd) + 1);
    return 0;
}

static uint64_t path_inode(const char *path) {
    uint64_t h = 1469598103934665603ULL;
    for (size_t i = 0; path && path[i]; i++) {
        h ^= (uint8_t)path[i];
        h *= 1099511628211ULL;
    }
    return h ? h : 1;
}

static int fd_state(int fd, vfs_fd_t *out) {
    if (!out || fd < 0 || fd >= VFS_MAX_FDS) return -1;
    spin_lock(&vfs_lock);
    if (!fds[fd].in_use) {
        spin_unlock(&vfs_lock);
        return -1;
    }
    *out = fds[fd];
    spin_unlock(&vfs_lock);
    return 0;
}

static int fd_update_position(int fd, int position) {
    spin_lock(&vfs_lock);
    if (fd < 0 || fd >= VFS_MAX_FDS || !fds[fd].in_use) {
        spin_unlock(&vfs_lock);
        return -1;
    }
    fds[fd].pos = position;
    spin_unlock(&vfs_lock);
    return 0;
}

static int fd_refresh_stat(int fd, const char *path) {
    int size = 0;
    int is_dir = 0;
    if (fs_path_info(path, &size, &is_dir) < 0) return -1;
    spin_lock(&vfs_lock);
    if (fd < 0 || fd >= VFS_MAX_FDS || !fds[fd].in_use) {
        spin_unlock(&vfs_lock);
        return -1;
    }
    fds[fd].size = (uint64_t)(size < 0 ? 0 : size);
    fds[fd].mode = (uint32_t)(is_dir ? (S_IFDIR | 0755) : (S_IFREG | 0644));
    fds[fd].inode = path_inode(path);
    spin_unlock(&vfs_lock);
    return 0;
}

static int root_access_writable(int flags) {
    return (flags & 3) == O_WRONLY || (flags & 3) == O_RDWR;
}

static int vfs_root_open(const char *path, int flags) {
    int size = 0;
    int is_dir = 0;
    if (fs_path_info(path, &size, &is_dir) < 0) {
        if (!(flags & O_CREAT) || fs_path_create(path) < 0) return -1;
        is_dir = 0;
    }
    if (is_dir && root_access_writable(flags)) return -1;
    if ((flags & O_TRUNC) && root_access_writable(flags) &&
        fs_path_write(path, "", 0) < 0)
        return -1;
    return 0;
}

static int vfs_root_close(int fd) {
    (void)fd;
    return 0;
}

static int vfs_root_read(int fd, void *buf, int count) {
    vfs_fd_t state;
    if (!buf || count < 0 || fd_state(fd, &state) < 0) return -1;
    if (state.mode & S_IFDIR) return -1;
    if (count == 0) return 0;
    if (state.pos >= VFS_ROOT_IO_MAX) return 0;

    char *data = (char *)malloc(VFS_ROOT_IO_MAX ? VFS_ROOT_IO_MAX : 1);
    if (!data) return -1;
    int n = fs_path_read(state.path, data, VFS_ROOT_IO_MAX);
    if (n < 0) {
        free(data);
        return -1;
    }
    int available = n - state.pos;
    if (available < 0) available = 0;
    if (count > available) count = available;
    if (count > 0) memcpy(buf, data + state.pos, (size_t)count);
    free(data);
    if (count > 0 && fd_update_position(fd, state.pos + count) < 0) return -1;
    return count;
}

static int vfs_root_write(int fd, const void *buf, int count) {
    vfs_fd_t state;
    if (!buf || count < 0 || fd_state(fd, &state) < 0) return -1;
    if (!root_access_writable(state.flags) || (state.mode & S_IFDIR)) return -1;
    if (count == 0) return 0;

    int old_len = (int)state.size;
    if (old_len < 0 || old_len > VFS_ROOT_IO_MAX) return -1;
    int write_pos = (state.flags & O_APPEND) ? old_len : state.pos;
    if (write_pos < 0 || write_pos > VFS_ROOT_IO_MAX ||
        count > VFS_ROOT_IO_MAX - write_pos)
        return -1;
    int new_len = old_len > write_pos + count ? old_len : write_pos + count;

    char *data = (char *)malloc((size_t)(new_len > 0 ? new_len : 1));
    if (!data) return -1;
    if (new_len > 0) memset(data, 0, (size_t)new_len);
    if (old_len > 0) {
        int n = fs_path_read(state.path, data, old_len);
        if (n < 0 || n != old_len) {
            free(data);
            return -1;
        }
    }
    memcpy(data + write_pos, buf, (size_t)count);
    int written = fs_path_write(state.path, data, new_len);
    free(data);
    if (written < 0) return -1;
    if (fd_refresh_stat(fd, state.path) < 0) return -1;
    if (fd_update_position(fd, write_pos + count) < 0) return -1;
    return count;
}

static int vfs_root_seek(int fd, int offset, int whence) {
    vfs_fd_t state;
    if (fd_state(fd, &state) < 0) return -1;
    int64_t next;
    if (whence == SEEK_SET) next = offset;
    else if (whence == SEEK_CUR) next = (int64_t)state.pos + offset;
    else if (whence == SEEK_END) next = (int64_t)state.size + offset;
    else return -1;
    if (next < 0 || next > 0x7fffffffLL) return -1;
    if (fd_update_position(fd, (int)next) < 0) return -1;
    return (int)next;
}

static int vfs_root_fstat(int fd, void *buf) {
    vfs_fd_t state;
    if (!buf || fd_state(fd, &state) < 0) return -1;
    vfs_stat_t st;
    st.st_size = state.size;
    st.st_mode = state.mode;
    st.st_uid = current_process ? (uint32_t)current_process->uid : 0;
    st.st_gid = current_process ? (uint32_t)current_process->gid : 0;
    st.st_ino = state.inode;
    memcpy(buf, &st, sizeof(st));
    return 0;
}

static int vfs_root_mkdir(const char *path) {
    return fs_path_mkdir(path);
}

static int vfs_root_unlink(const char *path) {
    return fs_path_remove(path);
}

static int vfs_root_rename(const char *oldp, const char *newp) {
    int old_size = 0;
    int old_is_dir = 0;
    if (fs_path_info(oldp, &old_size, &old_is_dir) < 0) return -1;

    /* ext2 currently exposes no atomic rename primitive.  Copy/unlink is
     * safe for files; directory renames are rejected instead of losing data. */
    if (!ext2_mounted()) return fs_rename(oldp, newp);
    if (old_is_dir || old_size < 0 || old_size > VFS_ROOT_IO_MAX) return -1;
    char *data = (char *)malloc((size_t)(old_size > 0 ? old_size : 1));
    if (!data) return -1;
    int n = old_size ? fs_path_read(oldp, data, old_size) : 0;
    if (n != old_size || fs_path_create(newp) < 0 ||
        fs_path_write(newp, data, old_size) < 0 || fs_path_remove(oldp) < 0) {
        free(data);
        return -1;
    }
    free(data);
    return 0;
}

static int vfs_root_readdir(int fd, void *entry) {
    vfs_fd_t state;
    if (!entry || fd_state(fd, &state) < 0 || !(state.mode & S_IFDIR)) return -1;
    char packed[4096];
    int total = fs_dir_list(state.path, packed, sizeof(packed));
    if (total < 0 || state.pos >= total) return 0;

    int at = 0;
    while (at < total && at < state.pos) at += (int)strlen(packed + at) + 1;
    if (at >= total) return 0;
    const char *name = packed + at;
    vfs_dirent_t *out = (vfs_dirent_t *)entry;
    memset(out, 0, sizeof(*out));
    strncpy_safe(out->name, name, sizeof(out->name));
    char child[VFS_MAX_PATH];
    int n = snprintf(child, sizeof(child), "%s%s%s", state.path,
                     strcmp(state.path, "/") == 0 ? "" : "/", name);
    if (n < 0 || n >= (int)sizeof(child)) return -1;
    int size = 0;
    int is_dir = 0;
    if (fs_path_info(child, &size, &is_dir) == 0)
        out->type = (uint8_t)(is_dir ? DT_DIR : DT_REG);
    else
        out->type = DT_UNKNOWN;
    out->inode = path_inode(child);
    if (fd_update_position(fd, at + (int)strlen(name) + 1) < 0) return -1;
    return 1;
}

static int find_mount_locked(const char *path) {
    int best = -1;
    int best_len = -1;
    for (int i = 0; i < mount_count; i++) {
        if (!mounts[i].in_use) continue;
        int len = (int)strlen(mounts[i].path);
        if (strncmp(path, mounts[i].path, (size_t)len) != 0) continue;
        if (len != 1 && path[len] != '/' && path[len] != 0) continue;
        if (len > best_len) {
            best = i;
            best_len = len;
        }
    }
    return best;
}

static void release_fd_after_open_failure(int fd, int mount_id) {
    spin_lock(&vfs_lock);
    if (fd >= 0 && fd < VFS_MAX_FDS && fds[fd].in_use) {
        fds[fd].in_use = 0;
        if (mount_id >= 0 && mount_id < VFS_MAX_MOUNTS &&
            mounts[mount_id].open_count > 0)
            mounts[mount_id].open_count--;
    }
    spin_unlock(&vfs_lock);
}

void vfs_init(void) {
    spin_lock(&vfs_lock);
    memset(mounts, 0, sizeof(mounts));
    memset(fds, 0, sizeof(fds));
    mount_count = 1;
    strncpy_safe(mounts[0].name, "CodeOS merged root", sizeof(mounts[0].name));
    strncpy_safe(mounts[0].path, "/", sizeof(mounts[0].path));
    mounts[0].ops = &root_ops;
    mounts[0].in_use = 1;
    spin_unlock(&vfs_lock);
    strlcpy(kernel_cwd, "/", sizeof(kernel_cwd));
    kprintf("vfs: initialized (%d fds, root merged backend, %d mount slots)\n",
            VFS_MAX_FDS, VFS_MAX_MOUNTS);
}

int vfs_open(const char *path, int flags, ...) {
    char canonical[VFS_MAX_PATH];
    if (vfs_resolve_path(path, canonical, sizeof(canonical)) < 0) return -1;

    spin_lock(&vfs_lock);
    int mi = find_mount_locked(canonical);
    if (mi < 0) {
        spin_unlock(&vfs_lock);
        return -1;
    }
    int id = -1;
    for (int i = 0; i < VFS_MAX_FDS; i++) {
        if (!fds[i].in_use) {
            id = i;
            break;
        }
    }
    if (id < 0) {
        spin_unlock(&vfs_lock);
        return -1;
    }
    vfs_ops_t *ops = mounts[mi].ops;
    memset(&fds[id], 0, sizeof(fds[id]));
    fds[id].id = id;
    fds[id].flags = flags;
    fds[id].mount_id = mi;
    fds[id].backend_fd = -1;
    fds[id].in_use = 1;
    fds[id].pid = current_process ? current_process->pid : 0;
    strncpy_safe(fds[id].path, canonical, sizeof(fds[id].path));
    mounts[mi].open_count++;
    spin_unlock(&vfs_lock);

    int backend_fd = id;
    if (ops && ops->open) {
        backend_fd = ops->open(canonical, flags);
        if (backend_fd < 0) {
            release_fd_after_open_failure(id, mi);
            return backend_fd;
        }
        /* The built-in backend uses the VFS id to access its open state. */
        if (ops == &root_ops) backend_fd = id;
    }

    spin_lock(&vfs_lock);
    if (!fds[id].in_use) {
        spin_unlock(&vfs_lock);
        if (ops && ops->close) ops->close(backend_fd);
        return -1;
    }
    fds[id].backend_fd = backend_fd;
    spin_unlock(&vfs_lock);
    if (ops == &root_ops && fd_refresh_stat(id, canonical) < 0) {
        vfs_close(id);
        return -1;
    }
    return id;
}

int vfs_close(int fd) {
    vfs_fd_t state;
    if (fd_state(fd, &state) < 0) return -1;
    vfs_ops_t *ops = NULL;
    spin_lock(&vfs_lock);
    if (fds[fd].in_use && state.mount_id >= 0 && state.mount_id < VFS_MAX_MOUNTS) {
        ops = mounts[state.mount_id].ops;
        fds[fd].in_use = 0;
        if (mounts[state.mount_id].open_count > 0) mounts[state.mount_id].open_count--;
    }
    spin_unlock(&vfs_lock);
    if (ops && ops->close) return ops->close(state.backend_fd);
    return 0;
}

int vfs_read(int fd, void *buf, int count) {
    vfs_fd_t state;
    if (fd_state(fd, &state) < 0 || !buf || count < 0) return -1;
    spin_lock(&vfs_lock);
    vfs_ops_t *ops = (state.mount_id >= 0 && state.mount_id < VFS_MAX_MOUNTS)
                   ? mounts[state.mount_id].ops : NULL;
    spin_unlock(&vfs_lock);
    return (ops && ops->read) ? ops->read(state.backend_fd, buf, count) : -1;
}

int vfs_write(int fd, const void *buf, int count) {
    vfs_fd_t state;
    if (fd_state(fd, &state) < 0 || !buf || count < 0) return -1;
    spin_lock(&vfs_lock);
    vfs_ops_t *ops = (state.mount_id >= 0 && state.mount_id < VFS_MAX_MOUNTS)
                   ? mounts[state.mount_id].ops : NULL;
    spin_unlock(&vfs_lock);
    return (ops && ops->write) ? ops->write(state.backend_fd, buf, count) : -1;
}

int vfs_seek(int fd, int offset, int whence) {
    vfs_fd_t state;
    if (fd_state(fd, &state) < 0) return -1;
    spin_lock(&vfs_lock);
    vfs_ops_t *ops = (state.mount_id >= 0 && state.mount_id < VFS_MAX_MOUNTS)
                   ? mounts[state.mount_id].ops : NULL;
    spin_unlock(&vfs_lock);
    return (ops && ops->seek) ? ops->seek(state.backend_fd, offset, whence) : -1;
}

int vfs_fstat(int fd, void *buf) {
    vfs_fd_t state;
    if (fd_state(fd, &state) < 0 || !buf) return -1;
    spin_lock(&vfs_lock);
    vfs_ops_t *ops = (state.mount_id >= 0 && state.mount_id < VFS_MAX_MOUNTS)
                   ? mounts[state.mount_id].ops : NULL;
    spin_unlock(&vfs_lock);
    return (ops && ops->fstat) ? ops->fstat(state.backend_fd, buf) : -1;
}

int vfs_stat(const char *path, void *buf) {
    if (!buf) return -1;
    int fd = vfs_open(path, O_RDONLY);
    if (fd < 0) return -1;
    int result = vfs_fstat(fd, buf);
    vfs_close(fd);
    return result;
}

int vfs_mkdir(const char *path, uint32_t mode) {
    char canonical[VFS_MAX_PATH];
    if (vfs_resolve_path(path, canonical, sizeof(canonical)) < 0) return -1;
    spin_lock(&vfs_lock);
    int mi = find_mount_locked(canonical);
    vfs_ops_t *ops = mi >= 0 ? mounts[mi].ops : NULL;
    spin_unlock(&vfs_lock);
    if (!ops || !ops->mkdir_vfs) return -1;
    (void)mode;
    return ops->mkdir_vfs(canonical);
}

int vfs_rmdir(const char *path) {
    char canonical[VFS_MAX_PATH];
    int size = 0;
    int is_dir = 0;
    if (vfs_resolve_path(path, canonical, sizeof(canonical)) < 0)
        return -1;
    if (strcmp(canonical, "/") == 0)
        return -1;
    if (fs_path_info(canonical, &size, &is_dir) < 0 ||
        !is_dir)
        return -1;
    char names[4096];
    int packed = fs_dir_list(canonical, names, sizeof(names));
    if (packed < 0 || packed != 0)
        return -1;
    if (fs_path_rmdir(canonical) < 0)
        return -1;
    return 0;
}

int vfs_unlink(const char *path) {
    char canonical[VFS_MAX_PATH];
    if (vfs_resolve_path(path, canonical, sizeof(canonical)) < 0) return -1;
    spin_lock(&vfs_lock);
    int mi = find_mount_locked(canonical);
    vfs_ops_t *ops = mi >= 0 ? mounts[mi].ops : NULL;
    spin_unlock(&vfs_lock);
    return (ops && ops->unlink) ? ops->unlink(canonical) : -1;
}

int vfs_rename(const char *oldp, const char *newp) {
    char old_canonical[VFS_MAX_PATH];
    char new_canonical[VFS_MAX_PATH];
    if (vfs_resolve_path(oldp, old_canonical, sizeof(old_canonical)) < 0 ||
        vfs_resolve_path(newp, new_canonical, sizeof(new_canonical)) < 0)
        return -1;
    spin_lock(&vfs_lock);
    int old_mi = find_mount_locked(old_canonical);
    int new_mi = find_mount_locked(new_canonical);
    vfs_ops_t *ops = (old_mi >= 0 && old_mi == new_mi) ? mounts[old_mi].ops : NULL;
    spin_unlock(&vfs_lock);
    return (ops && ops->rename) ? ops->rename(old_canonical, new_canonical) : -1;
}

int vfs_readdir(int fd, void *buf) {
    vfs_fd_t state;
    if (fd_state(fd, &state) < 0 || !buf) return -1;
    spin_lock(&vfs_lock);
    vfs_ops_t *ops = (state.mount_id >= 0 && state.mount_id < VFS_MAX_MOUNTS)
                   ? mounts[state.mount_id].ops : NULL;
    spin_unlock(&vfs_lock);
    return (ops && ops->readdir) ? ops->readdir(state.backend_fd, buf) : -1;
}

int vfs_ioctl(int fd, int req, void *arg) {
    vfs_fd_t state;
    if (fd_state(fd, &state) < 0) return -1;
    spin_lock(&vfs_lock);
    vfs_ops_t *ops = (state.mount_id >= 0 && state.mount_id < VFS_MAX_MOUNTS)
                   ? mounts[state.mount_id].ops : NULL;
    spin_unlock(&vfs_lock);
    return (ops && ops->ioctl) ? ops->ioctl(state.backend_fd, req, arg) : -1;
}

int vfs_mount(const char *path, vfs_ops_t *ops, const char *name) {
    char canonical[VFS_MAX_PATH];
    if (!ops || vfs_resolve_path(path, canonical, sizeof(canonical)) < 0) return -1;
    spin_lock(&vfs_lock);
    for (int i = 0; i < mount_count; i++) {
        if (mounts[i].in_use && strcmp(mounts[i].path, canonical) == 0) {
            spin_unlock(&vfs_lock);
            return -1;
        }
    }
    int slot = -1;
    for (int i = 0; i < VFS_MAX_MOUNTS; i++) {
        if (!mounts[i].in_use) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        spin_unlock(&vfs_lock);
        return -1;
    }
    memset(&mounts[slot], 0, sizeof(mounts[slot]));
    strncpy_safe(mounts[slot].path, canonical, sizeof(mounts[slot].path));
    strncpy_safe(mounts[slot].name, name ? name : "unnamed",
                 sizeof(mounts[slot].name));
    mounts[slot].ops = ops;
    mounts[slot].in_use = 1;
    if (slot >= mount_count) mount_count = slot + 1;
    spin_unlock(&vfs_lock);
    kprintf("vfs: mount %s at %s\n", name ? name : "?", canonical);
    return 0;
}

int vfs_umount(const char *path) {
    char canonical[VFS_MAX_PATH];
    if (vfs_resolve_path(path, canonical, sizeof(canonical)) < 0 ||
        strcmp(canonical, "/") == 0)
        return -1;
    spin_lock(&vfs_lock);
    for (int i = 0; i < mount_count; i++) {
        if (mounts[i].in_use && strcmp(mounts[i].path, canonical) == 0) {
            if (mounts[i].open_count != 0) {
                spin_unlock(&vfs_lock);
                return -1;
            }
            mounts[i].in_use = 0;
            spin_unlock(&vfs_lock);
            kprintf("vfs: umount %s\n", canonical);
            return 0;
        }
    }
    spin_unlock(&vfs_lock);
    return -1;
}

int vfs_fd_pid(int fd) {
    vfs_fd_t state;
    return fd_state(fd, &state) < 0 ? 0 : state.pid;
}

void vfs_close_for_pid(int pid) {
    for (int i = 0; i < VFS_MAX_FDS; i++) {
        if (vfs_fd_pid(i) == pid) (void)vfs_close(i);
    }
}

void vfs_dump_mounts(void) {
    spin_lock(&vfs_lock);
    kprintf("VFS mounts (%d/%d):\n", mount_count, VFS_MAX_MOUNTS);
    for (int i = 0; i < mount_count; i++) {
        if (!mounts[i].in_use) continue;
        kprintf("  [%d] %s -> %s (%d open)\n", i, mounts[i].path,
                mounts[i].name, mounts[i].open_count);
    }
    spin_unlock(&vfs_lock);
}

/* Boot-time regression check for the core namespace/backend contract.  It
 * exercises only a temporary file and removes it before returning, so it does
 * not leave user data behind on a persistent volume. */
int vfs_selftest(void) {
    static const char *dirs[] = {
        "/root", "/root/configs", "/root/home", "/root/sys", "/boot", "/tmp"
    };
    char resolved[VFS_MAX_PATH];
    char legacy[VFS_MAX_PATH];
    char data[8];
    vfs_stat_t st;
    int fd;
    int failures = 0;

    if (vfs_resolve_path("/root/home/$USER", resolved, sizeof(resolved)) < 0 ||
        strcmp(resolved, vfs_active_home()) != 0)
        failures++;
    if (vfs_set_active_user("root") < 0 ||
        vfs_resolve_path("/root/home/$USER", resolved, sizeof(resolved)) < 0 ||
        strcmp(resolved, "/root/home/root") != 0)
        failures++;
    if (vfs_set_active_user("liveuser") < 0) failures++;
    if (vfs_resolve_path("~", resolved, sizeof(resolved)) < 0 ||
        strcmp(resolved, "/root/home/liveuser") != 0)
        failures++;
    if (vfs_resolve_path("/home/liveuser/docs", legacy, sizeof(legacy)) < 0 ||
        strcmp(legacy, "/root/home/liveuser/docs") != 0)
        failures++;
    if (vfs_resolve_path("/root/home/root/.config", legacy, sizeof(legacy)) < 0 ||
        strcmp(legacy, "/root/home/liveuser/.config") != 0)
        failures++;

    for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
        fd = vfs_open(dirs[i], O_RDONLY);
        if (fd < 0 || vfs_fstat(fd, &st) < 0 || !(st.st_mode & S_IFDIR))
            failures++;
        if (fd >= 0) (void)vfs_close(fd);
    }

    fd = vfs_open("/tmp/.vfs-core-selftest", O_CREAT | O_RDWR | O_TRUNC);
    if (fd < 0) {
        failures++;
    } else {
        if (vfs_write(fd, "vfs", 3) != 3 || vfs_seek(fd, 0, SEEK_SET) != 0 ||
            vfs_read(fd, data, 3) != 3 || memcmp(data, "vfs", 3) != 0 ||
            vfs_fstat(fd, &st) < 0 || st.st_size != 3)
            failures++;
        (void)vfs_close(fd);
        if (vfs_unlink("/tmp/.vfs-core-selftest") < 0) failures++;
    }

    if (failures == 0) {
        kprintf("vfs: selftest PASS (namespace, mounts, fd I/O, stat)\n");
        return 0;
    }
    kprintf("vfs: selftest FAIL (%d checks)\n", failures);
    return -1;
}

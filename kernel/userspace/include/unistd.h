#ifndef _UNISTD_H
#define _UNISTD_H

#include <stdint.h>
#include <stddef.h>
#include <codeos/syscall_abi.h>
#include "errno.h"

/* Forward declaration for WiFi scan result (kernel-only type) */
typedef struct { uint8_t _opaque[256]; } wifi_scan_result_t;

#define KILL_SIGTERM 15
#define KILL_SIGKILL  9
#define KILL_SIGSTOP 19
#define KILL_SIGCONT 18

/* SYSCALL_VM commands */
#define VM_CMD_LIST      0
#define VM_CMD_CREATE    1
#define VM_CMD_START     2
#define VM_CMD_STOP      3
#define VM_CMD_DESTROY   4
#define VM_CMD_PAUSE     5
#define VM_CMD_RESUME    6
#define VM_CMD_INFO      7
#define VM_CMD_SNAPSHOT  8
#define VM_CMD_CROSVM_CREATE 9
#define VM_CMD_CONSOLE_WRITE 10
#define VM_CMD_CONSOLE_READ  11
#define VM_CMD_STDIN_WRITE   12
#define VM_CMD_STDIN_READ    13
#define VM_CMD_CONSOLE_ENABLE 14
#define VM_CMD_CONTAINER_START 15
#define VM_CMD_CONTAINER_STOP  16

#define VM_NAME_MAX       32
#define VM_IMAGE_PATH_MAX 128

typedef struct {
    char     name[VM_NAME_MAX];
    int      type;
    uint32_t memory_mb;
    int      cpu_count;
    char     rootfs_path[VM_IMAGE_PATH_MAX];
    char     kernel_path[VM_IMAGE_PATH_MAX];
    char     init_path[VM_IMAGE_PATH_MAX];
    int      enable_gpu;
    int      enable_network;
    int      enable_9p;
    char     shared_path[VM_IMAGE_PATH_MAX];
    char     shared_mount[VM_IMAGE_PATH_MAX];
} vm_config_t;

static inline int sys_kill(int pid, int sig) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_KILL), "D"(pid), "S"(sig) : "memory");
    return ret;
}

static inline int sys_vm(int cmd, void *buf, uint64_t a3) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_VM), "D"(cmd), "S"(buf), "d"(a3) : "memory");
    return ret;
}

static inline int sys_vm4(int cmd, uint64_t a2, uint64_t a3, uint64_t a4) {
    int ret;
    register uint64_t _a4 asm("r10") = a4;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_VM), "D"(cmd), "S"(a2), "d"(a3), "r"(_a4) : "memory");
    return ret;
}

#define CONTAINER_NAME_MAX 32
#define CONTAINER_MAX      16

static inline int sys_container_create(const char *name, const char *image) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_CONTAINER_CREATE), "D"(name), "S"(image) : "memory");
    return ret;
}

static inline int sys_container_start(int id) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_CONTAINER_START), "D"(id) : "memory");
    return ret;
}

static inline int sys_container_destroy(int id) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_CONTAINER_DESTROY), "D"(id) : "memory");
    return ret;
}

static inline int sys_container_list(char names[CONTAINER_MAX][CONTAINER_NAME_MAX]) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_CONTAINER_LIST), "D"(names) : "memory");
    return ret;
}

static inline int sys_container_exec(int id, const char *path, char **argv, int argc) {
    int ret;
    register uint64_t _a4 asm("r10") = (uint64_t)argv;
    __asm__ volatile("int $0x80" : "=a"(ret)
                     : "a"(SYSCALL_CONTAINER_EXEC), "D"(id), "S"(path),
                       "d"(argc), "r"(_a4) : "memory");
    return ret;
}

#define MAP_PHYSICAL 0x10000

#define PERSONALITY_LINUX 1

static inline int sys_set_personality(int personality) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_SET_PERSONALITY), "D"(personality) : "memory");
    return ret;
}

/* ── Terminal attributes (termios) ──
 * `ioctl` is a Linux-compat syscall, so it is only reachable while the
 * process has PERSONALITY_LINUX. These helpers set the personality for the
 * duration of the one call and restore it afterwards, so a program can keep
 * using CodeOS-native syscall numbers (read, open, SYSCALL_WEB, ...) for
 * everything else. Leaving the personality set would route those into the
 * Linux translation table and break them.
 *
 * There is no syscall to read the current personality back, so the restore
 * assumes the native value 0. That is correct for programs like the openweb
 * app, which never leave native mode. A program that runs under
 * PERSONALITY_LINUX for its whole life (linux-runner, crosvm-launcher) must
 * not use these helpers -- it can call ioctl directly at its own numbers. */
#define LINUX_IOCTL   16
#define TCGETS        0x5401
#define TCSETS        0x5402
#define TCSETSW       0x5403
#define TCSETSF       0x5404
#define TCSANOW       0

/* Bit masks in c_lflag. The kernel honours ICANON only: the serial input
 * path does no echoing and has no signal or flow-control handling, so ECHO
 * and ISIG are accepted and stored in the struct but change nothing. */
#define ISIG          0x0001
#define ICANON        0x0002
#define ECHO          0x0008

/* Exactly the x86-64 Linux layout, and exactly the 44 bytes the kernel
 * exchanges (LINUX_TERMIOS_SIZE). The size must not be smaller: the kernel
 * copies 44 bytes unconditionally, which would run past a short struct. */
typedef struct {
    unsigned int  c_iflag, c_oflag, c_cflag, c_lflag;
    unsigned char c_line;
    unsigned char c_cc[19];
    unsigned int  c_ispeed, c_ospeed;
} termios_t;

static inline int sys_ioctl_linux(int fd, unsigned long request, void *arg) {
    int ret;
    sys_set_personality(PERSONALITY_LINUX);
    __asm__ volatile("int $0x80" : "=a"(ret)
                     : "a"((uint64_t)LINUX_IOCTL), "D"((uint64_t)fd),
                       "S"((uint64_t)request), "d"((uint64_t)arg)
                     : "memory");
    sys_set_personality(0);
    return ret;
}

static inline int tcgetattr(int fd, termios_t *t) {
    return sys_ioctl_linux(fd, TCGETS, t);
}

static inline int tcsetattr(int fd, int action, const termios_t *t) {
    (void)action;
    return sys_ioctl_linux(fd, TCSETS, (void *)t);
}

typedef struct {
    uint64_t addr;
    uint32_t width;
    uint32_t height;
    uint32_t pitch;
    uint8_t  bpp;
    uint8_t  type;
} fb_info_t;

typedef struct {
    int      type;   /* 0=none, 1=key, 2=mouse */
    int      key;
    int      mouse_x;
    int      mouse_y;
    int      mouse_buttons;
    uint64_t _pad;
} input_event_t;

static inline int sys_fb_info(fb_info_t *info) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_FB_INFO), "D"(info) : "memory");
    return ret;
}

static inline int sys_input_poll(input_event_t *ev) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_INPUT_POLL), "D"(ev) : "memory");
    return ret;
}

static inline int sys_write(const void *buf, int count) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_WRITE), "D"(buf), "S"(count) : "memory");
    return ret;
}

static inline int sys_read(int fd, void *buf, int count) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_READ), "D"(fd), "S"(buf), "d"(count) : "memory");
    return ret;
}

static inline int sys_open(const char *path, int flags) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_OPEN), "D"(path), "S"(flags) : "memory");
    return ret;
}

static inline void sys_exit(int status) {
    __asm__ volatile("int $0x80" : : "a"(SYSCALL_EXIT), "D"(status));
}

static inline void sys_sleep(int ms) {
    __asm__ volatile("int $0x80" : : "a"(SYSCALL_SLEEP), "D"(ms));
}

static inline int sys_gettid(void) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_GETTID));
    return ret;
}

static inline void sys_yield(void) {
    __asm__ volatile("int $0x80" : : "a"(SYSCALL_YIELD));
}

static inline int sys_fork(void) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_FORK));
    return ret;
}

static inline int sys_execve(const char *path, char **argv, int argc) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_EXECVE), "D"(path), "S"(argv), "d"(argc) : "memory");
    return ret;
}

static inline int sys_wait(int pid, int *status) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_WAIT), "D"(pid), "S"(status) : "memory");
    return ret;
}

static inline int sys_getpid(void) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_GETPID));
    return ret;
}

static inline int sys_getppid(void) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_GETPPID));
    return ret;
}

/* POSIX-compatible wrappers (for libc compatibility) */
static inline int getpid(void) { return sys_getpid(); }
static inline int getppid(void) { return sys_getppid(); }

static inline int sys_close(int fd) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_CLOSE), "D"(fd));
    return ret;
}

static inline int sys_pipe(int fd[2]) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_PIPE), "D"(fd) : "memory");
    return ret;
}

static inline int sys_dup(int oldfd) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_DUP), "D"(oldfd));
    return ret;
}

static inline int sys_lseek(int fd, int64_t offset, int whence) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_LSEEK), "D"(fd), "S"(offset), "d"(whence) : "memory");
    return ret;
}

static inline void *sys_brk(void *addr) {
    void *ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_BRK), "D"(addr) : "memory");
    return ret;
}

static inline void *sys_mmap(void *addr, int len, int prot) {
    void *ret;
    register int _flags asm("r10") = 0;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_MMAP), "D"(addr), "S"(len), "d"(prot), "r"(_flags) : "memory");
    return ret;
}

static inline void *sys_mmap_phys(void *phys_addr, int len, int prot) {
    void *ret;
    register int _flags asm("r10") = MAP_PHYSICAL;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_MMAP), "D"(phys_addr), "S"(len), "d"(prot), "r"(_flags) : "memory");
    return ret;
}

static inline int sys_zircon_ipc(int cmd, void *buf) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_ZIRCON_IPC), "D"(cmd), "S"(buf) : "memory");
    return ret;
}

static inline int sys_binder(void *t, int size) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_BINDER), "D"(t), "S"(size) : "memory");
    return ret;
}

static inline int sys_ashmem(int cmd, void *data, int arg1, int arg2) {
    int ret;
    register int _a4 asm("r10") = arg2;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_ASHMEM), "D"(cmd), "S"(data), "d"(arg1), "r"(_a4) : "memory");
    return ret;
}

static inline int sys_ai_query(const char *prompt, char *response, int max_len) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_AI_QUERY), "D"(prompt), "S"(response), "d"(max_len) : "memory");
    return ret;
}

static inline int sys_audio_play(const int16_t *samples, int count) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_AUDIO_PLAY), "D"(samples), "S"(count) : "memory");
    return ret;
}

static inline int sys_audio_status(void) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_AUDIO_STATUS));
    return ret;
}

/* The mixer: a stream is a source, and the samples written to it are
 * played by the device.  These are the calls behind audio.h. */
static inline int sys_audio_open(int rate, int channels) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_AUDIO_OPEN), "D"(rate), "S"(channels) : "memory");
    return ret;
}

static inline int sys_audio_write(int id, const void *buf, int bytes) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_AUDIO_WRITE), "D"(id), "S"(buf), "d"(bytes) : "memory");
    return ret;
}

static inline int sys_audio_close(int id) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_AUDIO_CLOSE), "D"(id) : "memory");
    return ret;
}

static inline int sys_audio_set_volume(int id, int volume) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_AUDIO_SET_VOLUME), "D"(id), "S"(volume) : "memory");
    return ret;
}

static inline int sys_audio_get_volume(int id) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_AUDIO_GET_VOLUME), "D"(id) : "memory");
    return ret;
}

static inline int sys_audio_get_free(int id) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_AUDIO_GET_FREE), "D"(id) : "memory");
    return ret;
}

/* AUDIO_STATE_PLAY / PAUSE / STOP */
#define AUDIO_STATE_STOP   0
#define AUDIO_STATE_PLAY   1
#define AUDIO_STATE_PAUSE  2

static inline int sys_audio_set_state(int id, int state) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_AUDIO_SET_STATE), "D"(id), "S"(state) : "memory");
    return ret;
}

static inline int sys_audio_get_position(int id) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_AUDIO_GET_POS), "D"(id) : "memory");
    return ret;
}

static inline int sys_audio_set_master(int volume) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_AUDIO_SET_MASTER), "D"(volume) : "memory");
    return ret;
}

static inline int sys_pwrite(int fd, const void *buf, int count) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_PWRITE), "D"(fd), "S"(buf), "d"(count) : "memory");
    return ret;
}

static inline int sys_dup2(int oldfd, int newfd) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_DUP2), "D"(oldfd), "S"(newfd) : "memory");
    return ret;
}

/* Arm the user-window bridge (WM protocol on fds 3/4) for this process.
 * Returns 1 when armed, 0 when no compositor is up.  See user_wm.c and
 * wm_protocol.h.  Call once before WM_CREATE_WIN / reading WM_PIPE_EVENT. */
static inline int sys_wm_attach(void) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_WM_ATTACH) : "memory");
    return ret;
}

/* Settings syscalls */
#define WIFI_CMD_ENABLE     0
#define WIFI_CMD_DISABLE    1
#define WIFI_CMD_SCAN       2
#define WIFI_CMD_CONNECT    3

static inline int sys_wifi_enable(void) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_WIFI_CONTROL), "D"(WIFI_CMD_ENABLE) : "memory");
    return ret;
}

static inline int sys_wifi_disable(void) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_WIFI_CONTROL), "D"(WIFI_CMD_DISABLE) : "memory");
    return ret;
}

static inline int sys_wifi_scan(wifi_scan_result_t *out) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_WIFI_CONTROL), "D"(WIFI_CMD_SCAN), "S"(out) : "memory");
    return ret;
}

static inline int sys_wifi_connect(const char *ssid, const char *password) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_WIFI_CONTROL), "D"(WIFI_CMD_CONNECT), "S"(ssid), "d"(password) : "memory");
    return ret;
}

#define BT_CMD_ENABLE   0
#define BT_CMD_DISABLE  1

static inline int sys_bt_enable(void) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_BT_CONTROL), "D"(BT_CMD_ENABLE) : "memory");
    return ret;
}

static inline int sys_bt_disable(void) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_BT_CONTROL), "D"(BT_CMD_DISABLE) : "memory");
    return ret;
}

static inline int sys_dnd_set(int enabled) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_DND_SET), "D"(enabled) : "memory");
    return ret;
}

static inline int sys_dnd_get(void) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_DND_GET) : "memory");
    return ret;
}

static inline int sys_airplane_set(int enabled) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_AIRPLANE_SET), "D"(enabled) : "memory");
    return ret;
}

static inline int sys_airplane_get(void) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_AIRPLANE_GET) : "memory");
    return ret;
}

/* Shared memory commands */
#define SHM_CREATE 0
#define SHM_MAP    1
#define SHM_GET_SIZE 2

static inline int sys_shm_create(int size) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_SHM), "D"(SHM_CREATE), "S"(size) : "memory");
    return ret;
}

static inline void *sys_shm_map(int fd) {
    void *ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_SHM), "D"(SHM_MAP), "S"(fd) : "memory");
    return ret;
}

/* ── SYSCALL_WEB (37): in-kernel ow_* HTTP backend ── */

#define WEB_NAVIGATE       0
#define WEB_SEARCH         1
#define WEB_TAB_NEW        2
#define WEB_TAB_CLOSE      3
#define WEB_TAB_SET_ACTIVE 4
#define WEB_TAB_ACTIVE_GET 5
#define WEB_TAB_COUNT      6
#define WEB_TAB_PROGRESS   7
#define WEB_GET_INFO       8
#define WEB_GET_CONTENT    9
#define WEB_TAB_USED       10
#define WEB_GO_BACK        11
#define WEB_GO_FORWARD     12
#define WEB_STOP_LOADING   13
#define WEB_ADBLOCK_STATUS 14
#define WEB_ADBLOCK_SET    15

typedef struct {
    char url[512];
    int  content_len;
    int  loading;
    int  error;
    int  can_go_back;
    int  can_go_forward;
    char status[80];
} web_state_t;

/* Read-only view of the kernel's canonical adblock state. Browser frontends
 * may show/toggle this because the same engine enforces every kernel HTTP(S)
 * fetch; the PWA deliberately has no equivalent control. */
typedef struct {
    int enabled;
    int domains;
} web_adblock_info_t;

static inline int sys_web(int cmd, uint64_t a1, uint64_t a2, uint64_t a3) {
    int ret;
    register uint64_t _a4 asm("r10") = a3;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_WEB), "D"(cmd), "S"(a1), "d"(a2), "r"(_a4) : "memory");
    return ret;
}
/* The kernel takes (pointer, byte count) for these commands. Passing 0 made
 * every navigate/search/new-tab copy an empty string into the backend. */
static inline uint64_t web_arg_len(const char *s) { return s ? __builtin_strlen(s) + 1 : 0; }
static inline int sys_web_navigate(const char *url) {
    return sys_web(WEB_NAVIGATE, (uint64_t)url, web_arg_len(url), 0);
}
static inline int sys_web_search(const char *q) {
    return sys_web(WEB_SEARCH, (uint64_t)q, web_arg_len(q), 0);
}
static inline int sys_web_tab_new(const char *url) {
    return sys_web(WEB_TAB_NEW, (uint64_t)url, web_arg_len(url), 0);
}
static inline int sys_web_tab_close(int i) { return sys_web(WEB_TAB_CLOSE, (uint64_t)i, 0, 0); }
static inline int sys_web_tab_set_active(int i) { return sys_web(WEB_TAB_SET_ACTIVE, (uint64_t)i, 0, 0); }
static inline int sys_web_tab_active_get(void) { return sys_web(WEB_TAB_ACTIVE_GET, 0, 0, 0); }
static inline int sys_web_tab_count(void) { return sys_web(WEB_TAB_COUNT, 0, 0, 0); }
static inline int sys_web_tab_progress(void) { return sys_web(WEB_TAB_PROGRESS, 0, 0, 0); }
static inline int sys_web_get_info(web_state_t *st) { return sys_web(WEB_GET_INFO, (uint64_t)st, sizeof(web_state_t), 0); }
static inline int sys_web_get_content(void *buf, int max) { return sys_web(WEB_GET_CONTENT, (uint64_t)buf, (uint64_t)max, 0); }
static inline int sys_web_tab_used(void) { return sys_web(WEB_TAB_USED, 0, 0, 0); }
static inline int sys_web_go_back(void) { return sys_web(WEB_GO_BACK, 0, 0, 0); }
static inline int sys_web_go_forward(void) { return sys_web(WEB_GO_FORWARD, 0, 0, 0); }
static inline int sys_web_stop(void) { return sys_web(WEB_STOP_LOADING, 0, 0, 0); }
static inline int sys_web_adblock_status(web_adblock_info_t *info) {
    return sys_web(WEB_ADBLOCK_STATUS, (uint64_t)info, sizeof(web_adblock_info_t), 0);
}
static inline int sys_web_adblock_set(int enabled) {
    return sys_web(WEB_ADBLOCK_SET, (uint64_t)(enabled ? 1 : 0), 0, 0);
}

/* ── Filesystem syscalls (38-47) ── */

typedef struct {
    int size;
    int is_dir;
} stat_t;

static inline int sys_stat(const char *path, stat_t *buf) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_STAT), "D"(path), "S"(buf) : "memory");
    return ret;
}

static inline int sys_chdir(const char *path) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_CHDIR), "D"(path) : "memory");
    return ret;
}

static inline int sys_getcwd(char *buf, int size) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_GETCWD), "D"(buf), "S"(size) : "memory");
    return ret;
}

static inline int sys_mkdir(const char *path) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_MKDIR), "D"(path) : "memory");
    return ret;
}

static inline int sys_rmdir(const char *path) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_RMDIR), "D"(path) : "memory");
    return ret;
}

static inline int sys_unlink(const char *path) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_UNLINK), "D"(path) : "memory");
    return ret;
}

static inline int sys_rename(const char *oldpath, const char *newpath) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_RENAME), "D"(oldpath), "S"(newpath) : "memory");
    return ret;
}

/* Fills `names` with NUL-separated entry names and returns the number of
 * bytes written, or <= 0.  `max_bytes` is the buffer capacity in bytes, not
 * an entry count. */
static inline int sys_readdir(const char *path, char *names, int max_bytes) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_READDIR), "D"(path), "S"(names), "d"(max_bytes) : "memory");
    return ret;
}

static inline int sys_fstat(int fd, stat_t *buf) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_FSTAT), "D"(fd), "S"(buf) : "memory");
    return ret;
}

static inline int sys_write_fd(int fd, const void *buf, int count) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_WRITE_FD),
                     "D"(fd), "S"(buf), "d"(count) : "memory");
    return ret;
}

static inline int sys_chmod(const char *path, int mode) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_CHMOD), "D"(path), "S"(mode) : "memory");
    return ret;
}

static inline int sys_access(const char *path, int mode) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_ACCESS), "D"(path), "S"(mode) : "memory");
    return ret;
}

/* open(2) flags (mirror Linux x86_64) */
#define O_RDONLY     0x0
#define O_WRONLY     0x1
#define O_RDWR       0x2
#define O_CREAT      0x40
#define O_TRUNC      0x200
#define O_APPEND     0x400

/* lseek(2) whence */
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2

static inline void _posix_result_clear(void) { errno = 0; }
static inline int _posix_result(int ret) {
    if (ret < 0) errno = ret == -38 ? ENOSYS : EIO;
    else errno = 0;
    return ret;
}

static inline int open(const char *path, int flags) {
    return _posix_result(sys_open(path, flags));
}
static inline int close(int fd) {
    return _posix_result(sys_close(fd));
}
static inline int read(int fd, void *buf, int count) {
    return _posix_result(sys_read(fd, buf, count));
}
static inline int write(int fd, const void *buf, int count) {
    int ret = fd == 1 ? sys_write(buf, count) : sys_write_fd(fd, buf, count);
    return _posix_result(ret);
}
static inline int64_t lseek(int fd, int64_t offset, int whence) {
    return _posix_result(sys_lseek(fd, offset, whence));
}
static inline int stat(const char *path, stat_t *buf) {
    return _posix_result(sys_stat(path, buf));
}
static inline int fstat(int fd, stat_t *buf) {
    return _posix_result(sys_fstat(fd, buf));
}
static inline int mkdir(const char *path) {
    return _posix_result(sys_mkdir(path));
}
static inline int rmdir(const char *path) {
    return _posix_result(sys_rmdir(path));
}
static inline int unlink(const char *path) {
    return _posix_result(sys_unlink(path));
}
static inline int rename(const char *oldpath, const char *newpath) {
    return _posix_result(sys_rename(oldpath, newpath));
}
static inline int chdir(const char *path) {
    return _posix_result(sys_chdir(path));
}
static inline int getcwd(char *buf, int size) {
    return _posix_result(sys_getcwd(buf, size));
}

typedef struct posix_dirent {
    char d_name[256];
} posix_dirent_t;

typedef struct posix_dir {
    char path[256];
    char names[4096];
    int length;
    int position;
    posix_dirent_t entry;
} posix_dir_t;

typedef posix_dir_t DIR;
typedef posix_dirent_t dirent;

extern void *malloc(size_t);
extern void free(void *);

static inline DIR *opendir(const char *path) {
    DIR *dir = (DIR *)malloc(sizeof(DIR));
    if (!dir) { errno = ENOMEM; return 0; }
    int i = 0;
    while (path[i] && i < 255) { dir->path[i] = path[i]; i++; }
    dir->path[i] = 0;
    dir->length = sys_readdir(path, dir->names, sizeof(dir->names));
    dir->position = 0;
    if (dir->length < 0) { errno = EIO; free(dir); return 0; }
    errno = 0;
    return dir;
}

static inline dirent *readdir(DIR *dir) {
    if (!dir || dir->position >= dir->length) return 0;
    int i = 0;
    while (dir->position < dir->length && dir->names[dir->position] && i < 255)
        dir->entry.d_name[i++] = dir->names[dir->position++];
    dir->entry.d_name[i] = 0;
    if (dir->position < dir->length) dir->position++;
    return &dir->entry;
}

static inline int closedir(DIR *dir) {
    if (!dir) { errno = EBADF; return -1; }
    free(dir);
    errno = 0;
    return 0;
}

typedef struct {
    int64_t tv_sec;
    int64_t tv_usec;
} timeval_t;

static inline int64_t sys_time(void) {
    int64_t ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_TIME));
    return ret;
}

static inline int sys_gettimeofday(timeval_t *tv) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_GETTIMEOFDAY), "D"(tv) : "memory");
    return ret;
}

static inline int sys_munmap(void *addr, int len) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_MUNMAP), "D"(addr), "S"(len) : "memory");
    return ret;
}

static inline void *sys_sbrk(int inc) {
    void *ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_SBRK), "D"(inc) : "memory");
    return ret;
}

/* GET_INFO commands */
#define INFO_KERNEL_VERSION 0 /* e.g. "#1 SMP CodeOS Andromeda x86_64 1.5.0.1-t" */
#define INFO_KERNEL_NAME    1
#define INFO_APPHOST        2 /* returns 1 when the app runs under the async apphost (Qt dock) */
#define INFO_RTC_STRING     3 /* fills "YYYY-MM-DD HH:MM:SS" from the CMOS RTC; -1 when no RTC */

static inline int sys_get_info(int cmd, char *buf, int max_len) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_GET_INFO), "D"(cmd), "S"(buf), "d"(max_len) : "memory");
    return ret;
}

/* ── X11 syscalls (48-50) ── */
typedef struct {
    uint8_t type;
    uint8_t detail;
    uint16_t sequence;
    uint32_t time;
    uint32_t root;
    uint32_t event;
    uint32_t child;
    int16_t root_x, root_y;
    int16_t event_x, event_y;
    uint16_t state;
    uint8_t same_screen;
    uint8_t pad[31];
} x11_event_t;

static inline int sys_x11_connect(int *out_client_id) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret), "=D"(*out_client_id) : "a"(SYSCALL_X11_CONNECT) : "memory");
    return ret;
}

static inline int sys_x11_request(int client_id, const void *req, int req_len, void *reply, int *reply_len) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret), "=D"(*reply_len) : "a"(SYSCALL_X11_REQUEST), "D"(client_id), "S"(req), "d"(req_len), "r"(reply) : "memory");
    return ret;
}

static inline int sys_x11_poll(int client_id, x11_event_t *event) {
    int ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(SYSCALL_X11_POLL), "D"(client_id), "S"(event) : "memory");
    return ret;
}

#endif

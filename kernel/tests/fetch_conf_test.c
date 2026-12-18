/* Host-side harness for /configs/os/fetch.conf parsing and persistence. */
#include <string.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdarg.h>

/* The kernel's -I../include shadows the host inttypes.h, which drags a
 * different libc view in; declare the two libc entry points we need. */
extern int printf(const char *, ...);
extern int vsnprintf(char *, size_t, const char *, va_list);

#include "pkg.h"

#define PKG_REPOS_FILE PKG_DIR "/repos.index"

/* ── minimal fake filesystem ─────────────────────────────────────────── */
typedef struct { char path[512]; char data[65536]; int len; } file_t;
static file_t files[32];
static int nfiles;

static file_t *find(const char *path) {
    for (int i = 0; i < nfiles; i++)
        if (strcmp(files[i].path, path) == 0) return &files[i];
    return NULL;
}
static file_t *ensure(const char *path) {
    file_t *f = find(path);
    if (f) return f;
    if (nfiles >= 32) return NULL;
    f = &files[nfiles++];
    snprintf(f->path, sizeof(f->path), "%s", path);
    f->len = 0;
    return f;
}
int fs_path_exists(const char *path) { return find(path) ? 0 : -1; }
int fs_path_read(const char *path, char *buf, int max) {
    file_t *f = find(path);
    if (!f) return -1;
    if (f->len > max) return -1;
    memcpy(buf, f->data, f->len);
    return f->len;
}
int fs_path_write(const char *path, const char *data, int len) {
    file_t *f = ensure(path);
    if (!f || len < 0 || len > 65535) return -1;
    memcpy(f->data, data, len);
    f->data[len] = 0;
    f->len = len;
    return len;
}
int fs_read(const char *path, char *buf, int max) { return fs_path_read(path, buf, max); }
int fs_write(const char *path, const char *data, int len) { return fs_path_write(path, data, len); }
int fs_mkdir(const char *path) { (void)path; return 0; }
int fs_mkfile(const char *path) { return ensure(path) ? 0 : -1; }
int fs_resolve(const char *path, int *isdir) { (void)path; if (isdir) *isdir = 0; return -1; }
int fs_rm(const char *path) { (void)path; return 0; }
void fs_getcwd(char *buf, int max) { snprintf(buf, max, "/"); }
int fs_listdir(const char *path, char names[][64], int max) { (void)path; (void)names; (void)max; return 0; }

/* ── other kernel stubs ──────────────────────────────────────────────── */
static char kout[131072];
void kprintf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(kout + strlen(kout), sizeof(kout) - strlen(kout), fmt, ap);
    va_end(ap);
}
static int line_disabled(const char *name) {
    char needle[128];
    snprintf(needle, sizeof(needle), "%-15s %-40s disabled", name, "");
    /* Match just the name followed later by disabled on the same line. */
    char *p = strstr(kout, name);
    while (p) {
        char *eol = strchr(p, '\n');
        if (!eol) break;
        if (strstr(p, "disabled") < eol) return 1;
        p = strstr(eol + 1, name);
    }
    return 0;
}
static int line_enabled(const char *name) {
    char *p = strstr(kout, name);
    while (p) {
        char *eol = strchr(p, '\n');
        if (!eol) break;
        if (strstr(p, "enabled") < eol) return 1;
        p = strstr(eol + 1, name);
    }
    return 0;
}
int http_get(const char *h, uint16_t p, const char *pa, void *b, uint16_t m) { (void)h;(void)p;(void)pa;(void)b;(void)m; return -1; }
int https_get(const char *h, uint16_t p, const char *pa, void *b, uint16_t m) { (void)h;(void)p;(void)pa;(void)b;(void)m; return -1; }
int url_parse(const char *s, void *out) { (void)s;(void)out; return -1; }
uint64_t timer_get_milliseconds(void) { return 0; }
int mbedtls_base64_encode(unsigned char *d, size_t dl, size_t *ol, const unsigned char *s, size_t sl) {
    (void)d;(void)dl;(void)ol;(void)s;(void)sl; return -1;
}
int mbedtls_base64_decode(unsigned char *d, size_t dl, size_t *ol, const unsigned char *s, size_t sl) {
    (void)d;(void)dl;(void)ol;(void)s;(void)sl; return -1;
}
size_t strlcpy(char *dst, const char *src, size_t n) {
    size_t l = strlen(src);
    if (n) { size_t c = l < n - 1 ? l : n - 1; memcpy(dst, src, c); dst[c] = 0; }
    return l;
}
int strncpy_safe(char *dst, const char *src, size_t n) {
    if (!dst || !src || n == 0) return -1;
    strlcpy(dst, src, n);
    return strlen(src) >= n ? -1 : 0;
}

/* ── assertions ──────────────────────────────────────────────────────── */
static int failures;
#define CHECK(c, ...) do { if (!(c)) { failures++; printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); } } while (0)

static int has_repo(const char *name) {
    for (int i = 0; i < pkg_repo_count(); i++)
        if (strcmp(pkg_repo_name(i), name) == 0) return 1;
    return 0;
}

int main(void) {
    /* Fresh boot, no config: defaults are seeded and a conf file is created. */
    pkg_init();
    CHECK(fs_path_exists(PKG_CONF_FILE) == 0, "fetch.conf was not created on first boot");
    CHECK(has_repo("core") && has_repo("ccp"), "built-in repos missing on first boot");
    CHECK(pkg_repo_count() == 5, "expected 5 built-in repos, got %d", pkg_repo_count());

    /* CLI add persists to the conf file, and a reload sees it. */
    pkg_add_repo("myrepo", "https://example.com/codeos/packages");
    CHECK(has_repo("myrepo"), "repo add did not update in-memory list");
    file_t *f = find(PKG_CONF_FILE);
    CHECK(f && strstr(f->data, "repo = myrepo https://example.com/codeos/packages enabled"),
          "repo add did not persist to fetch.conf");
    pkg_reload_repos();
    CHECK(has_repo("myrepo"), "repo add did not survive reload");

    /* Manual edit: disable core, add another repo, change timestamp. */
    char edited[65536];
    snprintf(edited, sizeof(edited),
             "# hand edited\nlast-update = 12345\n\n"
             "repo = core file:///.pkg/core disabled\n"
             "repo = extra file:///.pkg/extra enabled\n"
             "repo = dev file:///.pkg/dev enabled\n"
             "repo = aur https://aur.codeos.dev/rpc enabled\n"
             "repo = ccp https://ccp.codeos.dev/rpc 0\n"
             "repo = handmade https://example.test/repo yes\n");
    fs_path_write(PKG_CONF_FILE, edited, (int)strlen(edited));
    pkg_reload_repos();
    CHECK(has_repo("handmade"), "manually added repo not seen after reload");
    CHECK(!has_repo("myrepo"), "removed repo still present after manual edit");
    kout[0] = 0;
    pkg_list_repos();
    CHECK(line_disabled("core"), "core was not disabled by manual edit");
    CHECK(line_disabled("ccp"), "ccp=0 was not parsed");

    /* CLI enable/disable persists through the conf file. */
    pkg_enable_repo("core");
    pkg_reload_repos();
    kout[0] = 0;
    pkg_list_repos();
    CHECK(line_enabled("core"), "enable did not persist");

    /* Legacy fallback: no conf file, old-style repos.index still loads. */
    nfiles = 0;
    const char *legacy = "# CodeOS CCP repo config\n# last-update: 999\noldone https://old.test/rpc 1\noldtwo https://old2.test/rpc 0\n";
    fs_path_write(PKG_REPOS_FILE, legacy, (int)strlen(legacy));
    pkg_reload_repos();
    CHECK(has_repo("oldone") && has_repo("oldtwo"), "legacy repos.index did not load");
    CHECK(pkg_repo_count() == 2, "legacy loader expected 2 repos, got %d", pkg_repo_count());
    kout[0] = 0;
    pkg_list_repos();
    CHECK(line_disabled("oldtwo"), "legacy disabled flag not parsed");

    printf(failures ? "fetch.conf checks: %d failures\n" : "fetch.conf checks: all passed\n", failures);
    return failures ? 1 : 0;
}

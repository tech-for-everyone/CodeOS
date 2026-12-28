#include "auth.h"
#include "fs.h"
#include "string.h"
#include "kprintf.h"

static auth_user_t g_users[AUTH_MAX_USERS];
static int g_user_count = 0;
static char g_current[AUTH_NAME_MAX] = "root";

static void str_copy(char *dst, size_t dstsz, const char *src) {
    if (!dst || dstsz == 0) return;
    if (!src) { dst[0] = 0; return; }
    size_t i = 0;
    for (; i + 1 < dstsz && src[i]; i++) dst[i] = src[i];
    dst[i] = 0;
}

static int streq(const char *a, const char *b) {
    if (!a || !b) return 0;
    while (*a && *b) { if (*a != *b) return 0; a++; b++; }
    return *a == 0 && *b == 0;
}

static unsigned int parse_u32(const char *s){
    unsigned int v=0; if(!s) return 0; while(*s>='0'&&*s<='9'){v=v*10+(unsigned)(*s-'0'); s++;} return v;
}

static void add_default(const char *name, const char *pass, uint32_t uid, uint32_t gid, const char *home) {
    if (g_user_count >= AUTH_MAX_USERS) return;
    auth_user_t *u = &g_users[g_user_count++];
    memset(u, 0, sizeof(*u));
    str_copy(u->name, sizeof(u->name), name);
    str_copy(u->pass, sizeof(u->pass), pass);
    u->uid = uid; u->gid = gid;
    str_copy(u->home, sizeof(u->home), home);
    str_copy(u->shell, sizeof(u->shell), "/bin/sh");
    u->active = 1;
}

static void load_passwd_file(void) {
    /* /etc/codeos.passwd format: name:password:uid:gid:home (simple, managed by CodeOS) */
    char buf[2048];
    int n = fs_path_read("/etc/codeos.passwd", buf, (int)sizeof(buf) - 1);
    if (n <= 0) return;
    buf[n] = 0;
    int i = 0;
    while (i < n) {
        char line[256];
        int l = 0;
        while (i < n && buf[i] != '\n' && l < (int)sizeof(line) - 1) line[l++] = buf[i++];
        if (i < n && buf[i] == '\n') i++;
        line[l] = 0;
        if (l == 0 || line[0] == '#') continue;
        /* parse name:pass:uid:gid:home */
        char *fields[6] = {0};
        int nf = 0;
        fields[nf++] = line;
        for (int j = 0; line[j] && nf < 6; j++) {
            if (line[j] == ':') { line[j] = 0; fields[nf++] = &line[j + 1]; }
        }
        if (nf < 2 || !fields[0] || !fields[0][0]) continue;
        const char *name = fields[0];
        const char *pass = fields[1] ? fields[1] : "";
        uint32_t uid = (nf > 2 && fields[2]) ? (uint32_t)parse_u32(fields[2]) : 1000;
        uint32_t gid = (nf > 3 && fields[3]) ? (uint32_t)parse_u32(fields[3]) : 1000;
        const char *home = (nf > 4 && fields[4] && fields[4][0]) ? fields[4] : "/home/user";
        int idx = auth_find_user(name);
        if (idx >= 0) {
            str_copy(g_users[idx].pass, sizeof(g_users[idx].pass), pass);
            g_users[idx].uid = uid; g_users[idx].gid = gid;
            str_copy(g_users[idx].home, sizeof(g_users[idx].home), home);
            g_users[idx].active = 1;
        } else if (g_user_count < AUTH_MAX_USERS) {
            auth_user_t *u = &g_users[g_user_count++];
            memset(u, 0, sizeof(*u));
            str_copy(u->name, sizeof(u->name), name);
            str_copy(u->pass, sizeof(u->pass), pass);
            u->uid = uid; u->gid = gid;
            str_copy(u->home, sizeof(u->home), home);
            str_copy(u->shell, sizeof(u->shell), "/bin/sh");
            u->active = 1;
        }
    }
}

static int save_passwd_file(void) {
    char buf[2048];
    int off = 0;
    for (int i = 0; i < g_user_count; i++) {
        if (!g_users[i].active) continue;
        /* name:pass:uid:gid:home */
        const char *name = g_users[i].name;
        const char *pass = g_users[i].pass;
        const char *home = g_users[i].home[0] ? g_users[i].home : "/home/user";
        /* manual format to avoid snprintf dependency issues */
        char line[256]; int l = 0;
        for (int j = 0; name[j] && l < 250; j++) line[l++] = name[j];
        line[l++] = ':';
        for (int j = 0; pass[j] && l < 250; j++) line[l++] = pass[j];
        line[l++] = ':';
        /* uid */
        char tmp[16]; int tl = 0; uint32_t v = g_users[i].uid;
        if (v == 0) tmp[tl++]='0'; else { char rev[16]; int r=0; while(v&&r<16){rev[r++]=('0'+(v%10));v/=10;} while(r--) tmp[tl++]=rev[r]; }
        for(int j=0;j<tl && l<250;j++) line[l++]=tmp[j];
        line[l++]=':';
        tl=0; v=g_users[i].gid; if (v==0) tmp[tl++]='0'; else { char rev[16]; int r=0; while(v&&r<16){rev[r++]=('0'+(v%10));v/=10;} while(r--) tmp[tl++]=rev[r]; }
        for(int j=0;j<tl && l<250;j++) line[l++]=tmp[j];
        line[l++]=':';
        for (int j = 0; home[j] && l < 250; j++) line[l++] = home[j];
        line[l++] = '\n'; line[l] = 0;
        if (off + l >= (int)sizeof(buf) - 1) break;
        for (int j = 0; j < l; j++) buf[off++] = line[j];
    }
    buf[off] = 0;
    fs_mkfile("/etc/codeos.passwd");
    return fs_path_write("/etc/codeos.passwd", buf, off) >= 0 ? 0 : -1;
}

void auth_init(void) {
    g_user_count = 0;
    memset(g_users, 0, sizeof(g_users));
    add_default("root", "", 0, 0, "/root");
    add_default("liveuser", "", 1000, 1000, "/root/home/liveuser");
    add_default("codeos", "", 1001, 1001, "/root/home/codeos");
    load_passwd_file();
    str_copy(g_current, sizeof(g_current), "liveuser");
    kprintf("AUTH: %d user(s) loaded\n", g_user_count);
}

int auth_user_count(void) {
    int n = 0; for (int i=0;i<g_user_count;i++) if(g_users[i].active) n++; return n;
}

const auth_user_t *auth_get_user(int index) {
    int n = 0;
    for (int i = 0; i < g_user_count; i++) {
        if (!g_users[i].active) continue;
        if (n == index) return &g_users[i];
        n++;
    }
    return NULL;
}

int auth_find_user(const char *name) {
    if (!name) return -1;
    for (int i = 0; i < g_user_count; i++) {
        if (g_users[i].active && streq(g_users[i].name, name)) return i;
    }
    return -1;
}

int auth_verify(const char *name, const char *password) {
    int idx = auth_find_user(name);
    if (idx < 0) return 0;
    const char *p = g_users[idx].pass;
    if (!p || p[0] == 0) return 1; /* no password set */
    if (!password) password = "";
    return streq(p, password);
}

int auth_set_password(const char *name, const char *password) {
    int idx = auth_find_user(name);
    if (idx < 0) return -1;
    str_copy(g_users[idx].pass, sizeof(g_users[idx].pass), password ? password : "");
    save_passwd_file();
    return 0;
}

int auth_add_user(const char *name, const char *password, uint32_t uid, uint32_t gid) {
    if (!name || !name[0]) return -1;
    if (auth_find_user(name) >= 0) return -2;
    if (g_user_count >= AUTH_MAX_USERS) return -3;
    auth_user_t *u = &g_users[g_user_count++];
    memset(u, 0, sizeof(*u));
    str_copy(u->name, sizeof(u->name), name);
    str_copy(u->pass, sizeof(u->pass), password ? password : "");
    u->uid = uid; u->gid = gid;
    /* home */
    char home[AUTH_HOME_MAX];
    int o=0; const char *pfx="/home/"; for(int j=0;pfx[j]&&o<AUTH_HOME_MAX-1;j++) home[o++]=pfx[j];
    for(int j=0;name[j]&&o<AUTH_HOME_MAX-1;j++) home[o++]=name[j]; home[o]=0;
    if (uid == 0) str_copy(home, sizeof(home), "/root");
    str_copy(u->home, sizeof(u->home), home);
    str_copy(u->shell, sizeof(u->shell), "/bin/sh");
    u->active = 1;
    /* also add to /etc/passwd-style dirs (best effort) */
    fs_mkdir(u->home);
    save_passwd_file();
    return 0;
}

int auth_remove_user(const char *name) {
    int idx = auth_find_user(name);
    if (idx < 0) return -1;
    if (g_users[idx].uid == 0) return -2; /* don't remove root */
    g_users[idx].active = 0;
    save_passwd_file();
    return 0;
}

const char *session_name(session_kind_t s) {
    switch (s) {
        case SESSION_HYPERDE_WAYLAND: return "HyperDE (Wayland)";
        case SESSION_HYPERDE_X11:     return "HyperDE (X11)";
        case SESSION_SNOW_DESKTOP:    return "Snow Desktop";
        case SESSION_CONSOLE:         return "Console";
        default: return "Unknown";
    }
}

const char *session_id(session_kind_t s) {
    switch (s) {
        case SESSION_HYPERDE_WAYLAND: return "hyperde-wayland";
        case SESSION_HYPERDE_X11:     return "hyperde-x11";
        case SESSION_SNOW_DESKTOP:    return "snow-desktop";
        case SESSION_CONSOLE:         return "console";
        default: return "unknown";
    }
}

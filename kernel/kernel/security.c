#include "security.h"
#include "security_advanced.h"
#include "ad_block.h"
#include "string.h"
#include "kprintf.h"
#include "fs.h"
#include "spinlock.h"

/* ── Security subsystem state ─────────────────────────────────────────────
 *
 * All mutable state is protected by sec_lock.  sec_log() is called from
 * interrupt-safe paths (e.g. the firewall check in the network stack), so
 * the lock must be a spinlock, not a mutex.
 */
static sec_audit_t    audit_log[SEC_AUDIT_MAX];
static int            audit_count;
static sec_integrity_t integrity[SEC_INTEGRITY_MAX];
static int            integrity_count;
static int            firewall_on;

#define SEC_MAX_RULES 16
#define SEC_RULE_LEN  64
#define SEC_MAX_PERMS 16
#define SEC_PERM_PATH 128

static char firewall_rules[SEC_MAX_RULES][SEC_RULE_LEN];
static int  firewall_rule_count;
static char perm_paths[SEC_MAX_PERMS][SEC_PERM_PATH];
static int  perm_table[SEC_MAX_PERMS];
static int  perm_count;

static spinlock_t sec_lock = SPINLOCK_INIT;

void sec_init(void) {
    spin_lock(&sec_lock);
    audit_count        = 0;
    integrity_count    = 0;
    firewall_on        = 0;
    firewall_rule_count = 0;
    perm_count         = 0;
    spin_unlock(&sec_lock);
    sec_advanced_init();
}

/* sec_log - append @msg to the circular audit ring (lock-safe). */
void sec_log(const char *msg) {
    if (!msg) return;
    spin_lock(&sec_lock);
    /* Ring eviction: drop the oldest entry when the log is full. */
    if (audit_count >= SEC_AUDIT_MAX) {
        for (int i = 0; i < SEC_AUDIT_MAX - 1; i++)
            audit_log[i] = audit_log[i + 1];
        audit_count = SEC_AUDIT_MAX - 1;
    }
    sec_audit_t *e = &audit_log[audit_count++];
    /* Manual copy avoids depending on strncpy_safe from an ISR path. */
    int i = 0;
    while (msg[i] && i < (int)(sizeof(e->msg) - 1))
        e->msg[i++] = msg[i];
    e->msg[i] = '\0';
    e->pid  = 0;
    e->uid  = 0;
    e->time = 0;
    spin_unlock(&sec_lock);
}

/* FNV-1a hash — non-cryptographic, used only for file integrity baselining. */
static uint32_t hash_file(const char *path) {
    char buf[FS_CONTENT_MAX];
    int n = fs_read(path, buf, FS_CONTENT_MAX);
    if (n <= 0) return 0;
    uint32_t h = 0x811c9dc5u; /* FNV offset basis */
    for (int i = 0; i < n; i++) {
        h ^= (uint8_t)buf[i];
        h *= 0x01000193u;      /* FNV prime */
    }
    return h;
}

int sec_integrity_add(const char *path) {
    if (!path) return -1;
    spin_lock(&sec_lock);
    if (integrity_count >= SEC_INTEGRITY_MAX) {
        spin_unlock(&sec_lock);
        return -1;
    }
    sec_integrity_t *e = &integrity[integrity_count];
    strncpy_safe(e->path, path, sizeof(e->path));
    e->hash      = hash_file(path);
    e->size      = 0;
    e->monitored = 1;
    integrity_count++;
    spin_unlock(&sec_lock);
    sec_log("integrity: added monitoring");
    return 0;
}

int sec_integrity_check(const char *path) {
    if (!path) return -1;
    spin_lock(&sec_lock);
    for (int i = 0; i < integrity_count; i++) {
        if (strcmp(integrity[i].path, path) == 0) {
            uint32_t expected = integrity[i].hash;
            spin_unlock(&sec_lock);
            uint32_t cur = hash_file(path);
            if (cur != expected) {
                kprintf("SECURITY: File '%s' MODIFIED! expected=0x%08x got=0x%08x\n",
                        path, expected, cur);
                /* Update stored hash so we do not re-alarm on every check. */
                spin_lock(&sec_lock);
                for (int j = 0; j < integrity_count; j++)
                    if (strcmp(integrity[j].path, path) == 0) {
                        integrity[j].hash = cur;
                        break;
                    }
                spin_unlock(&sec_lock);
                sec_log("integrity: file modified");
                sec_log(path);
                return 1;
            }
            return 0;
        }
    }
    spin_unlock(&sec_lock);
    return -1; /* not monitored */
}

void sec_integrity_list(void) {
    kprintf("Monitored files (%d):\n", integrity_count);
    for (int i = 0; i < integrity_count; i++) {
        kprintf("  %-40s hash=0x%08x\n",
                integrity[i].path, integrity[i].hash);
    }
    if (integrity_count == 0) kprintf("  (none)\n");
}

void sec_audit_dump(void) {
    kprintf("Security Audit Log (%d/%d entries):\n", audit_count, SEC_AUDIT_MAX);
    for (int i = 0; i < audit_count; i++)
        kprintf("  [%3d] %s\n", i, audit_log[i].msg);
    if (audit_count == 0) kprintf("  (empty)\n");
}

void sec_set_permissions(const char *path, int mode) {
    if (!path) return;
    spin_lock(&sec_lock);
    if (perm_count >= SEC_MAX_PERMS) { spin_unlock(&sec_lock); return; }
    strncpy_safe(perm_paths[perm_count], path, SEC_PERM_PATH);
    perm_table[perm_count] = mode;
    perm_count++;
    spin_unlock(&sec_lock);

    char buf[128];
    int n = snprintf(buf, sizeof(buf), "permissions set on %s", path);
    if (n < 0 || n >= (int)sizeof(buf)) buf[sizeof(buf) - 1] = '\0';
    sec_log(buf);
}

int sec_get_permissions(const char *path) {
    if (!path) return -1;
    spin_lock(&sec_lock);
    for (int i = 0; i < perm_count; i++) {
        if (strcmp(perm_paths[i], path) == 0) {
            int mode = perm_table[i];
            spin_unlock(&sec_lock);
            return mode;
        }
    }
    spin_unlock(&sec_lock);
    return -1;
}

int sec_enforce_firewall(int enable) {
    spin_lock(&sec_lock);
    firewall_on = enable;
    spin_unlock(&sec_lock);
    sec_log(enable ? "firewall enabled" : "firewall disabled");
    return 0;
}

int sec_firewall_enabled(void) {
    spin_lock(&sec_lock);
    int on = firewall_on;
    spin_unlock(&sec_lock);
    return on;
}

void sec_firewall_rule_add(const char *rule) {
    if (!rule) return;
    spin_lock(&sec_lock);
    if (firewall_rule_count >= SEC_MAX_RULES) { spin_unlock(&sec_lock); return; }
    strncpy_safe(firewall_rules[firewall_rule_count], rule, SEC_RULE_LEN);
    firewall_rule_count++;
    spin_unlock(&sec_lock);
    sec_log("firewall: rule added");
}

int sec_firewall_rule_count(void) {
    spin_lock(&sec_lock);
    int n = firewall_rule_count;
    spin_unlock(&sec_lock);
    return n;
}

void sec_firewall_rule_get(int index, char *buf, int bufsize) {
    if (!buf || bufsize <= 0) return;
    buf[0] = '\0';
    spin_lock(&sec_lock);
    if (index < 0 || index >= firewall_rule_count) { spin_unlock(&sec_lock); return; }
    strncpy_safe(buf, firewall_rules[index], bufsize);
    spin_unlock(&sec_lock);
}

void sec_firewall_rule_remove(int index) {
    spin_lock(&sec_lock);
    if (index < 0 || index >= firewall_rule_count) { spin_unlock(&sec_lock); return; }
    /* Compact the rules array. */
    for (int i = index; i < firewall_rule_count - 1; i++)
        memcpy(firewall_rules[i], firewall_rules[i + 1], SEC_RULE_LEN);
    firewall_rule_count--;
    firewall_rules[firewall_rule_count][0] = '\0';
    spin_unlock(&sec_lock);
    sec_log("firewall: rule removed");
}

void sec_firewall_rule_clear(void) {
    spin_lock(&sec_lock);
    firewall_rule_count = 0;
    for (int i = 0; i < SEC_MAX_RULES; i++) firewall_rules[i][0] = '\0';
    spin_unlock(&sec_lock);
    sec_log("firewall: all rules cleared");
}

static int parse_ip(const char *s, uint32_t *ip) {
    if (!s || !ip) return -1;
    *ip = 0;
    uint32_t val = 0, octet = 0;
    while (*s) {
        if (*s >= '0' && *s <= '9') {
            val = val * 10 + (uint32_t)(*s - '0');
            if (val > 255) return -1; /* invalid octet */
        } else if (*s == '.') {
            *ip = (*ip << 8) | val;
            val = 0;
            if (++octet > 3) return -1;
        } else {
            return -1;
        }
        s++;
    }
    *ip = (*ip << 8) | val;
    *ip = __builtin_bswap32(*ip);
    return octet == 3 ? 0 : -1;
}

int sec_firewall_check(uint32_t src_ip, uint32_t dst_ip, uint8_t proto,
                       uint16_t src_port, uint16_t dst_port) {
    (void)src_port;
    if (!firewall_on) return 1; /* fast-path: firewall off */

    for (int i = 0; i < firewall_rule_count; i++) {
        const char *r = firewall_rules[i];

        if (strcmp(r, "deny all")  == 0) return 0;
        if (strcmp(r, "allow all") == 0) return 1;

        if (strcmp(r, "deny tcp")   == 0 && proto ==  6) return 0;
        if (strcmp(r, "allow tcp")  == 0 && proto ==  6) return 1;
        if (strcmp(r, "deny udp")   == 0 && proto == 17) return 0;
        if (strcmp(r, "allow udp")  == 0 && proto == 17) return 1;
        if (strcmp(r, "deny icmp")  == 0 && proto ==  1) return 0;
        if (strcmp(r, "allow icmp") == 0 && proto ==  1) return 1;

        uint32_t rule_ip   = 0;
        uint16_t rule_port = 0;

        if (strncmp(r, "deny from ", 10) == 0 && parse_ip(r + 10, &rule_ip) == 0) {
            if (src_ip == rule_ip) return 0;
        } else if (strncmp(r, "deny to ", 8) == 0 && parse_ip(r + 8, &rule_ip) == 0) {
            if (dst_ip == rule_ip) return 0;
        } else if (strncmp(r, "deny port ", 10) == 0) {
            const char *pr = r + 10;
            while (*pr >= '0' && *pr <= '9')
                rule_port = (uint16_t)(rule_port * 10 + (*pr++ - '0'));
            if (dst_port == rule_port) return 0;
        } else if (strncmp(r, "allow from ", 11) == 0 && parse_ip(r + 11, &rule_ip) == 0) {
            if (src_ip == rule_ip) return 1;
        }
    }
    return 1; /* default allow */
}

void sec_status(void) {
    kprintf("System Security Status:\n");
    kprintf("  Firewall:       %s\n", firewall_on ? "ENABLED" : "disabled");
    kprintf("  Rules:          %d/%d\n", firewall_rule_count, SEC_MAX_RULES);
    for (int i = 0; i < firewall_rule_count; i++)
        kprintf("    [%2d] %s\n", i, firewall_rules[i]);
    kprintf("  Integrity:      %d/%d files monitored\n",
            integrity_count, SEC_INTEGRITY_MAX);
    kprintf("  Audit entries:  %d/%d\n", audit_count, SEC_AUDIT_MAX);
    kprintf("  Permissions:    %d/%d entries\n", perm_count, SEC_MAX_PERMS);
    kprintf("  AdBlock:        %s (%d domains)\n",
            adblock_is_enabled() ? "ON" : "OFF", adblock_domain_count());
}

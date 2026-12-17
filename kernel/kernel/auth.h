#ifndef AUTH_H
#define AUTH_H

#include <stdint.h>

#define AUTH_NAME_MAX 32
#define AUTH_PASS_MAX 64
#define AUTH_HOME_MAX 64
#define AUTH_MAX_USERS 16

typedef struct {
    char name[AUTH_NAME_MAX];
    char pass[AUTH_PASS_MAX]; /* plain for now; empty = no password */
    uint32_t uid;
    uint32_t gid;
    char home[AUTH_HOME_MAX];
    char shell[32];
    int active;
} auth_user_t;

/* Session/desktop choices shown by GDM. */
typedef enum {
    SESSION_HYPERDE_WAYLAND = 0,
    SESSION_HYPERDE_X11     = 1,
    SESSION_SNOW_DESKTOP    = 2,
    SESSION_CONSOLE         = 3,
    SESSION_COUNT
} session_kind_t;

void auth_init(void);
int auth_user_count(void);
const auth_user_t *auth_get_user(int index);
int auth_find_user(const char *name);
int auth_verify(const char *name, const char *password);
int auth_set_password(const char *name, const char *password);
int auth_add_user(const char *name, const char *password, uint32_t uid, uint32_t gid);
int auth_remove_user(const char *name);

const char *session_name(session_kind_t s);
const char *session_id(session_kind_t s);

#endif

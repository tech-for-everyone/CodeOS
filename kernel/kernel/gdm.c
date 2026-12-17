/* gdm.c — CodeOS greeter (GDM-like): user + password + session chooser.
 *
 * Shows a login/session chooser on the framebuffer before the desktop starts.
 * Auto-logins after a timeout only when the selected user has no password.
 * Sessions: HyperDE (Wayland/X11), Snow Desktop, Console.
 */
#include "gdm.h"
#include "bootsplash.h"
#include "auth.h"
#include "../arch/x86_64/fb.h"
#include "../../pkgs/core/panels/src/windows.h"
#include "string.h"
#include "pixelman.h"
#include "version.h"
#include "../drivers/keyboard.h"
#include "../drivers/input.h"
#include "kprintf.h"
#include "../drivers/mouse.h"


extern uint64_t timer_get_milliseconds(void);
extern void timer_sleep_ms(uint64_t ms);
extern void hyperde_config_set_backend(int wayland);
extern int hyperde_config_backend(void);
extern void fb_cursor_hide(void);
extern void fb_cursor_show(void);
extern void fb_cursor_move(int x, int y);
extern void fb_cursor_render(void);


/* exported selection (read by main) */
int g_gdm_selected_session = 0;
char g_gdm_username[32] = "root";


static void str_copy(char *dst, size_t dstsz, const char *src) {
    if (!dst || dstsz == 0) return;
    if (!src) { dst[0] = 0; return; }
    size_t i = 0; for (; i + 1 < dstsz && src[i]; i++) dst[i] = src[i]; dst[i] = 0;
}
static int streq(const char *a, const char *b) {
    if (!a || !b) return 0;
    while (*a && *b) { if (*a != *b) return 0; a++; b++; }
    return *a == 0 && *b == 0;
}

static void draw_option(uint32_t *buf, int stride, pm_rect_t clip,
                        int x, int y, int w, int h,
                        const char *label, int sel) {
    uint32_t bg = sel ? C_MAUVE : C_SURFACE1;
    uint32_t fg = sel ? C_BASE : C_TEXT;
    uint32_t border = sel ? C_MAUVE : C_OVERLAY0;
    pm_composite_fill_rounded_rect(buf, stride, clip, x, y, w, h, 6, bg);
    pm_composite_rect(buf, stride, clip, x, y, w, 1, border);
    pm_composite_rect(buf, stride, clip, x, y + h - 1, w, 1, border);
    pm_composite_rect(buf, stride, clip, x, y, 1, h, border);
    pm_composite_rect(buf, stride, clip, x + w - 1, y, 1, h, border);
    int lw = fb_text_width(label);
    fb_drawstr_px(x + (w - lw) / 2, y + (h - 16) / 2, label, fg, bg);
}

static void draw_text_input(uint32_t *buf, int stride, pm_rect_t clip,
                            int x, int y, int w, int h,
                            const char *label, const char *value, int masked, int focused) {
    uint32_t border = focused ? C_MAUVE : C_OVERLAY0;
    pm_composite_fill_rounded_rect(buf, stride, clip, x, y, w, h, 6, C_SURFACE1);
    pm_composite_rect(buf, stride, clip, x, y, w, 1, border);
    pm_composite_rect(buf, stride, clip, x, y + h - 1, w, 1, border);
    pm_composite_rect(buf, stride, clip, x, y, 1, h, border);
    pm_composite_rect(buf, stride, clip, x + w - 1, y, 1, h, border);
    fb_drawstr_px(x - fb_text_width(label) - 10, y + (h - 16) / 2, label, C_SUBTEXT0, C_SURFACE0);
    char shown[80];
    int n = 0;
    if (masked) {
        int len = (int)strlen(value);
        if (len > 60) len = 60;
        for (int i = 0; i < len; i++) shown[n++] = '*';
        shown[n] = 0;
    } else {
        str_copy(shown, sizeof(shown), value);
    }
    if (focused) {
        int l = (int)strlen(shown);
        if (l < (int)sizeof(shown) - 2) { shown[l] = '_'; shown[l+1] = 0; }
    }
    if (shown[0] == 0 && !focused) { str_copy(shown, sizeof(shown), ""); }
    fb_drawstr_px(x + 10, y + (h - 16) / 2, shown, C_TEXT, C_SURFACE1);
}

struct gdm_layout {
    int cx, cy, card_w, card_h;
    int user_x, user_y, user_w, user_h;
    int pass_x, pass_y, pass_w, pass_h;
    int opt_x, opt_y, opt_w, opt_h, opt_gap;
    int login_x, login_y, login_w, login_h;
};

static void layout_compute(struct gdm_layout *L) {
    int sw = (int)fb_getwidth();
    int sh = (int)fb_getheight();
    L->card_w = 520; L->card_h = 300;
    L->cx = (sw - L->card_w) / 2;
    L->cy = sh / 2 - 120;
    L->user_x = L->cx + 170; L->user_y = L->cy + 110; L->user_w = 280; L->user_h = 30;
    L->pass_x = L->cx + 170; L->pass_y = L->cy + 152; L->pass_w = 280; L->pass_h = 30;
    L->opt_w = 100; L->opt_h = 28; L->opt_gap = 8;
    L->opt_x = L->cx + 110; L->opt_y = L->cy + 200;
    const char *login = "Log In";
    int lw = fb_text_width(login);
    L->login_w = lw + 44; L->login_h = 32;
    L->login_x = L->cx + L->card_w - L->login_w - 36;
    L->login_y = L->cy + L->card_h - 48;
}

static int in_rect(int mx, int my, int x, int y, int w, int h) {
    return mx >= x && my >= y && mx < x + w && my < y + h;
}

static void draw_screen(const char *username, const char *password, int focus_pw,
                        session_kind_t session, int secs_left, const char *status, int status_err) {
    int sw = (int)fb_getwidth();
    int sh = (int)fb_getheight();
    if (sw == 0 || sh == 0) return;
    uint32_t *buf = fb_get_active_buffer();
    int stride = fb_get_pitch();
    pm_rect_t clip = {0, 0, sw, sh};

    pm_composite_rect(buf, stride, clip, 0, 0, sw, sh, C_BASE);

    const char *title = KERNEL_OS;
    int tw = fb_text_width(title);
    fb_drawstr_px((sw - tw) / 2, sh / 2 - 170, title, C_TEXT, C_BASE);
    const char *sub = "Sign in";
    int suw = fb_text_width(sub);
    fb_drawstr_px((sw - suw) / 2, sh / 2 - 146, sub, C_SUBTEXT0, C_BASE);

    struct gdm_layout L; layout_compute(&L);
    int card_w = L.card_w;
    int card_h = L.card_h;
    int cx = L.cx;
    int cy = L.cy;
    pm_composite_fill_rounded_rect(buf, stride, clip, cx, cy, card_w, card_h, 12, C_SURFACE0);
    pm_composite_rect(buf, stride, clip, cx, cy, card_w, 1, C_SURFACE1);
    pm_composite_rect(buf, stride, clip, cx, cy + card_h - 1, card_w, 1, C_SURFACE1);
    pm_composite_rect(buf, stride, clip, cx, cy, 1, card_h, C_SURFACE1);
    pm_composite_rect(buf, stride, clip, cx + card_w - 1, cy, 1, card_h, C_SURFACE1);

    /* avatar */
    int ax = cx + 36;
    int ay = cy + 28;
    pm_composite_fill_rounded_rect(buf, stride, clip, ax, ay, 56, 56, 28, C_SURFACE1);
    char initial[2] = { username && username[0] ? username[0] : 'u', 0 };
    if (initial[0] >= 'a' && initial[0] <= 'z') initial[0] = (char)(initial[0] - 'a' + 'A');
    fb_drawstr_px(ax + 24, ay + 20, initial, C_TEXT, C_SURFACE1);
    fb_drawstr_px(ax + 72, ay + 8, username && username[0] ? username : "(user)", C_TEXT, C_SURFACE0);
    fb_drawstr_px(ax + 72, ay + 30, "Local account", C_SUBTEXT0, C_SURFACE0);

    /* inputs */
    int lx = cx + 170;
    int iy = cy + 110;
    draw_text_input(buf, stride, clip, lx, iy, 280, 30, "User:", username ? username : "", 0, !focus_pw);
    draw_text_input(buf, stride, clip, lx, iy + 42, 280, 30, "Password:", password ? password : "", 1, focus_pw);

    /* session row */
    const char *slabel = "Session:";
    fb_drawstr_px(cx + 36, cy + 206, slabel, C_SUBTEXT0, C_SURFACE0);
    int opt_w = 100;
    int opt_h = 28;
    int gap = 8;
    int ox = cx + 110;
    int oy = cy + 200;
    for (int i = 0; i < (int)SESSION_COUNT; i++) {
        const char *nm = (i==SESSION_HYPERDE_WAYLAND)?"Wayland":(i==SESSION_HYPERDE_X11)?"X11":(i==SESSION_SNOW_DESKTOP)?"Snow":"Console";
        draw_option(buf, stride, clip, ox + i*(opt_w+gap), oy, opt_w, opt_h, nm, (int)session == i);
    }

    /* login button */
    const char *login = "Log In";
    int lw = fb_text_width(login);
    int bw = lw + 44;
    int bh = 32;
    int bxx = cx + card_w - bw - 36;
    int byy = cy + card_h - 48;
    pm_composite_fill_rounded_rect(buf, stride, clip, bxx, byy, bw, bh, 6, C_MAUVE);
    fb_drawstr_px(bxx + (bw - lw) / 2, byy + 8, login, C_BASE, C_MAUVE);

    /* hint / status */
    const char *hint = "Mouse: click  Tab: field  Up/Down: user  Left/Right: session  Enter: log in";
    int hw = fb_text_width(hint);
    fb_drawstr_px((sw - hw) / 2, cy + card_h + 18, hint, C_SUBTEXT0, C_BASE);

    if (status && status[0]) {
        uint32_t col = status_err ? 0x00F38BA8 : C_SUBTEXT0;
        int sw2 = fb_text_width(status);
        pm_composite_rect(buf, stride, clip, (sw - sw2) / 2 - 8, cy + card_h + 38, sw2 + 16, 18, C_BASE);
        fb_drawstr_px((sw - sw2) / 2, cy + card_h + 40, status, col, C_BASE);
    } else {
        char auto_line[64];
        if (secs_left > 0) sprintf(auto_line, "Auto login in %ds (if no password)", secs_left);
        else sprintf(auto_line, " ");
        int aw = fb_text_width(auto_line);
        pm_composite_rect(buf, stride, clip, (sw - 320) / 2, cy + card_h + 38, 320, 18, C_BASE);
        fb_drawstr_px((sw - aw) / 2, cy + card_h + 40, auto_line, C_SUBTEXT0, C_BASE);
    }
}

static int gdm_session_to_backend(session_kind_t s) {
    return (s == SESSION_HYPERDE_WAYLAND) ? 1 : 0;
}

void gdm_show(int timeout_ms) {
    char username[AUTH_NAME_MAX];
    char password[AUTH_PASS_MAX];
    str_copy(username, sizeof(username), "root");
    password[0] = 0;
    int focus_pw = 0;
    session_kind_t session = SESSION_HYPERDE_WAYLAND;
    if (hyperde_config_backend() == 0) session = SESSION_HYPERDE_X11;
    int user_idx = auth_find_user(username);
    if (user_idx < 0) user_idx = 0;

    uint64_t start = timer_get_milliseconds();
    int last_secs = -1;
    char status[96] = {0};
    int status_err = 0;

    /* drain stale keys */
    for (int i = 0; i < 32; i++) {
        input_poll();
        key_event_t ev;
        if (!keyboard_get_event(&ev)) break;
    }

    mouse_set_bounds((int)fb_getwidth() - 1, (int)fb_getheight() - 1);
    if (mouse_get_x() == 0 && mouse_get_y() == 0)
        mouse_set_pos((int)fb_getwidth() / 2, (int)fb_getheight() / 2);
    fb_cursor_init();
    fb_cursor_show();
    int prev_buttons = mouse_get_buttons();
    /* initial draw */
    {
        const auth_user_t *u0 = (user_idx >= 0) ? auth_get_user(user_idx) : NULL;
        int can_auto0 = (u0 && u0->pass[0] == 0);
        int secs0 = (timeout_ms > 0 && can_auto0) ? ((timeout_ms + 999) / 1000) : 0;
        fb_cursor_hide();
        draw_screen(username, password, focus_pw, session, secs0, status, status_err);
        fb_cursor_show();
        last_secs = secs0;
    }

    for (;;) {
        uint64_t now = timer_get_milliseconds();
        int elapsed = (int)(now - start);
        int remaining_ms = timeout_ms - elapsed;
        const auth_user_t *u = (user_idx >= 0) ? auth_get_user(user_idx) : NULL;
        int can_auto = (u && u->pass[0] == 0);
        int secs_left = (timeout_ms > 0 && can_auto) ? (remaining_ms + 999) / 1000 : 0;
        if (timeout_ms > 0 && can_auto && remaining_ms <= 0) {
            /* auto login */
            if (u) str_copy(username, sizeof(username), u->name);
            goto do_login;
        }
        if (secs_left != last_secs || status[0]) {
            fb_cursor_hide();
            draw_screen(username, password, focus_pw, session, secs_left, status, status_err);
            fb_cursor_show();
            last_secs = secs_left;
        }

        input_poll();
        /* mouse: move cursor + handle clicks */
        {
            int mx = mouse_get_x(), my = mouse_get_y();
            int buttons = mouse_get_buttons();
            int pressed = (buttons & MOUSE_LEFT) && !(prev_buttons & MOUSE_LEFT);
            prev_buttons = buttons;
            fb_cursor_move(mx, my);
            fb_cursor_render();
            if (pressed) {
                struct gdm_layout L; layout_compute(&L);
                status[0] = 0; status_err = 0;
                start = timer_get_milliseconds();
                last_secs = -1;
                if (in_rect(mx,my,L.user_x,L.user_y,L.user_w,L.user_h)) {
                    focus_pw = 0;
                    fb_cursor_hide(); draw_screen(username,password,focus_pw,session,secs_left,status,status_err); fb_cursor_show();
                } else if (in_rect(mx,my,L.pass_x,L.pass_y,L.pass_w,L.pass_h)) {
                    focus_pw = 1;
                    fb_cursor_hide(); draw_screen(username,password,focus_pw,session,secs_left,status,status_err); fb_cursor_show();
                } else if (in_rect(mx,my,L.login_x,L.login_y,L.login_w,L.login_h)) {
                    goto do_login;
                } else {
                    for (int i=0;i<(int)SESSION_COUNT;i++) {
                        int ox = L.opt_x + i*(L.opt_w+L.opt_gap);
                        if (in_rect(mx,my,ox,L.opt_y,L.opt_w,L.opt_h)) {
                            session = (session_kind_t)i;
                            fb_cursor_hide(); draw_screen(username,password,focus_pw,session,secs_left,status,status_err); fb_cursor_show();
                            break;
                        }
                    }
                }
            }
        }

        key_event_t ev;
        while (keyboard_get_event(&ev)) {
            if (!ev.pressed) continue;
            int k = ev.keycode;
            status[0] = 0; status_err = 0;
            /* any user interaction cancels auto-login timeout */
            start = timer_get_milliseconds();
            last_secs = -1;
            if (k == '\t') {
                focus_pw = !focus_pw;
                fb_cursor_hide(); draw_screen(username, password, focus_pw, session, secs_left, status, status_err); fb_cursor_show();
            } else if (k == KEY_LEFT) {
                if ((int)session > 0) session = (session_kind_t)((int)session - 1);
                fb_cursor_hide(); draw_screen(username, password, focus_pw, session, secs_left, status, status_err); fb_cursor_show();
            } else if (k == KEY_RIGHT) {
                if ((int)session < (int)SESSION_COUNT - 1) session = (session_kind_t)((int)session + 1);
                fb_cursor_hide(); draw_screen(username, password, focus_pw, session, secs_left, status, status_err); fb_cursor_show();
            } else if (k == KEY_UP) {
                int count = auth_user_count();
                if (count > 0) { user_idx = (user_idx + count - 1) % count; const auth_user_t *nu = auth_get_user(user_idx); if (nu) { str_copy(username,sizeof(username),nu->name); password[0]=0; } }
                fb_cursor_hide(); draw_screen(username, password, focus_pw, session, secs_left, status, status_err); fb_cursor_show();
            } else if (k == KEY_DOWN) {
                int count = auth_user_count();
                if (count > 0) { user_idx = (user_idx + 1) % count; const auth_user_t *nu = auth_get_user(user_idx); if (nu) { str_copy(username,sizeof(username),nu->name); password[0]=0; } }
                fb_cursor_hide(); draw_screen(username, password, focus_pw, session, secs_left, status, status_err); fb_cursor_show();
            } else if (k == '\n' || k == '\r') {
                goto do_login;
            } else if (k == '\b' || k == 127) {
                char *t = focus_pw ? password : username;
                int l = (int)strlen(t);
                if (l > 0) t[l-1] = 0;
                /* keep user_idx in sync when username edited */
                if (!focus_pw) { int fi = auth_find_user(username); if (fi >= 0) { /* map to active index */ int ai=0; for(int i=0;i<auth_user_count();i++){ const auth_user_t *au=auth_get_user(i); if(au && streq(au->name, username)){ ai=i; break;} } user_idx=ai; } }
                fb_cursor_hide(); draw_screen(username, password, focus_pw, session, secs_left, status, status_err); fb_cursor_show();
            } else if (k >= 32 && k < 127) {
                char *t = focus_pw ? password : username;
                size_t cap = focus_pw ? sizeof(password) : sizeof(username);
                int l = (int)strlen(t);
                if (l < (int)cap - 1) { t[l] = (char)k; t[l+1] = 0; }
                if (!focus_pw) { int fi = auth_find_user(username); if (fi >= 0) { int ai=0; for(int i=0;i<auth_user_count();i++){ const auth_user_t *au=auth_get_user(i); if(au && streq(au->name, username)){ ai=i; break;} } user_idx=ai; } }
                draw_screen(username, password, focus_pw, session, secs_left, status, status_err);
            }
            continue;
        do_login:
            if (!auth_verify(username, password)) {
                str_copy(status, sizeof(status), "Incorrect password");
                status_err = 1;
                password[0] = 0;
                focus_pw = 1;
                start = timer_get_milliseconds(); /* reset auto timer */
                fb_cursor_hide(); draw_screen(username, password, focus_pw, session, 0, status, status_err); fb_cursor_show();
                continue;
            }
            /* authenticated */
            goto done;
        }
        timer_sleep_ms(20);
    }
done:
    hyperde_config_set_backend(gdm_session_to_backend(session));
    /* store session choice for main */
    g_gdm_selected_session = (int)session;
    str_copy(g_gdm_username, sizeof(g_gdm_username), username);
    kprintf("gdm: login user=%s session=%s\n", username, session_name(session));
}


/* HyperDE named palette themes.
 *
 * The compositor shell used to hard-code one mint-on-slate palette (plus a few
 * stray colour literals in the painters).  This table gives each theme a full
 * palette, including the bar/window-band colours, so `theme = "..."` in
 * conf.lua actually repaints the whole desktop chrome.
 *
 * Keep `signal` first: it is the default and the one the static Palette in
 * hyperde_shell.cpp mirrors.
 */
#include "hyperde_internal.hpp"

struct ThemeDef {
    const char *name;
    Palette pal;
};

/* Order matches struct Palette:
 * accent, green, text, sub, glass_top, glass_bot, glass_alpha,
 * focused_border, normal_border, border_width, bar_h,
 * bar_bg, title_bg, title_dim, sep, close, shadow, highlight, dim */
static const ThemeDef THEMES[] = {
    { "signal", {
        0x007CFFB2, 0x0034D399, 0x00E8ECF1, 0x0087929D,
        0x001A2028, 0x0010151B, 0xF0,
        0x007CFFB2, 0x00384452, 1, 30,
        0x0010151B, 0x001B2430, 0x00161C24, 0x00283340,
        0x00FF6B7A, 0x00000000, 0x00FFFFFF, 0x00607080
    }},
    { "amber", {
        0x00FFB454, 0x00A3D977, 0x00F5E9D8, 0x00A18A70,
        0x00241B12, 0x0016100B, 0xF0,
        0x00FFB454, 0x00473524, 1, 30,
        0x0016100B, 0x00241B12, 0x001C140D, 0x00423222,
        0x00FF7A66, 0x00000000, 0x00FFFFFF, 0x007A6752
    }},
    { "ice", {
        0x0066D9EF, 0x004FD6A6, 0x00E7F5F9, 0x0080A3AE,
        0x0016252D, 0x000D171C, 0xF0,
        0x0066D9EF, 0x00334E59, 1, 30,
        0x000D171C, 0x0016252D, 0x00121E24, 0x002A414B,
        0x00FF6B81, 0x00000000, 0x00FFFFFF, 0x005E7D88
    }},
    { "violet", {
        0x00C792EA, 0x007EE787, 0x00F0E9F7, 0x009C8CB0,
        0x0020182B, 0x00140F1D, 0xF0,
        0x00C792EA, 0x00423452, 1, 30,
        0x00140F1D, 0x0020182B, 0x001A1324, 0x00382A49,
        0x00FF6B9D, 0x00000000, 0x00FFFFFF, 0x006F5F82
    }},
    { "crimson", {
        0x00FF6B81, 0x007BD88A, 0x00F8E9EC, 0x00A9838C,
        0x002A161E, 0x00180C11, 0xF0,
        0x00FF6B81, 0x00502A35, 1, 30,
        0x00180C11, 0x002A161E, 0x00201217, 0x00432530,
        0x00FF3B30, 0x00000000, 0x00FFFFFF, 0x00806A70
    }},
    { "forest", {
        0x0096E06A, 0x005EE08A, 0x00E9F4E5, 0x0089A085,
        0x001A261C, 0x000F1711, 0xF0,
        0x0096E06A, 0x00354D3A, 1, 30,
        0x000F1711, 0x001A261C, 0x00141D16, 0x002C4030,
        0x00FF6B6B, 0x00000000, 0x00FFFFFF, 0x006B8268
    }},
    { "paper", {
        0x000A6EBD, 0x001F9E57, 0x001B2430, 0x005F6E7D,
        0x00F7F9FC, 0x00E9EEF5, 0xFF,
        0x000A6EBD, 0x00B9C5D3, 1, 30,
        0x00F2F5FA, 0x00E9F0F8, 0x00DEE6F0, 0x00C7D3E1,
        0x00D64545, 0x00202A35, 0x00000000, 0x008A97A5
    }},
};

static const uint32_t THEME_COUNT = (uint32_t)(sizeof(THEMES) / sizeof(THEMES[0]));

static int lower_ascii(int c) {
    return (c >= 'A' && c <= 'Z') ? c + ('a' - 'A') : c;
}

static int name_equal(const char *a, const char *b) {
    if (!a || !b) return 0;
    while (*a && *b) {
        if (lower_ascii((unsigned char)*a) != lower_ascii((unsigned char)*b)) return 0;
        a++; b++;
    }
    return *a == 0 && *b == 0;
}

extern "C" uint32_t hyperde_theme_count(void) { return THEME_COUNT; }

extern "C" const char *hyperde_theme_name_at(uint32_t idx) {
    return idx < THEME_COUNT ? THEMES[idx].name : "";
}

extern "C" const char *hyperde_theme_default_name(void) { return THEMES[0].name; }

extern "C" int hyperde_theme_lookup(const char *name, Palette *out) {
    if (!name || !out) return 0;
    for (uint32_t i = 0; i < THEME_COUNT; i++) {
        if (name_equal(name, THEMES[i].name)) {
            *out = THEMES[i].pal;
            return 1;
        }
    }
    return 0;
}

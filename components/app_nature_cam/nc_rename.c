// SPDX-License-Identifier: Apache-2.0
/* Rename screen: 30-key keyboard (English, Bulgarian phonetic, symbols) with
 * shift, editing a UTF-8 title of up to NC_RENAME_MAX_CHARS characters. */
#include <stdio.h>
#include <string.h>

#include "nc_ui_priv.h"

#define GSP_BUNDLE_ENABLE_RAW_IDS 1
#include "bundle_gsp.h"

/* Rows of 12 / 11 / 7 keys, matching KEY_ROWS in tools/gen_scene.py. */
static const char *const KEYS_EN[NC_KEYS] = {
    "q", "w", "e", "r", "t", "y", "u", "i", "o", "p", "-", "_",
    "a", "s", "d", "f", "g", "h", "j", "k", "l", "'", ".",
    "z", "x", "c", "v", "b", "n", "m",
};
static const char *const KEYS_EN_UP[NC_KEYS] = {
    "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P", "-", "_",
    "A", "S", "D", "F", "G", "H", "J", "K", "L", "'", ".",
    "Z", "X", "C", "V", "B", "N", "M",
};
static const char *const KEYS_BG[NC_KEYS] = {
    "я", "в", "е", "р", "т", "ъ", "у", "и", "о", "п", "ш", "щ",
    "а", "с", "д", "ф", "г", "х", "й", "к", "л", "ю", "ч",
    "з", "ь", "ц", "ж", "б", "н", "м",
};
static const char *const KEYS_BG_UP[NC_KEYS] = {
    "Я", "В", "Е", "Р", "Т", "Ъ", "У", "И", "О", "П", "Ш", "Щ",
    "А", "С", "Д", "Ф", "Г", "Х", "Й", "К", "Л", "Ю", "Ч",
    "З", "Ь", "Ц", "Ж", "Б", "Н", "М",
};
static const char *const KEYS_NUM[NC_KEYS] = {
    "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "(", ")",
    "-", "_", ".", ",", "!", "?", "&", "+", "=", "'", "\"",
    "@", "#", "%", "/", ":", ";", "*",
};

static esp_gsp_err_t key_label(esp_gsp_handle_t ui, int i, const char *t)
{
#define K(n) case n: return gsp_camera_key_l_##n##_set_text(ui, t);
    switch (i) {
        K(0) K(1) K(2) K(3) K(4) K(5) K(6) K(7) K(8) K(9) K(10) K(11) K(12) K(13) K(14)
        K(15) K(16) K(17) K(18) K(19) K(20) K(21) K(22) K(23) K(24) K(25) K(26) K(27) K(28) K(29)
    default:
        return ESP_GSP_ERR_INVALID_ARG;
    }
#undef K
}

static bool (*const KEY_EVENT[NC_KEYS])(const esp_gsp_event_t *) = {
    gsp_camera_event_is_key_0, gsp_camera_event_is_key_1, gsp_camera_event_is_key_2, gsp_camera_event_is_key_3,
    gsp_camera_event_is_key_4, gsp_camera_event_is_key_5, gsp_camera_event_is_key_6, gsp_camera_event_is_key_7,
    gsp_camera_event_is_key_8, gsp_camera_event_is_key_9, gsp_camera_event_is_key_10, gsp_camera_event_is_key_11,
    gsp_camera_event_is_key_12, gsp_camera_event_is_key_13, gsp_camera_event_is_key_14, gsp_camera_event_is_key_15,
    gsp_camera_event_is_key_16, gsp_camera_event_is_key_17, gsp_camera_event_is_key_18, gsp_camera_event_is_key_19,
    gsp_camera_event_is_key_20, gsp_camera_event_is_key_21, gsp_camera_event_is_key_22, gsp_camera_event_is_key_23,
    gsp_camera_event_is_key_24, gsp_camera_event_is_key_25, gsp_camera_event_is_key_26, gsp_camera_event_is_key_27,
    gsp_camera_event_is_key_28, gsp_camera_event_is_key_29,
};

static const char *const *layout_keys(const struct app_nature_cam *s)
{
    switch (s->layout) {
    case KB_BG:
        return s->shift ? KEYS_BG_UP : KEYS_BG;
    case KB_NUM:
        return KEYS_NUM;
    default:
        return s->shift ? KEYS_EN_UP : KEYS_EN;
    }
}

static size_t utf8_chars(const char *t)
{
    size_t n = 0;
    for (; *t; ++t) {
        n += ((unsigned char)*t & 0xC0) != 0x80;
    }
    return n;
}

static void refresh_keys(struct app_nature_cam *s)
{
    const char *const *keys = layout_keys(s);
    for (int i = 0; i < NC_KEYS; ++i) {
        nc_remember(s, key_label(s->ui, i, keys[i]));
    }
    nc_remember(s, gsp_camera_shift_on_set_visible(s->ui, s->shift && s->layout != KB_NUM));
    nc_remember(s, gsp_camera_key_num_l_set_text(s->ui, s->layout == KB_NUM ? "ABC" : "123"));
    nc_remember(s, gsp_camera_key_lang_l_set_text(s->ui, s->layout == KB_BG ? "EN" : "\xD0\x91\xD0\x93"));
}

static void refresh_text(struct app_nature_cam *s)
{
    char shown[APP_NC_NAME_MAX + 2];
    snprintf(shown, sizeof(shown), "%s|", s->text);
    nc_remember(s, gsp_camera_rename_text_set_text(s->ui, shown));
    char len[12];
    snprintf(len, sizeof(len), "%u/%u", (unsigned)utf8_chars(s->text), (unsigned)NC_RENAME_MAX_CHARS);
    nc_remember(s, gsp_camera_rename_len_set_text(s->ui, len));
}

void nc_rename_open(struct app_nature_cam *s)
{
    app_nc_photo_info_t info = { 0 };
    (void)s->hooks.photo_info(s->hooks.ctx, s->viewer_index, &info);
    /* Unnamed photos show as IMG_xxxx: start empty and say what empty means. */
    const bool unnamed = strncmp(info.name, "IMG_", 4) == 0 && strlen(info.name) == 8;
    snprintf(s->text, sizeof(s->text), "%s", unnamed ? "" : info.name);
    char hint[APP_NC_NAME_MAX + 32];
    snprintf(hint, sizeof(hint), "Photo name (empty keeps %s)", unnamed ? info.name : "the IMG_ name");
    nc_remember(s, gsp_camera_rename_hint_set_text(s->ui, hint));
    s->layout = KB_EN;
    s->shift = s->text[0] == '\0';
    refresh_keys(s);
    refresh_text(s);
    nc_set_mode(s, MODE_RENAME);
}

static void type_key(struct app_nature_cam *s, const char *k)
{
    const size_t used = strlen(s->text), add = strlen(k);
    if (utf8_chars(s->text) >= NC_RENAME_MAX_CHARS || used + add >= sizeof(s->text)) {
        return;
    }
    memcpy(s->text + used, k, add + 1);
    if (s->shift) {
        s->shift = false;
        refresh_keys(s);
    }
    refresh_text(s);
}

static void back_to_viewer(struct app_nature_cam *s)
{
    nc_set_mode(s, MODE_VIEWER);
    nc_viewer_show(s, s->viewer_index);
}

bool nc_rename_event(struct app_nature_cam *s, const esp_gsp_event_t *ev)
{
    for (int i = 0; i < NC_KEYS; ++i) {
        if (KEY_EVENT[i](ev)) {
            type_key(s, layout_keys(s)[i]);
            return true;
        }
    }
    if (gsp_camera_event_is_key_space(ev)) {
        if (s->text[0]) {
            type_key(s, " ");
        }
    } else if (gsp_camera_event_is_key_back(ev)) {
        size_t n = strlen(s->text);
        while (n > 0 && ((unsigned char)s->text[n - 1] & 0xC0) == 0x80) {
            --n;    /* continuation bytes of the last character */
        }
        if (n > 0) {
            --n;
        }
        s->text[n] = '\0';
        refresh_text(s);
    } else if (gsp_camera_event_is_key_shift(ev)) {
        s->shift = !s->shift;
        refresh_keys(s);
    } else if (gsp_camera_event_is_key_num(ev)) {
        s->layout = s->layout == KB_NUM ? KB_EN : KB_NUM;
        refresh_keys(s);
    } else if (gsp_camera_event_is_key_lang(ev)) {
        s->layout = s->layout == KB_BG ? KB_EN : KB_BG;
        refresh_keys(s);
    } else if (gsp_camera_event_is_key_cancel(ev)) {
        back_to_viewer(s);
    } else if (gsp_camera_event_is_key_done(ev)) {
        if (!s->hooks.photo_rename(s->hooks.ctx, s->viewer_index, s->text)) {
            nc_toast(s, "Rename failed");
        }
        back_to_viewer(s);
    } else {
        return false;
    }
    return true;
}

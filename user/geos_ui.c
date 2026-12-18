/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * hobbyOS GEOS-Inspired UI Toolkit:
 * - Built-in 24x21 1-bit icon library (classic GEOS dimensions)
 * - Declarative pull-down menu bar (DoMenu) with RecoverRectangle
 * - Shadowed GEOS dialog boxes (Alert, Confirm, Text Input)
 */

#include "geos.h"

/* =========================================================================
 * Built-in 24x21 (3 bytes x 21 rows = 63 bytes) 1-Bit GEOS Icons
 * 1-bit = black ink, 0-bit = white paper
 * ========================================================================= */
static const uint8_t s_icons[ICON_COUNT][GEOS_ICON_BYTES] = {
    /* ICON_FILE: Generic document with folded corner */
    {
        0x3F,0xFE,0x00, 0x20,0x03,0x00, 0x20,0x02,0x80, 0x20,0x02,0x40,
        0x20,0x03,0xE0, 0x20,0x00,0x20, 0x2F,0xFF,0x20, 0x20,0x00,0x20,
        0x2F,0xFF,0x20, 0x20,0x00,0x20, 0x2F,0xFC,0x20, 0x20,0x00,0x20,
        0x2F,0xFF,0x20, 0x20,0x00,0x20, 0x2F,0xF0,0x20, 0x20,0x00,0x20,
        0x20,0x00,0x20, 0x20,0x00,0x20, 0x20,0x00,0x20, 0x3F,0xFF,0xE0,
        0x00,0x00,0x00
    },
    /* ICON_FOLDER: Classic desktop folder tab */
    {
        0x00,0x00,0x00, 0x00,0x00,0x00, 0x3F,0xC0,0x00, 0x40,0x20,0x00,
        0x80,0x1F,0xFE, 0x80,0x00,0x01, 0xBF,0xFF,0xFD, 0x80,0x00,0x01,
        0x80,0x00,0x01, 0x80,0x00,0x01, 0x80,0x00,0x01, 0x80,0x00,0x01,
        0x80,0x00,0x01, 0x80,0x00,0x01, 0x80,0x00,0x01, 0x80,0x00,0x01,
        0x80,0x00,0x01, 0x7F,0xFF,0xFE, 0x3F,0xFF,0xFE, 0x00,0x00,0x00,
        0x00,0x00,0x00
    },
    /* ICON_APP: Executable application (.BIN / .EXE) with window + gears */
    {
        0x7F,0xFF,0xFE, 0x80,0x00,0x01, 0xBF,0xFF,0xFD, 0xA0,0x00,0x05,
        0xBF,0xFF,0xFD, 0x80,0x00,0x01, 0x80,0x3C,0x01, 0x80,0x66,0x01,
        0x81,0xC3,0x81, 0x81,0x99,0x81, 0x81,0x99,0x81, 0x81,0xC3,0x81,
        0x80,0x66,0x01, 0x80,0x3C,0x01, 0x80,0x00,0x01, 0x80,0x00,0x01,
        0x9F,0xFF,0xF9, 0x80,0x00,0x01, 0x7F,0xFF,0xFE, 0x3F,0xFF,0xFC,
        0x00,0x00,0x00
    },
    /* ICON_CPM: CP/M-80 .COM chip icon (8080/Z80 DIP) */
    {
        0x00,0x00,0x00, 0x00,0x00,0x00, 0x1F,0xFF,0xF8, 0x70,0x00,0x0E,
        0x10,0x00,0x08, 0x70,0x71,0xCE, 0x10,0x8A,0x28, 0x70,0x8A,0x2E,
        0x10,0x72,0x28, 0x70,0x8A,0x2E, 0x10,0x8A,0x28, 0x70,0x71,0xCE,
        0x10,0x00,0x08, 0x70,0x00,0x0E, 0x10,0x00,0x08, 0x70,0x00,0x0E,
        0x1F,0xFF,0xF8, 0x00,0x00,0x00, 0x00,0x00,0x00, 0x00,0x00,0x00,
        0x00,0x00,0x00
    },
    /* ICON_BASIC: GW-BASIC program (.BAS) */
    {
        0x7F,0xFF,0xFE, 0x80,0x00,0x01, 0x80,0x00,0x01, 0x8E,0x73,0x81,
        0x89,0x4A,0x01, 0x8E,0x7B,0x81, 0x89,0x48,0x41, 0x8E,0x4B,0x81,
        0x80,0x00,0x01, 0x9F,0xFF,0xF9, 0x80,0x00,0x01, 0x8F,0xC0,0x01,
        0x80,0x00,0x01, 0x8F,0xF8,0x01, 0x80,0x00,0x01, 0x8F,0x00,0x01,
        0x80,0x00,0x01, 0x80,0x00,0x01, 0x7F,0xFF,0xFE, 0x00,0x00,0x00,
        0x00,0x00,0x00
    },
    /* ICON_TEXT: Plain text document (.TXT / .MD / .SH) */
    {
        0x3F,0xFF,0x00, 0x20,0x01,0x80, 0x20,0x01,0x40, 0x20,0x01,0xE0,
        0x20,0x00,0x20, 0x2F,0xFF,0xA0, 0x20,0x00,0x20, 0x2F,0xFF,0xA0,
        0x20,0x00,0x20, 0x2F,0xFF,0xA0, 0x20,0x00,0x20, 0x2F,0xFE,0x20,
        0x20,0x00,0x20, 0x2F,0xFF,0xA0, 0x20,0x00,0x20, 0x2F,0xF0,0x20,
        0x20,0x00,0x20, 0x20,0x00,0x20, 0x3F,0xFF,0xE0, 0x1F,0xFF,0xF0,
        0x00,0x00,0x00
    },
    /* ICON_SOURCE: Source code (.C / .H / .ASM / .LOL) */
    {
        0x3F,0xFF,0x00, 0x20,0x01,0x80, 0x20,0x01,0xE0, 0x20,0x00,0x20,
        0x20,0x00,0x20, 0x20,0xC0,0x20, 0x21,0x80,0x20, 0x23,0x03,0x20,
        0x26,0x01,0xA0, 0x23,0x03,0x20, 0x21,0x86,0x20, 0x20,0xCC,0x20,
        0x20,0x18,0x20, 0x20,0x00,0x20, 0x2F,0xFF,0xA0, 0x20,0x00,0x20,
        0x2F,0xF0,0x20, 0x20,0x00,0x20, 0x3F,0xFF,0xE0, 0x00,0x00,0x00,
        0x00,0x00,0x00
    },
    /* ICON_VLIR: Indexed multi-page VLIR stack (.VLR / .GEO) */
    {
        0x0F,0xFF,0xFC, 0x08,0x00,0x04, 0x3F,0xFF,0xF4, 0x20,0x00,0x14,
        0xFF,0xFF,0xD4, 0x80,0x00,0x54, 0x9F,0xFF,0x54, 0x80,0x00,0x54,
        0x9F,0xFF,0x54, 0x80,0x00,0x54, 0x9F,0xFC,0x54, 0x80,0x00,0x54,
        0x9F,0xFF,0x54, 0x80,0x00,0x54, 0x9F,0xE0,0x54, 0x80,0x00,0x54,
        0x80,0x00,0x5C, 0x80,0x00,0x70, 0xFF,0xFF,0xC0, 0x00,0x00,0x00,
        0x00,0x00,0x00
    },
    /* ICON_MUSIC: Musical eighth notes (.IMF / .WAV) */
    {
        0x3F,0xFF,0xFC, 0x20,0x00,0x04, 0x20,0x00,0x04, 0x20,0x3F,0xE4,
        0x20,0x3F,0xE4, 0x20,0x20,0x24, 0x20,0x20,0x24, 0x20,0x20,0x24,
        0x20,0x20,0x24, 0x20,0x20,0x24, 0x20,0x20,0xE4, 0x20,0xE1,0xE4,
        0x21,0xE1,0xE4, 0x21,0xE0,0xC4, 0x20,0xC0,0x04, 0x20,0x00,0x04,
        0x20,0x00,0x04, 0x3F,0xFF,0xFC, 0x00,0x00,0x00, 0x00,0x00,0x00,
        0x00,0x00,0x00
    },
    /* ICON_PIC: Picture frame with mountain & sun (.CGA / .VGA / .PCX) */
    {
        0x7F,0xFF,0xFE, 0x80,0x00,0x01, 0xBF,0xFF,0xFD, 0xA0,0x00,0x05,
        0xA0,0x03,0x05, 0xA0,0x07,0x85, 0xA0,0x03,0x05, 0xA0,0x00,0x05,
        0xA0,0x60,0x05, 0xA0,0xF0,0x05, 0xA1,0xF8,0x65, 0xA3,0xFC,0xF5,
        0xA7,0xFF,0xFD, 0xAF,0xFF,0xFD, 0xBF,0xFF,0xFD, 0x80,0x00,0x01,
        0x7F,0xFF,0xFE, 0x00,0x00,0x00, 0x00,0x00,0x00, 0x00,0x00,0x00,
        0x00,0x00,0x00
    },
    /* ICON_DRIVE: Classic 3.5" / 5.25" diskette drive */
    {
        0x3F,0xFF,0xFC, 0x40,0x00,0x02, 0x47,0xFF,0xC2, 0x44,0x03,0x42,
        0x44,0x03,0x42, 0x44,0x03,0x42, 0x47,0xFF,0xC2, 0x40,0x00,0x02,
        0x40,0x00,0x02, 0x40,0x00,0x02, 0x4F,0xFF,0xF2, 0x48,0x00,0x12,
        0x4B,0xFF,0xD2, 0x48,0x00,0x12, 0x4B,0xFF,0xD2, 0x48,0x00,0x12,
        0x48,0x00,0x12, 0x4F,0xFF,0xF2, 0x3F,0xFF,0xFC, 0x00,0x00,0x00,
        0x00,0x00,0x00
    },
    /* ICON_TRASH: Classic GEOS wastebasket */
    {
        0x00,0x7E,0x00, 0x00,0x42,0x00, 0x1F,0xFF,0xF8, 0x20,0x00,0x04,
        0x1F,0xFF,0xF8, 0x08,0x00,0x10, 0x08,0x92,0x10, 0x08,0x92,0x10,
        0x08,0x92,0x10, 0x08,0x92,0x10, 0x08,0x92,0x10, 0x08,0x92,0x10,
        0x08,0x92,0x10, 0x08,0x92,0x10, 0x08,0x92,0x10, 0x08,0x92,0x10,
        0x08,0x00,0x10, 0x0F,0xFF,0xF0, 0x07,0xFF,0xE0, 0x00,0x00,0x00,
        0x00,0x00,0x00
    },
    /* ICON_DA: Desk Accessory (clock/tool badge) */
    {
        0x0F,0xFF,0xF0, 0x30,0x00,0x0C, 0x40,0x18,0x02, 0x40,0x18,0x02,
        0x80,0x18,0x01, 0x80,0x18,0x01, 0x80,0x18,0x01, 0x80,0x18,0x01,
        0x80,0x1F,0xE1, 0x80,0x1F,0xE1, 0x80,0x00,0x01, 0x80,0x00,0x01,
        0x80,0x00,0x01, 0x40,0x00,0x02, 0x40,0x00,0x02, 0x30,0x00,0x0C,
        0x0F,0xFF,0xF0, 0x00,0x00,0x00, 0x00,0x00,0x00, 0x00,0x00,0x00,
        0x00,0x00,0x00
    }
};

const uint8_t *geos_get_icon(uint8_t icon_id) {
    if (icon_id >= ICON_COUNT) icon_id = ICON_FILE;
    return s_icons[icon_id];
}

static int has_ext(const char *name, const char *ext) {
    const char *dot = 0;
    const char *p = name;
    while (*p) {
        if (*p == '.') dot = p + 1;
        p++;
    }
    if (!dot) return 0;
    return g_stricmp(dot, ext) == 0;
}

uint8_t geos_icon_for_file(const char *name, uint8_t attr) {
    if (attr & OS_ATTR_DIRECTORY) return ICON_FOLDER;
    if (has_ext(name, "BIN") || has_ext(name, "EXE")) return ICON_APP;
    if (has_ext(name, "COM")) return ICON_CPM;
    if (has_ext(name, "BAS")) return ICON_BASIC;
    if (has_ext(name, "VLR") || has_ext(name, "GEO")) return ICON_VLIR;
    if (has_ext(name, "DA")) return ICON_DA;
    if (has_ext(name, "TXT") || has_ext(name, "MD") || has_ext(name, "SH") || has_ext(name, "SCR"))
        return ICON_TEXT;
    if (has_ext(name, "C") || has_ext(name, "H") || has_ext(name, "ASM") ||
        has_ext(name, "INC") || has_ext(name, "LOL"))
        return ICON_SOURCE;
    if (has_ext(name, "IMF") || has_ext(name, "WAV")) return ICON_MUSIC;
    if (has_ext(name, "CGA") || has_ext(name, "VGA") || has_ext(name, "PCX")) return ICON_PIC;
    return ICON_FILE;
}

void geos_draw_icon(int16_t x, int16_t y, const uint8_t *bits,
                    const char *label, uint8_t selected) {
    int16_t tw = geos_text_width(label);
    int16_t lx = x + (GEOS_ICON_W - tw) / 2;

    geos_blit_bitmap(x, y, GEOS_ICON_W, GEOS_ICON_H, bits, selected ? BLIT_INV : BLIT_COPY);

    if (label && label[0]) {
        if (selected) {
            geos_rect_fill(lx - 2, y + GEOS_ICON_H + 2, tw + 4, GEOS_FONT_H, PAT_BLACK);
            geos_draw_text(lx, y + GEOS_ICON_H + 3, label, 1);
        } else {
            geos_rect_fill(lx - 2, y + GEOS_ICON_H + 2, tw + 4, GEOS_FONT_H, PAT_WHITE);
            geos_draw_text(lx, y + GEOS_ICON_H + 3, label, 0);
        }
    }
}

/* =========================================================================
 * Declarative Pull-Down Menu Bar (DoMenu)
 * ========================================================================= */
void geos_menu_layout(geos_menu_t *menus, uint8_t count) {
    int16_t x = 6;
    uint8_t i;
    for (i = 0; i < count; i++) {
        int16_t tw = geos_text_width(menus[i].title);
        menus[i].x = x;
        menus[i].w = tw + 14;
        x += menus[i].w + 2;
    }
}

void geos_menu_draw_bar(const geos_menu_t *menus, uint8_t count, int8_t active_idx) {
    uint8_t i;
    int16_t menu_end, y;

    if (count == 0) return;
    menu_end = menus[count - 1].x + menus[count - 1].w + 2;
    if (menu_end > GEOS_W - 1) menu_end = GEOS_W - 1;

    /* Compact framed GEOS menu bar (leaves title tabs / desktop strip untouched!) */
    geos_rect_fill(0, 0, menu_end, GEOS_MENU_BAR_H - 1, PAT_WHITE);
    geos_hline(0, GEOS_MENU_BAR_H - 1, menu_end + 1, 0);
    geos_vline(menu_end, 0, GEOS_MENU_BAR_H, 0);

    for (i = 0; i < count; i++) {
        if (i > 0) {
            int16_t dx = menus[i].x - 1;
            for (y = 2; y < GEOS_MENU_BAR_H - 2; y += 2) {
                geos_putpixel(dx, y, 0);
            }
        }
        if ((int8_t)i == active_idx) {
            geos_rect_fill(menus[i].x, 1, menus[i].w, GEOS_MENU_BAR_H - 2, PAT_BLACK);
            geos_draw_text(menus[i].x + 7, 3, menus[i].title, 1);
        } else {
            geos_draw_text(menus[i].x + 7, 3, menus[i].title, 0);
        }
    }
}

static void draw_dropdown(const geos_menu_t *m, int8_t hover_item,
                          int16_t *out_x, int16_t *out_y, int16_t *out_w, int16_t *out_h) {
    int16_t max_w = 72;
    int16_t h = 4;
    uint8_t i;
    int16_t mx = m->x;
    int16_t my = GEOS_MENU_BAR_H;
    int16_t cy;

    for (i = 0; i < m->count; i++) {
        if (m->items[i].label) {
            int16_t tw = geos_text_width(m->items[i].label) + 18;
            if (tw > max_w) max_w = tw;
            h += 12;
        } else {
            h += 5;
        }
    }
    if (mx + max_w + 4 >= GEOS_W) mx = GEOS_W - max_w - 5;

    *out_x = mx;
    *out_y = my;
    *out_w = max_w;
    *out_h = h;

    geos_rect_shadow(mx, my, max_w, h, PAT_WHITE);

    cy = my + 2;
    for (i = 0; i < m->count; i++) {
        if (!m->items[i].label) {
            geos_hline(mx + 3, cy + 2, max_w - 6, 0);
            cy += 5;
        } else {
            if ((int8_t)i == hover_item && m->items[i].enabled) {
                geos_rect_fill(mx + 2, cy, max_w - 4, 11, PAT_BLACK);
                geos_draw_text(mx + 8, cy + 2, m->items[i].label, 1);
            } else {
                geos_draw_text(mx + 8, cy + 2, m->items[i].label, 0);
            }
            cy += 12;
        }
    }
}

static int8_t hit_dropdown_item(const geos_menu_t *m, int16_t dx, int16_t dy,
                                int16_t dw, int16_t mx, int16_t my) {
    uint8_t i;
    int16_t cy = dy + 2;
    if (mx < dx || mx >= dx + dw) return -1;
    for (i = 0; i < m->count; i++) {
        if (!m->items[i].label) {
            cy += 5;
        } else {
            if (my >= cy && my < cy + 12) {
                return m->items[i].enabled ? (int8_t)i : -1;
            }
            cy += 12;
        }
    }
    return -1;
}

uint16_t geos_menu_track(const geos_menu_t *menus, uint8_t count, int8_t start_idx) {
    int8_t cur_menu = start_idx;
    int8_t prev_menu = -1;
    uint8_t wait_release = (g_input.buttons & 1) ? 1 : 0;
    int8_t hover = wait_release ? -1 : 0;
    int16_t dx = 0, dy = 0, dw = 0, dh = 0;
    int16_t last_mx = g_input.x, last_my = g_input.y;
    uint16_t result = 0;
    uint8_t redraw = 1;

    if (cur_menu < 0 || cur_menu >= (int8_t)count) cur_menu = 0;

    /* Capture clean screen before opening dropdown */
    geos_bg_capture_all();

    while (1) {
        uint16_t key = 0;
        uint8_t click = 0, rclick = 0;

        if (redraw) {
            if (prev_menu != cur_menu) {
                if (dw > 0 && dh > 0) {
                    geos_recover_rect(dx, dy, dw + 4, dh + 4);
                }
                geos_menu_draw_bar(menus, count, cur_menu);
                prev_menu = cur_menu;
            }
            draw_dropdown(&menus[cur_menu], hover, &dx, &dy, &dw, &dh);
            geos_flush();
            redraw = 0;
        }

        geos_input_poll(&key, &click, &rclick);

        if (wait_release) {
            if (!(g_input.buttons & 1)) {
                wait_release = 0;
                /* If released directly on an item, select it (classic GEOS drag-select!) */
                {
                    int8_t h = hit_dropdown_item(&menus[cur_menu], dx, dy, dw, g_input.x, g_input.y);
                    if (h >= 0) {
                        result = menus[cur_menu].items[h].cmd_id;
                        break;
                    }
                }
            }
        }

        /* Only update menu/item highlight from mouse when mouse actually moved */
        if ((g_input.has_hw_mouse || g_input.emu_mouse) && (g_input.x != last_mx || g_input.y != last_my)) {
            last_mx = g_input.x;
            last_my = g_input.y;
            if (g_input.y < GEOS_MENU_BAR_H) {
                uint8_t i;
                for (i = 0; i < count; i++) {
                    if (g_input.x >= menus[i].x && g_input.x < menus[i].x + menus[i].w) {
                        if ((int8_t)i != cur_menu) {
                            cur_menu = (int8_t)i;
                            hover = -1;
                            redraw = 1;
                        }
                        break;
                    }
                }
            } else {
                int8_t h = hit_dropdown_item(&menus[cur_menu], dx, dy, dw, g_input.x, g_input.y);
                if (h != hover) {
                    hover = h;
                    redraw = 1;
                }
            }
        }

        if (click) {
            int8_t h = hit_dropdown_item(&menus[cur_menu], dx, dy, dw, g_input.x, g_input.y);
            if (h >= 0) {
                result = menus[cur_menu].items[h].cmd_id;
                break;
            } else if (g_input.y >= GEOS_MENU_BAR_H) {
                /* Clicked outside menu -> dismiss */
                result = 0;
                break;
            }
        }

        if (rclick) {
            result = 0;
            break;
        }

        if (key == KEY_ESC || key == KEY_F10) {
            result = 0;
            break;
        } else if (key == KEY_LEFT) {
            cur_menu = (cur_menu > 0) ? (int8_t)(cur_menu - 1) : (int8_t)(count - 1);
            hover = 0;
            redraw = 1;
        } else if (key == KEY_RIGHT) {
            cur_menu = (cur_menu + 1 < (int8_t)count) ? (int8_t)(cur_menu + 1) : 0;
            hover = 0;
            redraw = 1;
        } else if (key == KEY_DOWN) {
            uint8_t tries = 0;
            do {
                hover = (hover + 1 < (int8_t)menus[cur_menu].count) ? (int8_t)(hover + 1) : 0;
                tries++;
            } while ((!menus[cur_menu].items[hover].label || !menus[cur_menu].items[hover].enabled) &&
                     tries < menus[cur_menu].count);
            redraw = 1;
        } else if (key == KEY_UP) {
            uint8_t tries = 0;
            do {
                hover = (hover > 0) ? (int8_t)(hover - 1) : (int8_t)(menus[cur_menu].count - 1);
                tries++;
            } while ((!menus[cur_menu].items[hover].label || !menus[cur_menu].items[hover].enabled) &&
                     tries < menus[cur_menu].count);
            redraw = 1;
        } else if (key == KEY_ENTER) {
            if (hover >= 0 && hover < (int8_t)menus[cur_menu].count &&
                menus[cur_menu].items[hover].label && menus[cur_menu].items[hover].enabled) {
                result = menus[cur_menu].items[hover].cmd_id;
                break;
            }
        }
    }

    /* Instant RecoverRectangle dismissal */
    geos_recover_rect(0, 0, GEOS_W, GEOS_H);
    geos_menu_draw_bar(menus, count, -1);
    geos_flush();
    return result;
}

/* =========================================================================
 * Classic GEOS Dialog Boxes (DoDlgBox)
 * ========================================================================= */
void geos_draw_button(int16_t x, int16_t y, int16_t w, int16_t h,
                      const char *label, uint8_t focused) {
    int16_t tw = geos_text_width(label);
    int16_t tx = x + (w - tw) / 2;
    int16_t ty = y + (h - 8) / 2;

    geos_rect_fill(x, y, w, h, focused ? PAT_BLACK : PAT_WHITE);
    geos_rect_frame(x, y, w, h, 0);
    if (focused) {
        geos_rect_frame(x + 2, y + 2, w - 4, h - 4, 1);
    }
    geos_draw_text(tx, ty, label, focused ? 1 : 0);
}

static int pt_in_rect(int16_t px, int16_t py, int16_t x, int16_t y, int16_t w, int16_t h) {
    return (px >= x && px < x + w && py >= y && py < y + h);
}

static void draw_dlg_frame(int16_t x, int16_t y, int16_t w, int16_t h, const char *title) {
    geos_rect_shadow(x, y, w, h, PAT_WHITE);
    geos_rect_frame(x + 2, y + 2, w - 4, h - 4, 0);
    if (title && title[0]) {
        geos_rect_fill(x + 3, y + 3, w - 6, 12, PAT_BLACK);
        geos_draw_text_clip(x + 8, y + 5, w - 16, title, 1);
    }
}

void geos_dlg_alert(const char *title, const char *line1, const char *line2) {
    int16_t w = 310, h = 76;
    int16_t x = (GEOS_W - w) / 2;
    int16_t y = (GEOS_H - h) / 2;
    int16_t bx = x + (w - 60) / 2;
    int16_t by = y + h - 22;

    geos_bg_save_rect(x, y, w + 4, h + 4);
    draw_dlg_frame(x, y, w, h, title);
    if (line1) geos_draw_text_clip(x + 12, y + 22, w - 24, line1, 0);
    if (line2) geos_draw_text_clip(x + 12, y + 34, w - 24, line2, 0);
    geos_draw_button(bx, by, 60, 15, "OK", 1);
    geos_flush();

    while (1) {
        uint16_t key = 0;
        uint8_t click = 0;
        geos_input_poll(&key, &click, 0);
        if (key == KEY_ENTER || key == KEY_ESC || key == ' ') break;
        if (click && pt_in_rect(g_input.x, g_input.y, bx, by, 60, 15)) break;
    }

    geos_recover_rect(x, y, w + 4, h + 4);
    geos_flush();
}

int geos_dlg_confirm(const char *title, const char *line1, const char *line2) {
    int16_t w = 320, h = 78;
    int16_t x = (GEOS_W - w) / 2;
    int16_t y = (GEOS_H - h) / 2;
    int16_t ok_x = x + 68, ca_x = x + w - 128, by = y + h - 22;
    int choice = 1;
    uint8_t redraw = 1;

    geos_bg_save_rect(x, y, w + 4, h + 4);
    draw_dlg_frame(x, y, w, h, title);
    if (line1) geos_draw_text_clip(x + 12, y + 22, w - 24, line1, 0);
    if (line2) geos_draw_text_clip(x + 12, y + 34, w - 24, line2, 0);

    while (1) {
        uint16_t key = 0;
        uint8_t click = 0;

        if (redraw) {
            geos_draw_button(ok_x, by, 60, 15, "OK", choice == 1);
            geos_draw_button(ca_x, by, 64, 15, "Cancel", choice == 0);
            geos_flush();
            redraw = 0;
        }

        geos_input_poll(&key, &click, 0);
        if (key == KEY_ESC || key == 'n' || key == 'N') { choice = 0; break; }
        if (key == 'y' || key == 'Y') { choice = 1; break; }
        if (key == KEY_ENTER) break;
        if (key == KEY_TAB || key == KEY_LEFT || key == KEY_RIGHT) {
            choice = !choice;
            redraw = 1;
        }
        if (click) {
            if (pt_in_rect(g_input.x, g_input.y, ok_x, by, 60, 15)) { choice = 1; break; }
            if (pt_in_rect(g_input.x, g_input.y, ca_x, by, 64, 15)) { choice = 0; break; }
        }
    }

    geos_recover_rect(x, y, w + 4, h + 4);
    geos_flush();
    return choice;
}

static uint16_t input_hit_char(const char *buf, uint16_t len, int16_t rel_x) {
    int16_t acc = 0;
    uint16_t i;
    if (rel_x <= 0) return 0;
    for (i = 0; i < len; i++) {
        int16_t cw = geos_char_width(buf[i]);
        if (rel_x < acc + (cw >> 1)) return i;
        acc += cw;
    }
    return len;
}

static void input_delete_range(char *buf, uint16_t *len, uint16_t *cur, uint16_t *anchor) {
    uint16_t s0 = (*cur < *anchor) ? *cur : *anchor;
    uint16_t s1 = (*cur > *anchor) ? *cur : *anchor;
    uint16_t diff = s1 - s0;
    uint16_t i;
    if (diff == 0) return;
    for (i = s0; i + diff <= *len; i++) {
        buf[i] = buf[i + diff];
    }
    *len -= diff;
    *cur = s0;
    *anchor = s0;
}

int geos_dlg_input(const char *title, const char *prompt, char *buf, uint16_t max_len) {
    int16_t w = 340, h = 84;
    int16_t x = (GEOS_W - w) / 2;
    int16_t y = (GEOS_H - h) / 2;
    int16_t ix = x + 12, iy = y + 36, iw = w - 24, ih = 15;
    int16_t ok_x = x + 76, ca_x = x + w - 140, by = y + h - 22;
    uint16_t len = g_strlen(buf);
    uint16_t cur = len;
    uint16_t anchor = len;
    int result = 0;
    uint8_t redraw = 1;

    geos_bg_save_rect(x, y, w + 4, h + 4);
    draw_dlg_frame(x, y, w, h, title);
    if (prompt) geos_draw_text_clip(x + 12, y + 21, w - 24, prompt, 0);
    geos_draw_button(ok_x, by, 60, 15, "OK", 1);
    geos_draw_button(ca_x, by, 64, 15, "Cancel", 0);

    while (1) {
        uint16_t key = 0;
        uint8_t click = 0;
        uint8_t shift;

        if (redraw) {
            int16_t px = ix + 4;
            int16_t cx_px = 0;
            uint16_t s0 = (cur < anchor) ? cur : anchor;
            uint16_t s1 = (cur > anchor) ? cur : anchor;
            uint16_t i;

            geos_rect_fill(ix, iy, iw, ih, PAT_WHITE);
            geos_rect_frame(ix, iy, iw, ih, 0);

            for (i = 0; i < len; i++) {
                char ch_str[2];
                int16_t cw = geos_char_width(buf[i]);
                if (i == cur) cx_px = px - (ix + 4);
                if (px + cw > ix + iw - 4) break;
                ch_str[0] = buf[i];
                ch_str[1] = '\0';
                if (i >= s0 && i < s1) {
                    geos_rect_fill(px, iy + 2, cw, ih - 4, PAT_BLACK);
                    geos_draw_text(px, iy + 4, ch_str, 1);
                } else {
                    geos_draw_text(px, iy + 4, ch_str, 0);
                }
                px += cw;
            }
            if (cur == len) cx_px = px - (ix + 4);
            if (s0 == s1 && cx_px + 6 < iw) {
                geos_vline(ix + 4 + cx_px, iy + 3, 9, 0);
            }
            geos_flush();
            redraw = 0;
        }

        geos_input_poll(&key, &click, 0);
        shift = (os_keyb_state(0x2A) || os_keyb_state(0x36)) ? 1 : 0;

        if (key == KEY_ESC) { result = 0; break; }
        if (key == KEY_ENTER) { result = 1; break; }
        if (key == KEY_CTRL_A) {
            anchor = 0; cur = len; redraw = 1;
        } else if (key == KEY_CTRL_C || key == KEY_CTRL_X) {
            uint16_t s0 = (cur < anchor) ? cur : anchor;
            uint16_t s1 = (cur > anchor) ? cur : anchor;
            if (s0 == s1) { s0 = 0; s1 = len; }
            if (s1 > s0) {
                geos_scrap_write_text(buf + s0, (uint16_t)(s1 - s0));
                if (key == KEY_CTRL_X) {
                    anchor = s0; cur = s1;
                    input_delete_range(buf, &len, &cur, &anchor);
                    redraw = 1;
                }
            }
        } else if (key == KEY_CTRL_V) {
            char tmp[128];
            int rd = geos_scrap_read_text(tmp, sizeof(tmp));
            if (rd > 0) {
                int j;
                if (cur != anchor) input_delete_range(buf, &len, &cur, &anchor);
                for (j = 0; j < rd && len + 1 < max_len; j++) {
                    char ch = tmp[j];
                    if (ch == '\r' || ch == '\n') break;
                    if (ch >= 32 && ch <= 126) {
                        uint16_t k;
                        for (k = len + 1; k > cur; k--) buf[k] = buf[k - 1];
                        buf[cur++] = ch;
                        len++;
                    }
                }
                anchor = cur;
                redraw = 1;
            }
        } else if (key == KEY_LEFT) {
            if (cur > 0) cur--;
            if (!shift) anchor = cur;
            redraw = 1;
        } else if (key == KEY_RIGHT) {
            if (cur < len) cur++;
            if (!shift) anchor = cur;
            redraw = 1;
        } else if (key == KEY_HOME) {
            cur = 0;
            if (!shift) anchor = cur;
            redraw = 1;
        } else if (key == KEY_END) {
            cur = len;
            if (!shift) anchor = cur;
            redraw = 1;
        } else if (key == KEY_BACKSPACE) {
            if (cur != anchor) {
                input_delete_range(buf, &len, &cur, &anchor);
                redraw = 1;
            } else if (cur > 0) {
                uint16_t i;
                for (i = cur - 1; i < len; i++) buf[i] = buf[i + 1];
                cur--;
                len--;
                anchor = cur;
                redraw = 1;
            }
        } else if (key == KEY_DEL) {
            if (cur != anchor) {
                input_delete_range(buf, &len, &cur, &anchor);
                redraw = 1;
            } else if (cur < len) {
                uint16_t i;
                for (i = cur; i < len; i++) buf[i] = buf[i + 1];
                len--;
                redraw = 1;
            }
        } else if (key >= 32 && key <= 126) {
            if (cur != anchor) input_delete_range(buf, &len, &cur, &anchor);
            if (len + 1 < max_len) {
                uint16_t i;
                for (i = len + 1; i > cur; i--) buf[i] = buf[i - 1];
                buf[cur++] = (char)key;
                len++;
                anchor = cur;
                redraw = 1;
            }
        }

        if (click) {
            if (pt_in_rect(g_input.x, g_input.y, ok_x, by, 60, 15)) { result = 1; break; }
            if (pt_in_rect(g_input.x, g_input.y, ca_x, by, 64, 15)) { result = 0; break; }
            if (pt_in_rect(g_input.x, g_input.y, ix, iy, iw, ih)) {
                cur = input_hit_char(buf, len, g_input.x - (ix + 4));
                anchor = cur;
                redraw = 1;
                /* Support click-and-drag text selection */
                while ((g_input.has_hw_mouse || g_input.emu_mouse) && (g_input.buttons & 1)) {
                    uint16_t ncur;
                    geos_input_poll(0, 0, 0);
                    ncur = input_hit_char(buf, len, g_input.x - (ix + 4));
                    if (ncur != cur) {
                        uint16_t s0, s1, i;
                        int16_t px = ix + 4;
                        cur = ncur;
                        s0 = (cur < anchor) ? cur : anchor;
                        s1 = (cur > anchor) ? cur : anchor;
                        geos_rect_fill(ix + 1, iy + 1, iw - 2, ih - 2, PAT_WHITE);
                        for (i = 0; i < len; i++) {
                            char ch_str[2];
                            int16_t cw = geos_char_width(buf[i]);
                            if (px + cw > ix + iw - 4) break;
                            ch_str[0] = buf[i]; ch_str[1] = '\0';
                            if (i >= s0 && i < s1) {
                                geos_rect_fill(px, iy + 2, cw, ih - 4, PAT_BLACK);
                                geos_draw_text(px, iy + 4, ch_str, 1);
                            } else {
                                geos_draw_text(px, iy + 4, ch_str, 0);
                            }
                            px += cw;
                        }
                        geos_flush();
                    }
                }
            }
        }
    }

    geos_recover_rect(x, y, w + 4, h + 4);
    geos_flush();
    return result;
}

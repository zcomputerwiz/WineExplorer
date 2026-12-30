/*
 * WineExplorer Desktop Environment - Theme Engine
 *
 * Implements complete theme loading and rendering compatible with Windows XP/2003
 * and earlier themes (.theme, .msstyles, system colors, wallpapers, desktop icons, sounds).
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#ifndef __WINE_EXPLORER_THEME_ENGINE_H
#define __WINE_EXPLORER_THEME_ENGINE_H

#include <windows.h>
#include <uxtheme.h>
#include <vsstyle.h>
#include <vssym32.h>

#define THEME_STARTMENU_CLASSIC   0  /* Authentic Server 2003 / 2000 cascading single-column */
#define THEME_STARTMENU_TWOCOLUMN 1  /* Windows XP / 2003 two-column style */
#define THEME_STARTMENU_MODERN    2  /* Open-Shell inspired modern style with search */

#define WALLPAPER_STYLE_CENTER   0
#define WALLPAPER_STYLE_TILE     1
#define WALLPAPER_STYLE_STRETCH  2
#define WALLPAPER_STYLE_FIT      6
#define WALLPAPER_STYLE_FILL    10

#define NUM_SYS_COLORS 31

typedef struct _THEME_SOUNDS
{
    WCHAR logon[MAX_PATH];
    WCHAR logoff[MAX_PATH];
    WCHAR startup[MAX_PATH];
    WCHAR shutdown[MAX_PATH];
    WCHAR recycle[MAX_PATH];
    WCHAR navigate[MAX_PATH];
    WCHAR asterisk[MAX_PATH];
    WCHAR exclamation[MAX_PATH];
    WCHAR critical_stop[MAX_PATH];
} THEME_SOUNDS;

typedef struct _THEME_CONFIG
{
    WCHAR display_name[128];
    WCHAR theme_path[MAX_PATH];

    /* [VisualStyles] */
    BOOL  has_visual_styles;
    WCHAR msstyles_path[MAX_PATH];
    WCHAR color_style[64];
    WCHAR size_name[64];

    /* [Control Panel\Desktop] */
    WCHAR wallpaper_path[MAX_PATH];
    BOOL  tile_wallpaper;
    int   wallpaper_style;

    /* [Control Panel\Colors] */
    BOOL     has_custom_colors;
    int      color_indices[NUM_SYS_COLORS];
    COLORREF color_values[NUM_SYS_COLORS];
    int      num_colors;

    /* Sounds */
    THEME_SOUNDS sounds;

    /* Desktop Icons */

    /* Start Menu & Taskbar Style */
    int start_menu_style;

    /* Runtime Theme handles */
    HTHEME ht_taskbar;
    HTHEME ht_taskband;
    HTHEME ht_startbutton;
    HTHEME ht_tray;
    HTHEME ht_clock;
} THEME_CONFIG;

/* Theme Engine API */
void theme_init(HWND hwnd_main);
void theme_reload(void);
void theme_cleanup(void);

BOOL theme_load_file(const WCHAR *path, THEME_CONFIG *out_config);
BOOL theme_apply(THEME_CONFIG *config);
/* Copy current settings; callers never receive writable DLL state. */
void theme_get_current(THEME_CONFIG *config);
void theme_set_start_menu_style(int style);
void theme_refresh_wallpaper(void);
BOOL theme_apply_file(const WCHAR *path);
BOOL theme_follow_high_contrast(void); /* after a program switched high contrast; FALSE when nothing was to do */
void theme_drop_desktop_effects(void);    /* they cannot be shown here: off until the next logon or choice of a theme */
BOOL theme_get_desktop_effects(BOOL *on); /* FALSE when the theme in use has none; *on is the user's choice */
void theme_set_desktop_effects(BOOL on);
BOOL theme_resolve_path(const WCHAR *in_path, WCHAR *out_path, DWORD out_len);

BOOL theme_is_visual_styles_active(void);

/* What the taskbar measures with the present style, in pixels at 96 DPI; the shell scales it (shell_dpi.h) */
typedef struct
{
    int first_row;              /* height of the first row of the taskbar */
    int row_pitch;              /* every further row */
    int sizing_border;          /* above the rows of an unlocked taskbar */
    int start_left;             /* the Start button in the first row: not scaled, the edge of the screen */
    int start_top, start_less;  /* from the upper edge of the row; how much lower than the row the button is */
    int start_gap;              /* between the Start button and the first band */
    int plate_top, plate_height;                /* the button of a program in its row */
    int button_width, button_min_width;         /* with the gap behind it */
    int button_gap;
    int button_icon;            /* the picture of a program */
    int button_margin;          /* in front of the picture, between picture and text, behind the text */
    BOOL active_bold, active_shift;             /* the text of the active program; picture and text a pixel down and to the right */
    int gripper;                /* of a toolbar on an unlocked taskbar, with the room around it */
    int band_gap;               /* between two toolbars */
    int band_end;               /* behind the last button of a toolbar */
    int band_margin;            /* above and below the buttons of a toolbar in the first row */
} THEME_TASKBAR_SIZES;
const THEME_TASKBAR_SIZES *theme_taskbar_sizes(void);   /* the present style's, up to date after theme_reload() */
/* a measure given for 96 DPI at the DPI the program is shown at */
static inline int theme_scale(int px) { return MulDiv(px, GetDpiForSystem(), USER_DEFAULT_SCREEN_DPI); }
HTHEME theme_open(HWND hwnd, const WCHAR *classes); /* NULL when Windows Classic */
BOOL theme_is_high_contrast(void);
BOOL theme_readable(COLORREF text, COLORREF back);
COLORREF theme_link_color(COLORREF back);   /* the system's colour for links if it can be read on this one, else another that can */
void theme_play_sound(const WCHAR *event_name);

/* Drawing helpers */
void theme_draw_classic_bevel(HDC hdc, const RECT *rc, UINT edge, UINT flags);
void theme_draw_sunken_well(HDC hdc, const RECT *rc);
void theme_draw_raised_button(HDC hdc, const RECT *rc, BOOL pressed, BOOL focused);

#endif /* __WINE_EXPLORER_THEME_ENGINE_H */

/*
 * WineExplorer Desktop Environment - Control Panel by category ("Pick a category")
 *
 * Windows XP's category view: the home page, a page for each category, and what the task pane shows beside them.  The
 * pages are a window in the place of the folder's view, as Search Results are.  How they look and behave, and what is
 * gray and why: docs/CONTROL_PANEL.md, "Category View".
 *
 * Copyright 2026 WineExplorer contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, see <https://www.gnu.org/licenses/>.
 */

#define COBJMACROS

#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <commctrl.h>
#include <uxtheme.h>
#include <vsstyle.h>

#include "wextheme.h"
#include "wexshellpolicy.h"
#include "browser.h"
#include "module.h"

int WINAPI Shell_GetCachedImageIndexW(const WCHAR *path, int index, UINT flags);   /* in no header of Wine */

/* ---- the look: every value that an XP machine can still correct ---- */

#define HEADING_POINTS   16     /* "Pick a category", the name of a category on its page */
#define SECTION_POINTS   12     /* "Pick a task..." */
#define CATEGORY_POINTS  10     /* the names on the home page, bold */
#define LINK_POINTS       8     /* tasks and applets, bold */
#define PAGE_MARGIN      20     /* pixels at 96 DPI, as all below */
#define HEADING_GAP      24     /* under a heading */
#define CATEGORY_PICTURE 48
#define CATEGORY_GAP     22     /* between two categories, one under the other */
#define APPLET_PICTURE   32
#define ROW_GAP          10
#define PICTURE_GAP      10     /* between a picture and its name */
#define COLUMN_MIN      175     /* narrower than two of these: one column */
#define COLUMN_MAX      340
/* The page has the colour at the foot of the visual style's task pane (Luna: its blue), with white text, when white can be
 * read on it: this contrast (1 to 21). Else the system's window, text and link colours. */
#define WHITE_CONTRAST  3.0

#define PAGE_CLASS L"ControlPanelCategories"
#define WM_PAGE_READ (WM_APP + 1)   /* the folder's view has read its items: take them over */

enum { HOME, APPEARANCE, NETWORK, PROGRAMS, SOUNDS, PERFORMANCE, PRINTERS, ACCOUNTS, REGIONAL, ACCESSIBILITY, OTHER, PAGE_COUNT };

enum link_kind
{
    LINK_GRAY,       /* Windows XP's words, nothing of ours behind them */
    LINK_PROGRAM,    /* file, parameters */
    LINK_FILE_TYPES, /* the same, a page of Folder Options */
    LINK_FOLDER,     /* number: the CSIDL of a folder, shown in this window */
    LINK_PAGE,       /* number: one of the pages */
    LINK_TASKBAR,    /* the properties of the taskbar, which the shell shows */
    LINK_CLASSIC,    /* Switch to Classic View */
    LINK_CATEGORIES, /* Switch to Category View */
};

struct cp_link
{
    const WCHAR *text;
    enum link_kind kind;
    const WCHAR *file, *parameters;
    int number;
};

#define GRAY( text )                 { L##text, LINK_GRAY }
#define APPLET( text, parameters )   { L##text, LINK_PROGRAM, L"control.exe", L##parameters }
#define PROGRAM( text, file, param ) { L##text, LINK_PROGRAM, L##file, L##param }
#define FOLDER( text, csidl )        { L##text, LINK_FOLDER, NULL, NULL, csidl }
#define GO( text, page )             { L##text, LINK_PAGE, NULL, NULL, page }

/* the names are Windows XP's. picture: the applet whose icon stands for the category */
static const struct category
{
    const WCHAR *name, *picture;
    const WCHAR *applet;          /* no page: this opens at once */
    struct cp_link tasks[6], see_also[7];
} categories[PAGE_COUNT] =
{
    [HOME] = { L"Control Panel" },
    [APPEARANCE] =
    {
        L"Appearance and Themes", L"desk.cpl", NULL,
        {
            APPLET( "Change the computer's theme", "desk.cpl desk,@Themes" ),
            APPLET( "Change the desktop background", "desk.cpl desk,@Desktop" ),
            GRAY( "Choose a screen saver" ),
            APPLET( "Change the screen resolution", "desk.cpl desk,@Settings" ),
        },
        {
            FOLDER( "Fonts", CSIDL_FONTS ),
            APPLET( "Mouse Pointers", "main.cpl,@0,1" ),
            APPLET( "High Contrast", "access.cpl,,3" ),
            APPLET( "User Account Picture", "nusrmgr.cpl" ),
        },
    },
    [NETWORK] =
    {
        L"Network and Internet Connections", L"netshell.dll", NULL,
        {
            GRAY( "Set up or change your Internet connection" ),
            GRAY( "Create a connection to the network at your workplace" ),
            GRAY( "Set up or change your home or small office network" ),
            GRAY( "Set up a wireless network for a home or small office" ),
            GRAY( "Change Windows Firewall settings" ),
        },
        {
            FOLDER( "My Network Places", CSIDL_NETWORK ),
            GO( "Printers and Other Hardware", PRINTERS ),
            GRAY( "Remote Desktop" ),
            GRAY( "Phone and Modem Options" ),
        },
    },
    [PROGRAMS] = { L"Add or Remove Programs", L"appwiz.cpl", L"appwiz.cpl" },
    [SOUNDS] =
    {
        L"Sounds, Speech, and Audio Devices", L"mmsys.cpl", NULL,
        {
            APPLET( "Adjust the system volume", "mmsys.cpl" ),
            APPLET( "Change the sound scheme", "mmsys.cpl,,1" ),
            APPLET( "Change the speaker settings", "mmsys.cpl" ),
        },
        {
            APPLET( "Accessibility Sound Options", "access.cpl,,2" ),
            PROGRAM( "Advanced Volume Controls", "sndvol32.exe", "" ),
        },
    },
    [PERFORMANCE] =
    {
        L"Performance and Maintenance", L"sysdm.cpl", NULL,
        {
            APPLET( "See basic information about your computer", "sysdm.cpl" ),
            APPLET( "Adjust visual effects", "sysdm.cpl,,3" ),
            GRAY( "Free up space on your hard disk" ),
            GRAY( "Back up your data" ),
            GRAY( "Rearrange items on your hard disk to make programs run faster" ),
        },
        {
            { L"File Types", LINK_FILE_TYPES, L"rundll32.exe", L"shell32.dll,Options_RunDLL 7" },
            GRAY( "System Restore" ),
        },
    },
    [PRINTERS] =
    {
        L"Printers and Other Hardware", L"", NULL,
        {
            FOLDER( "View installed printers or fax printers", CSIDL_PRINTERS ),
            PROGRAM( "Add a printer", "rundll32.exe", "printui.dll,PrintUIEntry /il" ),
        },
        {
            GRAY( "Add Hardware" ),
            APPLET( "Display", "desk.cpl" ),
            GO( "Sounds, Speech, and Audio Devices", SOUNDS ),
            APPLET( "Power Options", "powercfg.cpl" ),
            APPLET( "System", "sysdm.cpl" ),
        },
    },
    [ACCOUNTS] = { L"User Accounts", L"nusrmgr.cpl", L"nusrmgr.cpl" },
    [REGIONAL] =
    {
        L"Date, Time, Language, and Regional Options", L"timedate.cpl", NULL,
        {
            APPLET( "Change the date and time", "timedate.cpl" ),
            APPLET( "Change the format of numbers, dates, and times", "intl.cpl" ),
            APPLET( "Add other languages", "intl.cpl,,1" ),
        },
        { GRAY( "Scheduled Tasks" ) },
    },
    [ACCESSIBILITY] =
    {
        L"Accessibility Options", L"access.cpl", NULL,
        {
            APPLET( "Adjust the contrast for text and colors on your screen", "access.cpl,,3" ),
            APPLET( "Configure Windows to work for your vision, hearing, and mobility needs", "access.cpl" ),
        },
        { GRAY( "Magnifier" ), GRAY( "On-Screen Keyboard" ) },
    },
    [OTHER] = { L"Other Control Panel Options" },
};

/* the home page: down the first column, then the second */
static const int home_columns[2][5] =
{
    { APPEARANCE, NETWORK, PROGRAMS, SOUNDS, PERFORMANCE },
    { PRINTERS, ACCOUNTS, REGIONAL, ACCESSIBILITY, HOME /* none */ },
};

/* The applets that a category has, by their file in the system's directory: names are translated. name: XP's, for
 * those that Wine calls otherwise (docs/OPEN_STEPS.md, OS-24). */
static const struct { const WCHAR *file; int page; const WCHAR *name; } applets[] =
{
    { L"access.cpl",   ACCESSIBILITY },
    { L"appwiz.cpl",   PROGRAMS, L"Add or Remove Programs" },
    { L"desk.cpl",     APPEARANCE, L"Display" },
    { L"inetcpl.cpl",  NETWORK, L"Internet Options" },
    { L"intl.cpl",     REGIONAL, L"Regional and Language Options" },
    { L"joy.cpl",      PRINTERS },
    { L"main.cpl",     PRINTERS },      /* Mouse and Keyboard */
    { L"mmsys.cpl",    SOUNDS },
    { L"ncpa.cpl",     NETWORK },
    { L"nusrmgr.cpl",  ACCOUNTS },
    { L"powercfg.cpl", PERFORMANCE },
    { L"sysdm.cpl",    PERFORMANCE },
    { L"timedate.cpl", REGIONAL },
    { L"wuaucpl.cpl",  PERFORMANCE },
};

struct applet
{
    WCHAR name[MAX_PATH], file[MAX_PATH];   /* file: of those that a category knows */
    int page, image;                 /* image: index in the system's image lists */
    ITEMIDLIST *pidl;                /* NULL: link opens it */
    const struct cp_link *link;
    struct applet *next;
};

/* what a page shows, laid out for the window's width */
struct item
{
    enum { ITEM_HEADING, ITEM_SECTION, ITEM_CATEGORY, ITEM_TASK, ITEM_APPLET } kind;
    const WCHAR *text;
    int image, picture;              /* the picture's index (-1: none) and size */
    const struct cp_link *link;
    const struct applet *applet;
    int page;
    BOOL gray;
    RECT icon, label;
};

#define MAX_ITEMS 80
#define MAX_HISTORY 32

struct categories
{
    explorer_info *info;
    HWND page_window;
    BOOL shown;                      /* the window shows the Control Panel by category */
    BOOL returning;                  /* Back or Forward leads into the folder: its page stays */
    BOOL reading, dead;              /* read_applets is at work; the window went meanwhile, and read_applets frees this */
    int history[MAX_HISTORY], position, last;
    struct applet *applets;
    struct item items[MAX_ITEMS];
    int count, height, scroll, hot, focus;
    BOOL tracking, focus_visible;
    COLORREF back, text, link, gray;
};

static const struct cp_link to_classic = { L"Switch to Classic View", LINK_CLASSIC };
static const struct cp_link to_categories = { L"Switch to Category View", LINK_CATEGORIES };
static const struct cp_link windows_update = PROGRAM( "Windows Update", "wupdmgr.exe", "" );
static const struct cp_link help = GRAY( "Help and Support" );
static const struct cp_link other_options = GO( "Other Control Panel Options", OTHER );
static const struct cp_link printers_folder = FOLDER( "Printers and Faxes", CSIDL_PRINTERS );
static const struct cp_link taskbar_properties = { L"Taskbar and Start Menu", LINK_TASKBAR };
static const struct cp_link folder_options = PROGRAM( "Folder Options", "rundll32.exe", "shell32.dll,Options_RunDLL 0" );
static const struct cp_link common_tools = FOLDER( "Administrative Tools", CSIDL_COMMON_ADMINTOOLS );
static const struct cp_link user_tools = FOLDER( "Administrative Tools", CSIDL_ADMINTOOLS );

/* ---- which view ---- */

static const WCHAR choice_key[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\ControlPanel";

/* the policy ForceClassicControlPanel, the machine's before the user's: 1 classic, 0 categories, -1 not set */
static int policy_choice(void)
{
    const HKEY roots[2] = { HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER };
    DWORD value, size, i;

    for (i = 0; i < ARRAY_SIZE(roots); i++)
    {
        size = sizeof(value);
        if (!RegGetValueW(roots[i], WEX_EXPLORER_POLICY_KEY, L"ForceClassicControlPanel", RRF_RT_DWORD, NULL, &value, &size))
            return value != 0;
    }
    return -1;
}

static BOOL classic_folders(void)
{
    SHELLSTATE ss;

    memset(&ss, 0, sizeof(ss));
    SHGetSetSettings(&ss, SSF_WEBVIEW, FALSE);
    return !ss.fWebView;
}

static BOOL classic_view(void)
{
    DWORD value, size = sizeof(value);
    int policy = policy_choice();

    if (policy >= 0) return policy;
    if (classic_folders()) return TRUE;   /* no left pane, so no link to come back with */
    return !RegGetValueW(HKEY_CURRENT_USER, choice_key, L"StartupPage", RRF_RT_REG_DWORD, NULL, &value, &size) && value == 1;
}

/* an item of a class, on the desktop (0x1f) or in a folder (0x2e): a type, an unused byte and the CLSID; NULL: of any class */
static BOOL is_class_item(const ITEMIDLIST *pidl, const GUID *clsid)
{
    const ITEMIDLIST *last = pidl ? ILFindLastID(pidl) : NULL;

    return last && last->mkid.cb >= 4 + sizeof(*clsid) && (last->mkid.abID[0] == 0x1f || last->mkid.abID[0] == 0x2e) &&
           (!clsid || !memcmp((const BYTE *)last + 4, clsid, sizeof(*clsid)));
}

BOOL is_control_panel(const ITEMIDLIST *pidl)
{
    static const GUID clsid = { 0x21ec2020, 0x3aea, 0x1069, { 0xa2, 0xdd, 0x08, 0x00, 0x2b, 0x30, 0x30, 0x9d } };
    return is_class_item(pidl, &clsid);
}

/* ---- what the folder has ---- */

static void free_applets(struct applet *list)
{
    struct applet *a;

    while ((a = list))
    {
        list = a->next;
        ILFree(a->pidl);
        free(a);
    }
}

/* in the order of their names, as Windows shows them */
static void insert_applet(struct applet **list, struct applet *a)
{
    while (*list && lstrcmpiW((*list)->name, a->name) <= 0) list = &(*list)->next;
    a->next = *list;
    *list = a;
}

static void add_link_applet(struct applet **list, int page, const struct cp_link *link, int csidl, const WCHAR *icon_file, int icon)
{
    struct applet *a = calloc(1, sizeof(*a));
    ITEMIDLIST *pidl;
    SHFILEINFOW info = {0};

    if (!a) return;
    lstrcpynW(a->name, link->text, ARRAY_SIZE(a->name));
    a->page = page;
    a->link = link;
    a->image = -1;
    if (icon_file) a->image = Shell_GetCachedImageIndexW(icon_file, icon, 0);
    else if (SUCCEEDED(SHGetSpecialFolderLocation(NULL, csidl, &pidl)))
    {
        if (SHGetFileInfoW((const WCHAR *)pidl, 0, &info, sizeof(info), SHGFI_PIDL | SHGFI_SYSICONINDEX)) a->image = info.iIcon;
        ILFree(pidl);
    }
    insert_applet(list, a);
}

static BOOL have_folder(int csidl)
{
    WCHAR path[MAX_PATH];
    return SHGetFolderPathW(NULL, csidl, NULL, SHGFP_TYPE_CURRENT, path) == S_OK && PathIsDirectoryW(path);
}

/* Which category an item of the folder belongs to. A class is known by its CLSID, an applet by its file, which has to be the
 * one in the system's directory: a program's own can have any name and any icon. */
static void sort_applet(struct applet *a)
{
    static const GUID options = { 0x6dfd7c5c, 0x2451, 0x11d3, { 0xa2, 0x99, 0x00, 0xc0, 0x4f, 0x8e, 0xf6, 0xaf } };
    WCHAR directory[MAX_PATH], system[MAX_PATH];
    SHFILEINFOW where = {0};
    const WCHAR *file;
    unsigned int i;

    a->page = OTHER;
    if (is_network_connections(a->pidl))
    {
        a->page = NETWORK;
        lstrcpyW(a->file, L"netshell.dll");
        return;
    }
    if (is_class_item(a->pidl, &options))
    {
        a->page = APPEARANCE;
        a->link = &folder_options;
        return;
    }
    if (is_class_item(a->pidl, NULL) || !SHGetFileInfoW((const WCHAR *)a->pidl, 0, &where, sizeof(where), SHGFI_PIDL | SHGFI_ICONLOCATION)) return;
    file = PathFindFileNameW(where.szDisplayName);
    if (file != where.szDisplayName)
    {
        lstrcpynW(directory, where.szDisplayName, ARRAY_SIZE(directory));
        PathRemoveFileSpecW(directory);
        GetSystemDirectoryW(system, ARRAY_SIZE(system));
        if (lstrcmpiW(directory, system)) return;
    }
    for (i = 0; i < ARRAY_SIZE(applets); i++)
    {
        if (lstrcmpiW(applets[i].file, file)) continue;
        a->page = applets[i].page;
        lstrcpynW(a->file, file, ARRAY_SIZE(a->file));
        if (applets[i].name) lstrcpynW(a->name, applets[i].name, ARRAY_SIZE(a->name));
    }
}

/* The items that the folder's own view has read, behind the pages: to list the folder again would load every applet a second
 * time. NULL when there is no view. */
static struct applet *list_applets(explorer_info *info)
{
    ITEMIDLIST *folder = ILClone(info->pidl), *item;
    struct applet *list = NULL, *a;
    IFolderView *view;
    int count = 0, i;

    if (!folder || FAILED(IExplorerBrowser_GetCurrentView(info->browser, &IID_IFolderView, (void **)&view)))
    {
        ILFree(folder);
        return NULL;
    }
    /* from here on without INFO: the names and icons of somebody else's class can be its own code */
    IFolderView_ItemCount(view, SVGIO_ALLVIEW, &count);
    for (i = 0; i < count; i++)
    {
        SHFILEINFOW shown = {0};

        if (IFolderView_Item(view, i, &item) != S_OK) continue;
        if ((a = calloc(1, sizeof(*a))) && (a->pidl = ILCombine(folder, item)) &&
            SHGetFileInfoW((const WCHAR *)a->pidl, 0, &shown, sizeof(shown), SHGFI_PIDL | SHGFI_SYSICONINDEX | SHGFI_DISPLAYNAME))
        {
            lstrcpynW(a->name, shown.szDisplayName, ARRAY_SIZE(a->name));
            a->image = shown.iIcon;
            sort_applet(a);
            insert_applet(&list, a);
        }
        else if (a)
        {
            ILFree(a->pidl);
            free(a);
        }
        ILFree(item);
    }
    IFolderView_Release(view);
    ILFree(folder);

    /* what Windows XP has in the folder and we do not (yet) */
    add_link_applet(&list, PRINTERS, &printers_folder, CSIDL_PRINTERS, NULL, 0);
    if (!wex_shell_restricted(L"NoSetTaskbar")) add_link_applet(&list, APPEARANCE, &taskbar_properties, 0, L"shell32.dll", -40);
    if (have_folder(CSIDL_COMMON_ADMINTOOLS)) add_link_applet(&list, PERFORMANCE, &common_tools, CSIDL_COMMON_ADMINTOOLS, NULL, 0);
    else if (have_folder(CSIDL_ADMINTOOLS)) add_link_applet(&list, PERFORMANCE, &user_tools, CSIDL_ADMINTOOLS, NULL, 0);
    return list;
}

static int category_image(struct categories *cp, int page)
{
    const struct applet *a;

    for (a = cp->applets; a; a = a->next)
        if (page == PRINTERS ? a->link == &printers_folder : !lstrcmpiW(a->file, categories[page].picture)) return a->image;
    return Shell_GetCachedImageIndexW(L"shell32.dll", -22, 0);   /* the Control Panel's own */
}

static BOOL have_other(struct categories *cp)
{
    const struct applet *a;

    for (a = cp->applets; a; a = a->next) if (a->page == OTHER) return TRUE;
    return FALSE;
}

/* ---- colours, fonts, layout ---- */

static double luminance(COLORREF color)
{
    double sum = 0, part[3] = { GetRValue(color) / 255.0, GetGValue(color) / 255.0, GetBValue(color) / 255.0 };
    static const double weight[3] = { 0.2126, 0.7152, 0.0722 };
    int i;

    /* the curve of sRGB, near enough as a square */
    for (i = 0; i < 3; i++) sum += weight[i] * part[i] * part[i];
    return sum;
}

static double contrast(COLORREF a, COLORREF b)
{
    double la = luminance(a) + 0.05, lb = luminance(b) + 0.05;
    return la > lb ? la / lb : lb / la;
}

static COLORREF middle(COLORREF a, COLORREF b)
{
    return RGB((GetRValue(a) + GetRValue(b)) / 2, (GetGValue(a) + GetGValue(b)) / 2, (GetBValue(a) + GetBValue(b)) / 2);
}

static void choose_colors(struct categories *cp)
{
    HTHEME theme = theme_open(cp->page_window, L"ExplorerBar");

    cp->back = GetSysColor(COLOR_WINDOW);
    cp->text = GetSysColor(COLOR_WINDOWTEXT);
    cp->link = GetSysColor(COLOR_HOTLIGHT);
    cp->gray = GetSysColor(COLOR_GRAYTEXT);
    if (contrast(cp->link, cp->back) < WHITE_CONTRAST) cp->link = cp->text;
    if (theme)
    {
        RECT rc = { 0, 0, 8, 256 };
        HDC screen = GetDC(NULL), mem = CreateCompatibleDC(screen);
        HBITMAP bitmap = CreateCompatibleBitmap(screen, rc.right, rc.bottom), old = SelectObject(mem, bitmap);
        COLORREF foot = CLR_INVALID;

        if (SUCCEEDED(DrawThemeBackground(theme, mem, 0, 0, &rc, NULL))) foot = GetPixel(mem, 4, rc.bottom - 4);
        SelectObject(mem, old);
        DeleteObject(bitmap);
        DeleteDC(mem);
        ReleaseDC(NULL, screen);
        CloseThemeData(theme);
        if (foot != CLR_INVALID && contrast(RGB(255, 255, 255), foot) >= WHITE_CONTRAST)
        {
            cp->back = foot;
            cp->text = cp->link = RGB(255, 255, 255);
            cp->gray = middle(cp->text, foot);
        }
    }
}

static int page_dpi(HWND hwnd)
{
    HDC hdc = GetDC(hwnd);
    int dpi = GetDeviceCaps(hdc, LOGPIXELSY);

    ReleaseDC(hwnd, hdc);
    return dpi;
}

static HFONT item_font(const struct item *item, int dpi, BOOL underline)
{
    static const struct { int points, weight; } look[] =
    {
        [ITEM_HEADING] = { HEADING_POINTS, FW_NORMAL }, [ITEM_SECTION] = { SECTION_POINTS, FW_NORMAL },
        [ITEM_CATEGORY] = { CATEGORY_POINTS, FW_BOLD }, [ITEM_TASK] = { LINK_POINTS, FW_BOLD },
        [ITEM_APPLET] = { LINK_POINTS, FW_BOLD },
    };
    NONCLIENTMETRICSW ncm = { sizeof(ncm) };
    LOGFONTW *lf = &ncm.lfMessageFont;

    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0);
    lf->lfHeight = -MulDiv(look[item->kind].points, dpi, 72);
    lf->lfWidth = 0;
    lf->lfWeight = look[item->kind].weight;
    lf->lfUnderline = underline;
    return CreateFontIndirectW(lf);
}

static int current_page(const struct categories *cp)
{
    return cp->history[cp->position];
}

static struct item *add_item(struct categories *cp, int kind, const WCHAR *text)
{
    struct item *item = &cp->items[min(cp->count, MAX_ITEMS - 1)];

    if (cp->count < MAX_ITEMS) cp->count++;
    memset(item, 0, sizeof(*item));
    item->kind = kind;
    item->text = text;
    item->image = -1;
    item->page = HOME;
    return item;
}

/* the contents of the page; layout_page places them */
static void fill_page(struct categories *cp)
{
    int page = current_page(cp), column, row, i;
    const struct category *category = &categories[page];
    const struct applet *a;
    struct item *item;

    cp->count = 0;
    cp->hot = cp->focus = -1;
    cp->scroll = 0;
    if (page == HOME)
    {
        add_item(cp, ITEM_HEADING, L"Pick a category");
        for (column = 0; column < 2; column++)
            for (row = 0; row < 5; row++)
            {
                if (home_columns[column][row] == HOME) continue;
                item = add_item(cp, ITEM_CATEGORY, categories[home_columns[column][row]].name);
                item->page = home_columns[column][row];
                item->picture = CATEGORY_PICTURE;
                if (cp->applets) item->image = category_image(cp, item->page);
            }
        return;
    }
    item = add_item(cp, ITEM_HEADING, category->name);
    if (page != OTHER)
    {
        item->picture = CATEGORY_PICTURE;
        if (cp->applets) item->image = category_image(cp, page);
        add_item(cp, ITEM_SECTION, L"Pick a task...");
        for (i = 0; i < ARRAY_SIZE(category->tasks) && category->tasks[i].text; i++)
        {
            item = add_item(cp, ITEM_TASK, category->tasks[i].text);
            item->link = &category->tasks[i];
            item->gray = item->link->kind == LINK_GRAY;
        }
    }
    for (a = cp->applets, row = 0; a; a = a->next)
    {
        if (a->page != page) continue;
        if (!row++ && page != OTHER) add_item(cp, ITEM_SECTION, L"or pick a Control Panel icon");
        item = add_item(cp, ITEM_APPLET, a->name);
        item->applet = a;
        item->picture = APPLET_PICTURE;
        item->image = a->image;
    }
}

static int text_height(HDC hdc, const struct item *item, int width, int dpi, SIZE *size)
{
    HFONT font = item_font(item, dpi, FALSE), old = SelectObject(hdc, font);
    RECT rc = { 0, 0, max(width, 1), 0 };

    DrawTextW(hdc, item->text, -1, &rc, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    SelectObject(hdc, old);
    DeleteObject(font);
    size->cx = min(rc.right, width);
    size->cy = rc.bottom;
    return rc.bottom;
}

/* Two columns: categories go down the first, then the second; applets go across. Returns the page's height. */
static int layout_page(struct categories *cp, int width, int dpi)
{
#define S(value) MulDiv(value, dpi, 96)
    HDC hdc = GetDC(cp->page_window);
    int margin = S(PAGE_MARGIN), inner = max(width - 2 * margin, S(60)), y = margin, i, j;
    BOOL two = inner >= 2 * S(COLUMN_MIN);
    int column_width = two ? min(inner / 2, S(COLUMN_MAX)) : inner;
    SIZE size;

    for (i = 0; i < cp->count; i = j)
    {
        struct item *item = &cp->items[i];
        BOOL grid = item->kind == ITEM_CATEGORY || item->kind == ITEM_APPLET;
        int picture = item->kind == ITEM_TASK ? S(12) : S(item->picture);
        int left = picture ? picture + S(PICTURE_GAP) : 0, rows, k, height;

        for (j = i + 1; grid && j < cp->count && cp->items[j].kind == item->kind; j++) ;
        if (!grid)
        {
            text_height(hdc, item, inner - left, dpi, &size);
            height = max(picture, size.cy);
            if (item->kind == ITEM_SECTION) y += S(ROW_GAP);
            SetRect(&item->icon, margin, y + (height - picture) / 2, margin + picture, y + (height - picture) / 2 + picture);
            SetRect(&item->label, margin + left, y + (height - size.cy) / 2, margin + left + size.cx, y + (height - size.cy) / 2 + size.cy);
            y += height + S(item->kind == ITEM_HEADING ? HEADING_GAP : ROW_GAP);
            continue;
        }
        rows = !two ? j - i : item->kind == ITEM_CATEGORY ? 5 : (j - i + 1) / 2;
        for (k = 0; k < rows; k++)
        {
            int cells[2] = { -1, -1 }, c;

            /* the items of this row */
            if (!two) cells[0] = i + k;
            else if (item->kind == ITEM_CATEGORY) { cells[0] = i + k; cells[1] = i + 5 + k < j ? i + 5 + k : -1; }
            else { cells[0] = i + 2 * k; cells[1] = i + 2 * k + 1 < j ? i + 2 * k + 1 : -1; }
            height = picture;
            for (c = 0; c < 2; c++)
                if (cells[c] >= 0) height = max(height, text_height(hdc, &cp->items[cells[c]], column_width - left - S(ROW_GAP), dpi, &size));
            for (c = 0; c < 2; c++)
            {
                struct item *cell = cells[c] >= 0 ? &cp->items[cells[c]] : NULL;
                int x = margin + c * column_width;

                if (!cell) continue;
                text_height(hdc, cell, column_width - left - S(ROW_GAP), dpi, &size);
                SetRect(&cell->icon, x, y + (height - picture) / 2, x + picture, y + (height - picture) / 2 + picture);
                SetRect(&cell->label, x + left, y + (height - size.cy) / 2, x + left + size.cx, y + (height - size.cy) / 2 + size.cy);
            }
            y += height + S(item->kind == ITEM_CATEGORY ? CATEGORY_GAP : ROW_GAP);
        }
    }
    ReleaseDC(cp->page_window, hdc);
    return y + margin / 2;
#undef S
}

static void update_layout(struct categories *cp)
{
    SCROLLINFO si = { sizeof(si), SIF_RANGE | SIF_PAGE | SIF_POS };
    int dpi = page_dpi(cp->page_window), pass;
    RECT rc;

    /* the scroll bar that comes or goes changes the width: once more */
    for (pass = 0; pass < 2; pass++)
    {
        GetClientRect(cp->page_window, &rc);
        cp->height = layout_page(cp, rc.right, dpi);
        cp->scroll = max(0, min(cp->scroll, cp->height - rc.bottom));
        si.nMax = cp->height - 1;
        si.nPage = rc.bottom;
        si.nPos = cp->scroll;
        SetScrollInfo(cp->page_window, SB_VERT, &si, TRUE);
    }
    InvalidateRect(cp->page_window, NULL, FALSE);
}

static void scroll_page(struct categories *cp, int position)
{
    cp->scroll = position;
    update_layout(cp);
}

/* ---- opening ---- */

static void show_page(struct categories *cp);

static void run(struct categories *cp, const WCHAR *file, const WCHAR *parameters)
{
    ShellExecuteW(cp->info->main_window, L"open", file, parameters, NULL, SW_SHOWNORMAL);
}

static void go_to(struct categories *cp, int page)
{
    if (categories[page].applet) { run(cp, L"control.exe", categories[page].applet); return; }
    if (page == current_page(cp)) return;
    if (cp->position == MAX_HISTORY - 1)
    {
        /* full: the oldest goes */
        memmove(cp->history, cp->history + 1, (MAX_HISTORY - 1) * sizeof(cp->history[0]));
        cp->position--;
    }
    cp->history[++cp->position] = page;
    cp->last = cp->position;
    show_page(cp);
}

void categories_open_link(explorer_info *info, const struct cp_link *link)
{
    struct categories *cp = info->categories;
    DWORD choice = link->kind == LINK_CLASSIC;
    ITEMIDLIST *pidl;
    HWND tray;

    if (!cp) return;
    switch (link->kind)
    {
    case LINK_GRAY: break;
    case LINK_PROGRAM:
    case LINK_FILE_TYPES: run(cp, link->file, link->parameters); break;
    case LINK_FOLDER:
        if (FAILED(SHGetSpecialFolderLocation(NULL, link->number, &pidl))) break;
        IExplorerBrowser_BrowseToIDList(info->browser, pidl, SBSP_ABSOLUTE);
        ILFree(pidl);
        break;
    case LINK_PAGE: go_to(cp, link->number); break;
    case LINK_TASKBAR:
        /* the number that Windows' taskbar knows for its properties */
        if ((tray = FindWindowW(L"Shell_TrayWnd", NULL)))
        {
            DWORD process;
            GetWindowThreadProcessId(tray, &process);
            AllowSetForegroundWindow(process);
            PostMessageW(tray, WM_COMMAND, 413, 0);
        }
        break;
    case LINK_CLASSIC:
    case LINK_CATEGORIES:
        RegSetKeyValueW(HKEY_CURRENT_USER, choice_key, L"StartupPage", REG_DWORD, &choice, sizeof(choice));
        cp->position = cp->last = 0;
        cp->history[0] = HOME;
        browser_view_choice_changed(info);
        break;
    }
}

static void open_applet(struct categories *cp, const struct applet *applet)
{
    SHELLEXECUTEINFOW sei = { sizeof(sei), SEE_MASK_IDLIST, cp->info->main_window };
    ITEMIDLIST *pidl;

    if (applet->link) { categories_open_link(cp->info, applet->link); return; }
    if (is_network_connections(applet->pidl))
    {
        IExplorerBrowser_BrowseToIDList(cp->info->browser, applet->pidl, SBSP_ABSOLUTE);
        return;
    }
    /* a copy: the window can be refreshed, and the list made anew, while the applet starts */
    if (!(pidl = ILClone(applet->pidl))) return;
    sei.lpIDList = pidl;
    sei.nShow = SW_SHOWNORMAL;
    ShellExecuteExW(&sei);
    ILFree(pidl);
}

static void open_item(struct categories *cp, int index)
{
    struct item *item = &cp->items[index];

    if (item->gray) return;
    if (item->kind == ITEM_CATEGORY) go_to(cp, item->page);
    else if (item->link) categories_open_link(cp->info, item->link);
    else if (item->applet) open_applet(cp, item->applet);
}

/* ---- the window ---- */

static BOOL is_link(const struct item *item)
{
    return item->kind != ITEM_HEADING && item->kind != ITEM_SECTION && !item->gray;
}

static int hit_test(const struct categories *cp, int x, int y)
{
    POINT pt = { x, y + cp->scroll };
    int i;

    for (i = 0; i < cp->count; i++)
        if (is_link(&cp->items[i]) && (PtInRect(&cp->items[i].icon, pt) || PtInRect(&cp->items[i].label, pt))) return i;
    return -1;
}

static void draw_picture(HDC hdc, const struct item *item, int dpi)
{
    int size = item->icon.right - item->icon.left, list_size = size <= MulDiv(32, dpi, 96) && size <= 32 ? SHIL_LARGE :
                                                               size <= 48 ? SHIL_EXTRALARGE : SHIL_JUMBO;
    IImageList *list;
    HICON icon = NULL;

    if (SUCCEEDED(SHGetImageList(list_size, &IID_IImageList, (void **)&list)))
    {
        IImageList_GetIcon(list, item->image, ILD_TRANSPARENT, &icon);
        IImageList_Release(list);
    }
    if (!icon) return;
    DrawIconEx(hdc, item->icon.left, item->icon.top, icon, size, size, 0, NULL, DI_NORMAL);
    DestroyIcon(icon);
}

static void paint_page(struct categories *cp, HDC hdc)
{
    int dpi = page_dpi(cp->page_window), i;
    HBRUSH brush = CreateSolidBrush(cp->back);
    RECT rc;

    GetClientRect(cp->page_window, &rc);
    FillRect(hdc, &rc, brush);
    DeleteObject(brush);
    SetViewportOrgEx(hdc, 0, -cp->scroll, NULL);
    SetBkMode(hdc, TRANSPARENT);
    for (i = 0; i < cp->count; i++)
    {
        struct item *item = &cp->items[i];
        COLORREF color = item->gray ? cp->gray : is_link(item) ? cp->link : cp->text;
        HFONT font = item_font(item, dpi, i == cp->hot), old = SelectObject(hdc, font);

        if (item->image >= 0) draw_picture(hdc, item, dpi);
        else if (item->kind == ITEM_TASK)
        {
            /* the arrow before a task */
            int size = item->icon.right - item->icon.left;
            POINT arrow[3] = { { item->icon.left + size / 4, item->icon.top + size / 6 },
                               { item->icon.left + size / 4, item->icon.bottom - size / 6 },
                               { item->icon.left + size * 3 / 4, (item->icon.top + item->icon.bottom) / 2 } };
            HBRUSH fill = CreateSolidBrush(color), old_brush = SelectObject(hdc, fill);
            HPEN pen = CreatePen(PS_SOLID, 1, color), old_pen = SelectObject(hdc, pen);

            Polygon(hdc, arrow, 3);
            SelectObject(hdc, old_pen);
            SelectObject(hdc, old_brush);
            DeleteObject(pen);
            DeleteObject(fill);
        }
        SetTextColor(hdc, color);
        rc = item->label;
        DrawTextW(hdc, item->text, -1, &rc, DT_WORDBREAK | DT_NOPREFIX);
        if (i == cp->focus && cp->focus_visible && GetFocus() == cp->page_window)
        {
            rc = item->label;
            InflateRect(&rc, 2, 1);
            SetTextColor(hdc, cp->text);
            SetBkColor(hdc, cp->back);
            DrawFocusRect(hdc, &rc);
        }
        SelectObject(hdc, old);
        DeleteObject(font);
    }
    SetViewportOrgEx(hdc, 0, 0, NULL);
}

static void move_focus(struct categories *cp, int step)
{
    int i = cp->focus < 0 && step < 0 ? 0 : cp->focus, tries;
    RECT rc;

    for (tries = 0; tries < cp->count; tries++)
    {
        i = (i + step + cp->count) % cp->count;
        if (is_link(&cp->items[i])) break;
    }
    if (tries == cp->count) return;
    cp->focus = i;
    cp->focus_visible = TRUE;
    GetClientRect(cp->page_window, &rc);
    if (cp->items[i].label.top < cp->scroll) cp->scroll = cp->items[i].label.top - (cp->items[i].label.bottom - cp->items[i].label.top);
    if (cp->items[i].label.bottom > cp->scroll + rc.bottom) cp->scroll = cp->items[i].label.bottom - rc.bottom;
    scroll_page(cp, cp->scroll);
}

/* the page in words, a line for each thing it shows: what a program that reads windows aloud, or a test, asks for */
static void set_page_text(struct categories *cp)
{
    WCHAR *text = calloc(cp->count + 1, MAX_PATH * sizeof(WCHAR));
    int i;

    if (!text) return;
    for (i = 0; i < cp->count; i++)
    {
        lstrcatW(text, cp->items[i].text);
        if (cp->items[i].gray) lstrcatW(text, L" (not available)");
        lstrcatW(text, L"\n");
    }
    SetWindowTextW(cp->page_window, text);
    free(text);
}

/* the page that the history stands at */
static void show_page(struct categories *cp)
{
    fill_page(cp);
    set_page_text(cp);
    update_layout(cp);
    browser_page_changed(cp->info);
}

/* Only from WM_PAGE_READ, so that nobody who called holds on to the window. An item's own code (a class that a program has
 * registered) can handle messages: the user can go to another folder meanwhile, or close the window. */
static void read_applets(struct categories *cp)
{
    struct applet *list, *old;

    if (cp->reading || !cp->shown) return;
    cp->reading = TRUE;
    list = list_applets(cp->info);
    cp->reading = FALSE;
    if (cp->dead)
    {
        free_applets(list);
        free_applets(cp->applets);
        free(cp);
        return;
    }
    if (!cp->shown || !is_control_panel(cp->info->pidl))
    {
        free_applets(list);
        return;
    }
    old = cp->applets;
    cp->applets = list;
    if (current_page(cp) == OTHER && !have_other(cp)) cp->history[cp->position] = HOME;
    show_page(cp);        /* now no item points into the old list any more */
    free_applets(old);
}

static LRESULT CALLBACK page_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    struct categories *cp = (struct categories *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

    if (msg == WM_NCCREATE)
    {
        struct categories *made = ((CREATESTRUCTW *)lparam)->lpCreateParams;

        made->page_window = hwnd;   /* the first WM_SIZE comes before CreateWindow is back */
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)made);
    }
    if (!cp) return DefWindowProcW(hwnd, msg, wparam, lparam);
    switch (msg)
    {
    case WM_PAGE_READ: read_applets(cp); return 0;   /* CP may be gone now */
    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps), mem = CreateCompatibleDC(hdc);
        HBITMAP bitmap, old;
        RECT rc;

        GetClientRect(hwnd, &rc);
        bitmap = CreateCompatibleBitmap(hdc, max(rc.right, 1), max(rc.bottom, 1));
        old = SelectObject(mem, bitmap);
        paint_page(cp, mem);
        BitBlt(hdc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
        SelectObject(mem, old);
        DeleteObject(bitmap);
        DeleteDC(mem);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_SIZE: update_layout(cp); return 0;
    case WM_SETFOCUS:
    case WM_KILLFOCUS: InvalidateRect(hwnd, NULL, FALSE); return 0;
    case WM_THEMECHANGED:
    case WM_SYSCOLORCHANGE:
        choose_colors(cp);
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_GETDLGCODE: return DLGC_WANTALLKEYS;
    case WM_KEYDOWN:
        switch (wparam)
        {
        case VK_TAB: move_focus(cp, GetKeyState(VK_SHIFT) < 0 ? -1 : 1); return 0;
        case VK_DOWN:
        case VK_RIGHT: move_focus(cp, 1); return 0;
        case VK_UP:
        case VK_LEFT: move_focus(cp, -1); return 0;
        case VK_RETURN:
        case VK_SPACE: if (cp->focus >= 0) open_item(cp, cp->focus); return 0;
        case VK_BACK: browser_command(cp->info, BACK_BUTTON); return 0;
        case VK_PRIOR: SendMessageW(hwnd, WM_VSCROLL, SB_PAGEUP, 0); return 0;
        case VK_NEXT: SendMessageW(hwnd, WM_VSCROLL, SB_PAGEDOWN, 0); return 0;
        case VK_HOME: scroll_page(cp, 0); return 0;
        case VK_END: scroll_page(cp, cp->height); return 0;
        }
        break;
    case WM_VSCROLL:
    {
        SCROLLINFO si = { sizeof(si), SIF_ALL };
        int position = cp->scroll;

        GetScrollInfo(hwnd, SB_VERT, &si);
        switch (LOWORD(wparam))
        {
        case SB_LINEUP: position -= 20; break;
        case SB_LINEDOWN: position += 20; break;
        case SB_PAGEUP: position -= si.nPage; break;
        case SB_PAGEDOWN: position += si.nPage; break;
        case SB_THUMBTRACK:
        case SB_THUMBPOSITION: position = si.nTrackPos; break;
        case SB_TOP: position = 0; break;
        case SB_BOTTOM: position = si.nMax; break;
        }
        scroll_page(cp, position);
        return 0;
    }
    case WM_MOUSEWHEEL:
        scroll_page(cp, cp->scroll - GET_WHEEL_DELTA_WPARAM(wparam) * 60 / WHEEL_DELTA);
        return 0;
    case WM_MOUSEMOVE:
    {
        int hot = hit_test(cp, (short)LOWORD(lparam), (short)HIWORD(lparam));

        if (!cp->tracking)
        {
            TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
            cp->tracking = TrackMouseEvent(&tme);
        }
        if (hot != cp->hot)
        {
            cp->hot = hot;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        cp->tracking = FALSE;
        cp->hot = -1;
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lparam) == HTCLIENT)
        {
            POINT pt;
            GetCursorPos(&pt);
            ScreenToClient(hwnd, &pt);
            SetCursor(LoadCursorW(NULL, hit_test(cp, pt.x, pt.y) >= 0 ? (const WCHAR *)IDC_HAND : (const WCHAR *)IDC_ARROW));
            return TRUE;
        }
        break;
    case WM_LBUTTONDOWN:
        SetFocus(hwnd);
        cp->focus_visible = FALSE;
        cp->focus = hit_test(cp, (short)LOWORD(lparam), (short)HIWORD(lparam));
        return 0;
    case WM_LBUTTONUP:
    {
        int index = hit_test(cp, (short)LOWORD(lparam), (short)HIWORD(lparam));
        if (index >= 0 && index == cp->focus) open_item(cp, index);
        return 0;
    }
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

static BOOL create_page(explorer_info *info)
{
    struct categories *cp;
    WNDCLASSW wc = {0};

    if (info->categories) return TRUE;
    if (!(cp = calloc(1, sizeof(*cp)))) return FALSE;
    wc.lpfnWndProc = page_proc;
    wc.hInstance = wexbrowse_module();
    wc.lpszClassName = PAGE_CLASS;
    RegisterClassW(&wc);
    cp->info = info;
    if (!CreateWindowExW(0, PAGE_CLASS, NULL, WS_CHILD | WS_CLIPSIBLINGS | WS_VSCROLL | WS_TABSTOP, 0, 0, 0, 0,
                         info->main_window, NULL, wexbrowse_module(), cp)) { free(cp); return FALSE; }
    info->categories = cp;
    return TRUE;
}

/* ---- for the folder window ---- */

void categories_destroy(explorer_info *info)
{
    struct categories *cp = info->categories;

    if (!cp) return;
    info->categories = NULL;
    SetWindowLongPtrW(cp->page_window, GWLP_USERDATA, 0);
    DestroyWindow(cp->page_window);
    cp->dead = TRUE;
    if (cp->reading) return;
    free_applets(cp->applets);
    free(cp);
}

BOOL categories_visible(explorer_info *info)
{
    return info->categories && info->categories->shown;
}

/* The window shows another folder, or a setting changed: is it the Control Panel by category now? */
void categories_update(explorer_info *info, BOOL navigated)
{
    BOOL panel = is_control_panel(info->pidl), show = panel && !classic_view();
    struct categories *cp;

    /* also for the classic view: the task pane's link needs it */
    if (panel && !create_page(info)) return;
    if (!(cp = info->categories)) return;
    if (navigated)
    {
        if (panel && !cp->returning) cp->history[0] = cp->position = cp->last = 0;
        cp->returning = FALSE;
    }
    if (show && (navigated || !cp->shown))
    {
        /* with the applets of the last time, if there was one, until the message is there */
        choose_colors(cp);
        fill_page(cp);
        set_page_text(cp);
        PostMessageW(cp->page_window, WM_PAGE_READ, 0, 0);
    }
    cp->shown = show;
    if (!show)
    {
        BOOL focus = GetFocus() == cp->page_window;
        IShellView *view;
        HWND icons;

        ShowWindow(cp->page_window, SW_HIDE);
        /* the keys go to the icons now */
        if (focus && SUCCEEDED(IExplorerBrowser_GetCurrentView(info->browser, &IID_IShellView, (void **)&view)))
        {
            if (SUCCEEDED(IShellView_GetWindow(view, &icons))) SetFocus(icons);
            IShellView_Release(view);
        }
    }
}

/* The page's window, which takes the applets over when it gets WM_PAGE_READ. For a caller that lets the view read the folder
 * first: applets are loaded and called then, and one that shows a message box lets the user close the folder window. */
HWND categories_window(explorer_info *info)
{
    return categories_visible(info) ? info->categories->page_window : NULL;
}

void categories_refresh(HWND page)
{
    if (page) PostMessageW(page, WM_PAGE_READ, 0, 0);
}

/* Places the page into RECT; FALSE when the folder's own view is to be there */
BOOL categories_layout(explorer_info *info, const RECT *rect)
{
    struct categories *cp = info->categories;
    HWND focus = GetFocus();
    BOOL was_hidden;

    if (!cp) return FALSE;
    if (!cp->shown || !rect)
    {
        ShowWindow(cp->page_window, SW_HIDE);
        return FALSE;
    }
    /* not IsWindowVisible: the window itself is not on the screen yet when it is made */
    was_hidden = !(GetWindowLongW(cp->page_window, GWL_STYLE) & WS_VISIBLE);
    SetWindowPos(cp->page_window, HWND_TOP, rect->left, rect->top, rect->right - rect->left, rect->bottom - rect->top,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
    if (was_hidden)
    {
        update_layout(cp);
        if (focus == info->main_window || IsChild(info->main_window, focus)) SetFocus(cp->page_window);
    }
    return TRUE;
}

/* the folder window was activated: the keys go to the page */
BOOL categories_take_focus(explorer_info *info)
{
    if (!categories_visible(info) || !(GetWindowLongW(info->categories->page_window, GWL_STYLE) & WS_VISIBLE)) return FALSE;
    SetFocus(info->categories->page_window);
    return TRUE;
}

/* the page's name for title and address; NULL for the folder's own */
const WCHAR *categories_title(explorer_info *info)
{
    struct categories *cp = info->categories;
    return cp && cp->shown && current_page(cp) != HOME ? categories[current_page(cp)].name : NULL;
}

/* Back (-1) and Forward (1) among the pages; FALSE when the window has to go to another folder */
BOOL categories_go(explorer_info *info, int step)
{
    struct categories *cp = info->categories;

    if (!cp) return FALSE;
    if (cp->shown && cp->position + step >= 0 && cp->position + step <= cp->last)
    {
        cp->position += step;
        show_page(cp);
        return TRUE;
    }
    cp->returning = TRUE;
    return FALSE;
}

/* Up from a category is the home page */
BOOL categories_up(explorer_info *info)
{
    struct categories *cp = info->categories;

    if (!cp || !cp->shown || current_page(cp) == HOME) return FALSE;
    go_to(cp, HOME);
    return TRUE;
}

/* a number for what the task pane shows beside the page; -1: no Control Panel */
int categories_state(explorer_info *info)
{
    struct categories *cp = info->categories;
    int state;

    if (!cp || !is_control_panel(info->pidl)) return -1;
    state = cp->shown ? current_page(cp) + (have_other(cp) ? 100 : 0) : 1000;
    if (policy_choice() < 0 && !classic_folders()) state += 10000;   /* with the link to the other view */
    if (wex_shell_restricted(L"NoFolderOptions")) state += 20000;
    return state;
}

/* The links of the task pane: first those of the group "Control Panel", then those of "See Also". Returns their number. */
int categories_pane_links(explorer_info *info, BOOL see_also, const struct cp_link **links, int size)
{
    struct categories *cp = info->categories;
    int count = 0, page, i;

    if (!cp) return 0;
    page = cp->shown ? current_page(cp) : HOME;
    if (!see_also)
    {
        if (page == HOME && policy_choice() < 0 && (cp->shown || !classic_folders()) && size) links[count++] = cp->shown ? &to_classic : &to_categories;
        return count;
    }
    if (page == HOME && size >= 3)
    {
        links[count++] = &windows_update;
        links[count++] = &help;
        if (cp->shown && have_other(cp)) links[count++] = &other_options;
    }
    for (i = 0; i < ARRAY_SIZE(categories[page].see_also) && categories[page].see_also[i].text && count < size; i++)
    {
        /* File Types is a page of Folder Options */
        if (categories[page].see_also[i].kind == LINK_FILE_TYPES && wex_shell_restricted(L"NoFolderOptions")) continue;
        links[count++] = &categories[page].see_also[i];
    }
    return count;
}

const WCHAR *categories_link_text(const struct cp_link *link, BOOL *gray)
{
    *gray = link->kind == LINK_GRAY;
    return link->text;
}

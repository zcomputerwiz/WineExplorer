/*
 * dead-key-probe.c: what a keyboard layout with dead keys gives a program (BINT-136)
 *
 * Copyright 2026 WineExplorer contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * dead-key-probe.exe OUT.txt [LAYOUT]   LAYOUT as for LoadKeyboardLayout (00000407, the default, is German; 0000040c French).
 *                                       Without one that Windows has not loaded yet it is loaded for this program alone and
 *                                       unloaded at the end. "-": the active layout, a second after the start.
 * First the virtual keys of the letters and signs, VkKeyScanEx and MapVirtualKeyEx for accents, then sequences of keys through ToUnicodeEx: a line has the keys and
 * what each one returns, with its characters. No window, no message.
 */
#include <windows.h>
#include <stdio.h>
#include <string.h>

static FILE *out;
static HKL layout;

/* a key is a character of the layout's unshifted or shifted keys, by its scan code: "s" before it is Shift, "c" Ctrl, "a" AltGr,
 * "l" Caps Lock, "k" the same without a change of the state (flag 4) */
static void keys( const char *what, const char *sequence )
{
    char line[1024], *word, *next;
    BYTE state[256];
    WCHAR str[8];

    fprintf( out, "%s:", what );
    lstrcpynA( line, sequence, sizeof(line) );
    for (word = strtok_s( line, " ", &next ); word; word = strtok_s( NULL, " ", &next ))
    {
        UINT flags = 0, scan, vk;
        int i, ret;

        memset( state, 0, sizeof(state) );
        for (; *word >= 'a'; word++)
        {
            if (*word == 's') state[VK_SHIFT] = 0x80;
            if (*word == 'c' || *word == 'a') state[VK_CONTROL] = 0x80;
            if (*word == 'a') state[VK_MENU] = 0x80;
            if (*word == 'l') state[VK_CAPITAL] = 1;
            if (*word == 'k') flags = 4;
        }
        scan = strtoul( word, NULL, 16 );
        vk = MapVirtualKeyExW( scan, MAPVK_VSC_TO_VK, layout );
        state[vk] = 0x80;
        memset( str, 0, sizeof(str) );
        ret = ToUnicodeEx( vk, scan, state, str, ARRAYSIZE(str), flags, layout );
        fprintf( out, " %s=%02x>%d", word, vk, ret );
        for (i = 0; i < (ret < 0 ? 1 : ret); i++) fprintf( out, ",%04x", str[i] );
    }
    fprintf( out, "\n" );
    /* nothing is left for the next sequence */
    memset( state, 0, sizeof(state) );
    while (ToUnicodeEx( VK_SPACE, 0x39, state, str, ARRAYSIZE(str), 0, layout ) < 0) ;
}

int main( int argc, char **argv )
{
    static const WCHAR signs[] = L"*+-/.,0123456789=<>?;:#'\"()[]{}|\\_&%$!";
    static const WCHAR accents[] = { 0xb4, 0x60, 0x5e, 0xa8, 0x7e, 0xb0, 0xe9, 0xea, 'e', 'E', '@' };
    const char *name = argc > 2 ? argv[2] : "00000407";
    HKL before[32];
    int i, count, loaded = 1, active;
    UINT scan;
    char lang[9];

    if (argc < 2 || !(out = fopen( argv[1], "w" ))) return 2;
    GetDesktopWindow();
    if ((active = !strcmp( name, "-" ))) Sleep( 1000 );
    count = GetKeyboardLayoutList( 32, before );
    layout = active ? GetKeyboardLayout( 0 ) : LoadKeyboardLayoutA( name, KLF_NOTELLSHELL );
    if (active)
    {
        sprintf( lang, "%08x", HIWORD(layout) );
        name = lang;
    }
    for (i = 0; i < count; i++) if (before[i] == layout) loaded = 0;
    fprintf( out, "layout %08x\n", (UINT)(ULONG_PTR)layout );
    fprintf( out, "virtual keys:" );
    for (i = 0x02; i <= 0x35; i++) fprintf( out, " %02x=%02x", i, MapVirtualKeyExW( i, MAPVK_VSC_TO_VK, layout ) );
    fprintf( out, " 56=%02x 73=%02x\n", MapVirtualKeyExW( 0x56, MAPVK_VSC_TO_VK, layout ), MapVirtualKeyExW( 0x73, MAPVK_VSC_TO_VK, layout ) );
    fprintf( out, "scan codes of the OEM keys:" );
    for (i = 0xba; i <= 0xe2; i++) if ((scan = MapVirtualKeyExW( i, MAPVK_VK_TO_VSC, layout ))) fprintf( out, " %02x=%02x", i, scan );
    fprintf( out, "\nother keys:" );
    for (i = 0x36; i <= 0x58; i++) fprintf( out, " %02x=%02x", i, MapVirtualKeyExW( i, MAPVK_VSC_TO_VK, layout ) );
    fprintf( out, "\n" );
    fprintf( out, "keys of signs:" );
    for (i = 0; signs[i]; i++) fprintf( out, " %c=%04x", signs[i], (WORD)VkKeyScanExW( signs[i], layout ) );
    fprintf( out, "\n" );
    for (i = 0; i < ARRAYSIZE(accents); i++)
        fprintf( out, "scan of %04x: %04x\n", accents[i], (WORD)VkKeyScanExW( accents[i], layout ) );
    for (i = 0x0c; i <= 0x35; i++)
    {
        UINT vk = MapVirtualKeyExW( i, MAPVK_VSC_TO_VK, layout ), ch = MapVirtualKeyExW( vk, MAPVK_VK_TO_CHAR, layout );
        if (ch & 0x80000000) fprintf( out, "key %02x: %02x %08x\n", i, vk, ch );
    }
    /* 0d and 29 are the dead keys of a German keyboard, 1a that of a French one; 12 E, 2d X, 39 space, 0e Backspace, 01 Escape */
    for (i = 0; i < 2; i++)
    {
        const char *dead = !strcmp( name, "0000040c" ) ? "1a" : i ? "29" : "0d";
        char text[128], title[64];
        static const char *const rows[][2] =
        {
            { "e", "%s 12" }, { "shift e", "%s s12" }, { "x", "%s 2d" }, { "space", "%s 39" }, { "twice", "%s %s 12" },
            { "shifted, e", "s%s 12" }, { "the other one", "%s s%s 12" }, { "backspace", "%s 0e 12" }, { "escape", "%s 01 12" },
            { "ctrl c", "%s c2e 12" }, { "altgr e", "%s a12 12" }, { "shift", "%s 2a 12" }, { "without state", "%s k12 12" }, { "itself without state", "k%s 12" },
            { "caps, e", "l%s l12" }, { "caps, shift e", "%s ls12" }, { "caps, altgr e", "la12" }, { "caps, altgr q", "la10" }, { "caps, 1", "l02 ls02" },
        };
        int row;

        for (row = 0; row < ARRAYSIZE(rows); row++)
        {
            const char *f = rows[row][1];
            char *o = text;

            while (*f)
            {
                if (!strncmp( f, "%s", 2 )) { o += sprintf( o, "%s", dead ); f += 2; }
                else *o++ = *f++;
            }
            *o = 0;
            sprintf( title, "%s, %s", dead, rows[row][0] );
            keys( title, text );
        }
        if (!strcmp( name, "0000040c" )) break;
    }
    if (loaded && !active) UnloadKeyboardLayout( layout );
    fclose( out );
    return 0;
}

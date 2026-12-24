/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/* Streaming multi-encoding phrase matcher for file content search (B349). */
#ifndef __WEX_TEXTMATCH_H
#define __WEX_TEXTMATCH_H

#include <windows.h>
#include <stddef.h>

typedef struct textmatch TEXTMATCH;

/* Compiles needle for streaming search across UTF-8 (with or without BOM), the ANSI code page acp (pass CP_ACP to use
 * GetACP()), UTF-16LE (with or without BOM), and UTF-16BE (with BOM). Returns NULL if needle is empty or out of memory. */
TEXTMATCH *textmatch_create(const WCHAR *needle, BOOL case_sensitive, UINT acp);

/* Resets stream state so the compiled matcher can be reused for another file. */
void textmatch_reset(TEXTMATCH *tm);

/* Feeds the next chunk of file bytes. Returns TRUE as soon as a match is found.
 * Once TRUE is returned, callers may stop feeding chunks until textmatch_reset(). */
BOOL textmatch_feed(TEXTMATCH *tm, const BYTE *data, size_t len);

/* Finishes the current file, scanning any remaining trailing bytes across BOM/end boundaries.
 * Returns TRUE if a match was found anywhere in the file. */
BOOL textmatch_finish(TEXTMATCH *tm);

/* Frees all resources held by tm (safe to pass NULL). */
void textmatch_destroy(TEXTMATCH *tm);

#endif /* __WEX_TEXTMATCH_H */

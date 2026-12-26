/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
#ifndef WEX_LIVEUSER_H
#define WEX_LIVEUSER_H

/* What the live system brought to the new one under ROOT ("/target"): its files, and its account "wineuser". */
void remove_live_files(const char *root);
void remove_live_account(const char *root);
#endif

/*
 * WineExplorer Desktop Environment - startpipe.h
 * What the shell starts for other programs of its user: the app-service broker, and applications for elevated programs
 *
 * Copyright 2026 WineExplorer contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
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
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#ifndef WEXSHELL_STARTPIPE_H
#define WEXSHELL_STARTPIPE_H

/* listens on a thread of its own, unless this shell is elevated; after toast_pipe_start */
extern void start_pipe_start(void);

#endif /* WEXSHELL_STARTPIPE_H */

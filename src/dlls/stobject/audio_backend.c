/*
 * WineExplorer Desktop Environment - Audio Control Backend Implementation
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * Master volume and mute of the default playback device, through wexhost (the pulse client library: PipeWire or
 * PulseAudio), as Volume Control and the Sounds and Audio Devices applet have them.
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

#include <stdlib.h>
#include <windows.h>
#include <wexhost.h>

#include "audio_backend.h"

BOOL audio_backend_get_status(AUDIO_STATUS_INFO *info)
{
    static WEX_AUDIO_ITEM devices[16];   /* the shell's thread only */
    DWORD count = 0, i, err;

    if (!info) return FALSE;
    memset(info, 0, sizeof(*info));

    err = WexAudioList(WEX_AUDIO_PLAYBACK, devices, ARRAY_SIZE(devices), &count);
    if (err && err != ERROR_MORE_DATA) return TRUE;
    count = min(count, ARRAY_SIZE(devices));
    for (i = 0; i < count; i++)
    {
        if (!devices[i].is_default) continue;
        info->available = TRUE;
        info->volume_percent = devices[i].volume;
        info->is_muted = devices[i].mute;
        break;
    }
    return TRUE;
}

BOOL audio_backend_set_volume(int percent)
{
    return !WexAudioSetVolume(WEX_AUDIO_PLAYBACK, WEX_AUDIO_DEFAULT, max(0, min(100, percent)), WEX_AUDIO_KEEP_BALANCE);
}

BOOL audio_backend_set_mute(BOOL mute)
{
    return !WexAudioSetMute(WEX_AUDIO_PLAYBACK, WEX_AUDIO_DEFAULT, mute);
}

int audio_backend_step_volume(int delta_percent)
{
    AUDIO_STATUS_INFO st;
    int v;

    audio_backend_get_status(&st);
    if (!st.available) return 0;
    v = max(0, min(100, st.volume_percent + delta_percent));
    audio_backend_set_volume(v);
    return v;
}

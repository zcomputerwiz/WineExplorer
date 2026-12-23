/*
 * Display modes are supplied by the host, with a Wine-driver fallback.
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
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

#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include <stdlib.h>
#include <wexhost.h>
#include "resource.h"
#include "preview.h"

static WEX_DISPLAY host;
static BOOL native,dirty,applying;
static DEVMODEW modes[WEX_DISPLAY_MAX_MODES];
static WEX_DISPLAY_MODE host_modes[WEX_DISPLAY_MAX_MODES];
static int count,selected;

/* The monitors of a desktop that has several (the X11 session on several outputs). The host has no single output then,
 * and Wine's driver changes the modes. */
#define MAX_SCREENS 8
typedef struct { WCHAR device[32],name[300]; DEVMODEW mode; BOOL primary; } SCREEN;
static SCREEN screens[MAX_SCREENS];
static int screen_count,screen;

typedef struct {
    const WCHAR *device;
    DEVMODEW old_mode,new_mode;
    WEX_DISPLAY_MODE old_host,new_host;
    BOOL wine_applied;
    DWORD deadline;
    int stable;
} CHANGE;

static void label(HWND hwnd)
{
    WCHAR text[80];
    if(!count) { SetDlgItemTextW(hwnd,IDC_SET_RES_TEXT,L"No supported modes"); return; }
    swprintf(text,80,L"%lu by %lu pixels",modes[selected].dmPelsWidth,modes[selected].dmPelsHeight);
    SetDlgItemTextW(hwnd,IDC_SET_RES_TEXT,text);
}

static int compare_modes(const void *a,const void *b)
{
    const DEVMODEW *x=a,*y=b;
    if(x->dmPelsWidth!=y->dmPelsWidth) return x->dmPelsWidth<y->dmPelsWidth?-1:1;
    return x->dmPelsHeight<y->dmPelsHeight?-1:x->dmPelsHeight>y->dmPelsHeight;
}

static void refresh_screens(HWND hwnd)
{
    DISPLAY_DEVICEW adapter={sizeof(adapter)},monitor={sizeof(monitor)}; WCHAR previous[32]; int i;

    lstrcpyW(previous,screen<screen_count?screens[screen].device:L"");
    screen_count=screen=0;
    for(i=0;EnumDisplayDevicesW(NULL,i,&adapter,0) && screen_count<MAX_SCREENS;i++)
    {
        SCREEN *s=&screens[screen_count];
        if(!(adapter.StateFlags&DISPLAY_DEVICE_ATTACHED_TO_DESKTOP)) continue;
        memset(s,0,sizeof(*s)); s->mode.dmSize=sizeof(s->mode);
        if(!EnumDisplaySettingsW(adapter.DeviceName,ENUM_CURRENT_SETTINGS,&s->mode) || !s->mode.dmPelsWidth) continue;
        lstrcpyW(s->device,adapter.DeviceName);
        s->primary=!!(adapter.StateFlags&DISPLAY_DEVICE_PRIMARY_DEVICE);
        if(!EnumDisplayDevicesW(adapter.DeviceName,0,&monitor,0)) lstrcpyW(monitor.DeviceString,L"Monitor");
        swprintf(s->name,ARRAY_SIZE(s->name),L"%d. %s on %s",screen_count+1,monitor.DeviceString,adapter.DeviceString);
        if(!lstrcmpW(s->device,previous) || (!previous[0] && s->primary)) screen=screen_count;
        screen_count++;
    }
    if(native || screen_count<2) screen_count=0;

    SendDlgItemMessageW(hwnd,IDC_SET_DISPLAY_COMBO,CB_RESETCONTENT,0,0);
    for(i=0;i<screen_count;i++) SendDlgItemMessageW(hwnd,IDC_SET_DISPLAY_COMBO,CB_ADDSTRING,0,(LPARAM)screens[i].name);
    SendDlgItemMessageW(hwnd,IDC_SET_DISPLAY_COMBO,CB_SETCURSEL,screen,0);
    ShowWindow(GetDlgItem(hwnd,IDC_SET_DISPLAY_COMBO),screen_count?SW_SHOW:SW_HIDE);
    ShowWindow(GetDlgItem(hwnd,IDC_SET_DISPLAY_LBL),screen_count?SW_HIDE:SW_SHOW);
}

/* where the picture shows a monitor */
static RECT screen_rect(const RECT *rc,int index)
{
    RECT all={0},r; int i,w=rc->right-rc->left-16,h=rc->bottom-rc->top-16,cx,cy;
    double scale;
    for(i=0;i<screen_count;i++)
    {
        const DEVMODEW *m=&screens[i].mode;
        SetRect(&r,m->dmPosition.x,m->dmPosition.y,m->dmPosition.x+m->dmPelsWidth,m->dmPosition.y+m->dmPelsHeight);
        UnionRect(&all,&all,&r);
    }
    cx=max(1,all.right-all.left); cy=max(1,all.bottom-all.top);
    scale=min((double)w/cx,(double)h/cy);
    if(scale>0.09) scale=0.09;   /* small enough that one monitor does not fill the picture */
    r.left=rc->left+8+(int)((w-cx*scale)/2+(screens[index].mode.dmPosition.x-all.left)*scale);
    r.top=rc->top+8+(int)((h-cy*scale)/2+(screens[index].mode.dmPosition.y-all.top)*scale);
    r.right=r.left+(int)(screens[index].mode.dmPelsWidth*scale);
    r.bottom=r.top+(int)(screens[index].mode.dmPelsHeight*scale);
    return r;
}

BOOL settings_draw_monitors(HDC dc,const RECT *rc)
{
    RECT r=*rc; int i;
    if(!screen_count) return FALSE;
    FillRect(dc,&r,GetSysColorBrush(COLOR_BTNFACE));
    DrawEdge(dc,&r,EDGE_SUNKEN,BF_RECT);
    for(i=0;i<screen_count;i++)
    {
        HBRUSH brush=CreateSolidBrush(RGB(0,78,152)); HFONT font,old; WCHAR number[8];
        r=screen_rect(rc,i);
        FillRect(dc,&r,brush); DeleteObject(brush);
        DrawEdge(dc,&r,i==screen?EDGE_SUNKEN:EDGE_RAISED,BF_RECT);
        if(i==screen)
        {
            RECT frame=r; InflateRect(&frame,-2,-2);
            FrameRect(dc,&frame,GetSysColorBrush(COLOR_HIGHLIGHTTEXT));
        }
        font=CreateFontW(-(r.bottom-r.top)*3/5,0,0,0,FW_BOLD,0,0,0,DEFAULT_CHARSET,0,0,ANTIALIASED_QUALITY,0,L"Arial");
        old=SelectObject(dc,font); SetBkMode(dc,TRANSPARENT); SetTextColor(dc,RGB(255,255,255));
        swprintf(number,ARRAY_SIZE(number),L"%d",i+1);
        DrawTextW(dc,number,-1,&r,DT_CENTER|DT_VCENTER|DT_SINGLELINE);
        SelectObject(dc,old); DeleteObject(font);
    }
    return TRUE;
}

static void refresh(HWND hwnd);

/* another monitor: a mode chosen for the one before and not applied is dropped */
static void select_screen(HWND hwnd,int index)
{
    if(index<0 || index>=screen_count || index==screen) return;
    screen=index; dirty=FALSE;
    refresh(hwnd);
    SendMessageW(GetParent(hwnd),PSM_UNCHANGED,(WPARAM)hwnd,0);
}

void settings_click_monitor(HWND page,const RECT *rc,POINT pt)
{
    int i;
    for(i=0;i<screen_count;i++)
    {
        RECT r=screen_rect(rc,i);
        if(PtInRect(&r,pt)) { select_screen(page,i); return; }
    }
}

static void refresh(HWND hwnd)
{
    const WCHAR *device;
    DEVMODEW current={0},mode={0}; int i,j;
    WCHAR name[128]; PREVIEW_DATA preview;
    current.dmSize=mode.dmSize=sizeof(mode);
    native=!WexDisplayGet(&host);
    refresh_screens(hwnd);
    device=screen_count?screens[screen].device:NULL;
    EnumDisplaySettingsW(device,ENUM_CURRENT_SETTINGS,&current);
    count=selected=0;
    if(native)
    {
        for(i=0;i<host.count && count<WEX_DISPLAY_MAX_MODES;i++)
        {
            for(j=0;j<count;j++)
                if(modes[j].dmPelsWidth==host.modes[i].width && modes[j].dmPelsHeight==host.modes[i].height) break;
            if(j<count) continue;
            mode=current; mode.dmPelsWidth=host.modes[i].width; mode.dmPelsHeight=host.modes[i].height;
            mode.dmFields=DM_PELSWIDTH|DM_PELSHEIGHT|DM_BITSPERPEL;
            modes[count++]=mode;
        }
        swprintf(name,128,L"1. %hs",host.output);
    }
    else
    {
        for(i=0;EnumDisplaySettingsW(device,i,&mode);i++)
        {
            if(mode.dmBitsPerPel!=current.dmBitsPerPel || ChangeDisplaySettingsExW(device,&mode,NULL,CDS_TEST,NULL)) continue;
            for(j=0;j<count;j++)
                if(modes[j].dmPelsWidth==mode.dmPelsWidth && modes[j].dmPelsHeight==mode.dmPelsHeight) break;
            if(j==count && count<WEX_DISPLAY_MAX_MODES) modes[count++]=mode;
        }
        lstrcpyW(name,L"1. Wine display");
    }
    qsort(modes,count,sizeof(*modes),compare_modes);
    for(i=0;i<count;i++)
    {
        if(modes[i].dmPelsWidth==current.dmPelsWidth && modes[i].dmPelsHeight==current.dmPelsHeight) selected=i;
        if(native)
        {
            DWORD best=0xffffffff;
            for(j=0;j<host.count;j++)
            {
                DWORD distance=abs((int)host.modes[j].refresh-60000);
                if(host.modes[j].width!=modes[i].dmPelsWidth || host.modes[j].height!=modes[i].dmPelsHeight) continue;
                if(!memcmp(&host.current,&host.modes[j],sizeof(host.current))) distance=0;
                if(distance<best) { host_modes[i]=host.modes[j]; best=distance; }
            }
        }
    }
    SetDlgItemTextW(hwnd,IDC_SET_DISPLAY_LBL,name);
    SendDlgItemMessageW(hwnd,IDC_SET_RES_SLIDER,TBM_SETRANGE,TRUE,MAKELONG(0,max(0,count-1)));
    SendDlgItemMessageW(hwnd,IDC_SET_RES_SLIDER,TBM_SETPOS,TRUE,selected);
    EnableWindow(GetDlgItem(hwnd,IDC_SET_RES_SLIDER),count>1);
    SendDlgItemMessageW(hwnd,IDC_SET_BPP_COMBO,CB_RESETCONTENT,0,0);
    swprintf(name,128,L"%s (%lu bit)",current.dmBitsPerPel==32?L"Highest":L"Current",current.dmBitsPerPel);
    SendDlgItemMessageW(hwnd,IDC_SET_BPP_COMBO,CB_ADDSTRING,0,(LPARAM)name);
    SendDlgItemMessageW(hwnd,IDC_SET_BPP_COMBO,CB_SETCURSEL,0,0);
    EnableWindow(GetDlgItem(hwnd,IDC_SET_BPP_COMBO),FALSE);
    preview_init_data(&preview); preview_update(GetDlgItem(hwnd,IDC_SET_MONITOR_IMG),&preview);
    label(hwnd);
}

/* Pump messages while Wine updates its virtual source and the shell redraws.
 * The confirmation timer does not exist until this phase completes. */
static INT_PTR CALLBACK wait_proc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp)
{
    CHANGE *change=(CHANGE *)GetWindowLongPtrW(hwnd,DWLP_USER);
    if(msg==WM_INITDIALOG)
    {
        change=(CHANGE *)lp; SetWindowLongPtrW(hwnd,DWLP_USER,lp);
        change->deadline=GetTickCount()+10000; SetTimer(hwnd,1,100,NULL); return TRUE;
    }
    if(msg==WM_TIMER)
    {
        RECT desktop,tray; HWND bar=FindWindowW(L"Shell_TrayWnd",NULL); DWORD_PTR pong;
        if(change->device)
        {
            DEVMODEW now={0}; now.dmSize=sizeof(now);
            if(!change->wine_applied)
                change->wine_applied=ChangeDisplaySettingsExW(change->device,&change->new_mode,NULL,0,NULL)==DISP_CHANGE_SUCCESSFUL;
            if(change->wine_applied && EnumDisplaySettingsW(change->device,ENUM_CURRENT_SETTINGS,&now) &&
               now.dmPelsWidth==change->new_mode.dmPelsWidth && now.dmPelsHeight==change->new_mode.dmPelsHeight &&
               SendMessageTimeoutW(GetDesktopWindow(),WM_NULL,0,0,SMTO_ABORTIFHUNG,200,&pong))
            { if(++change->stable==2) EndDialog(hwnd,IDYES); }
            else change->stable=0;
            if((int)(GetTickCount()-change->deadline)>=0) EndDialog(hwnd,IDNO);
            return TRUE;
        }
        if(!change->wine_applied)
            change->wine_applied=ChangeDisplaySettingsExW(NULL,&change->new_mode,NULL,0,NULL)==DISP_CHANGE_SUCCESSFUL;
        GetWindowRect(GetDesktopWindow(),&desktop); GetWindowRect(bar,&tray);
        if(change->wine_applied && GetSystemMetrics(SM_CXSCREEN)==change->new_mode.dmPelsWidth &&
           GetSystemMetrics(SM_CYSCREEN)==change->new_mode.dmPelsHeight &&
           desktop.right-desktop.left==change->new_mode.dmPelsWidth &&
           desktop.bottom-desktop.top==change->new_mode.dmPelsHeight &&
           (!bar || tray.right-tray.left==change->new_mode.dmPelsWidth) &&
           SendMessageTimeoutW(GetDesktopWindow(),WM_NULL,0,0,SMTO_ABORTIFHUNG,200,&pong))
        {
            if(++change->stable==2)
            {
                RedrawWindow(GetDesktopWindow(),NULL,NULL,RDW_INVALIDATE|RDW_ALLCHILDREN|RDW_UPDATENOW);
                if(bar) RedrawWindow(bar,NULL,NULL,RDW_INVALIDATE|RDW_ALLCHILDREN|RDW_UPDATENOW);
                EndDialog(hwnd,IDYES);
            }
        }
        else change->stable=0;
        if((int)(GetTickCount()-change->deadline)>=0) EndDialog(hwnd,IDNO);
        return TRUE;
    }
    if(msg==WM_CLOSE || (msg==WM_COMMAND && LOWORD(wp)==IDCANCEL)) { EndDialog(hwnd,IDNO); return TRUE; }
    if(msg==WM_DESTROY) KillTimer(hwnd,1);
    return FALSE;
}

static INT_PTR CALLBACK confirm_proc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp)
{
    if(msg==WM_INITDIALOG) { SetWindowLongPtrW(hwnd,DWLP_USER,GetTickCount()+15000); SetTimer(hwnd,1,200,NULL); return TRUE; }
    if(msg==WM_TIMER)
    {
        int remaining=(int)((DWORD)GetWindowLongPtrW(hwnd,DWLP_USER)-GetTickCount()); WCHAR text[256];
        if(remaining<=0) EndDialog(hwnd,IDNO);
        else { swprintf(text,256,L"Your desktop has been reconfigured. Do you want to keep these settings?\n\nReverting in %d seconds",(remaining+999)/1000); SetDlgItemTextW(hwnd,IDC_CONFIRM_TEXT,text); }
        return TRUE;
    }
    if(msg==WM_COMMAND && (LOWORD(wp)==IDYES || LOWORD(wp)==IDNO || LOWORD(wp)==IDCANCEL))
    { EndDialog(hwnd,LOWORD(wp)==IDYES?IDYES:IDNO); return TRUE; }
    if(msg==WM_CLOSE) { EndDialog(hwnd,IDNO); return TRUE; }
    if(msg==WM_DESTROY) KillTimer(hwnd,1);
    return FALSE;
}

/* The mode from before the change. After a change of the host's mode Wine knows it only when the host's event has come, and
 * refuses the size until then. */
static BOOL restore_mode(DEVMODEW *mode,DWORD flags)
{
    DWORD deadline=GetTickCount()+5000; MSG msg;

    while(ChangeDisplaySettingsExW(NULL,mode,NULL,flags,NULL)!=DISP_CHANGE_SUCCESSFUL)
    {
        if((int)(GetTickCount()-deadline)>=0) return FALSE;
        MsgWaitForMultipleObjects(0,NULL,FALSE,100,QS_SENDMESSAGE);
        PeekMessageW(&msg,NULL,0,0,PM_NOREMOVE); /* handles sent messages only */
    }
    return TRUE;
}

/* one of several monitors; the others can have moved with it, so all of them go back */
static BOOL apply_screen(HWND hwnd)
{
    CHANGE change={0}; SCREEN old[MAX_SCREENS]; int i,old_count=screen_count; BOOL restored=TRUE; INT_PTR ready,keep=IDNO;
    HINSTANCE instance=GetModuleHandleW(L"desk.cpl"); WCHAR device[32];

    memcpy(old,screens,sizeof(old)); lstrcpyW(device,screens[screen].device);
    change.device=device; change.new_mode=modes[selected];
    if(screens[screen].mode.dmPelsWidth==change.new_mode.dmPelsWidth && screens[screen].mode.dmPelsHeight==change.new_mode.dmPelsHeight)
        return TRUE;
    change.new_mode.dmPosition=screens[screen].mode.dmPosition;
    change.new_mode.dmFields=DM_PELSWIDTH|DM_PELSHEIGHT|DM_BITSPERPEL|DM_POSITION;
    ready=DialogBoxParamW(instance,MAKEINTRESOURCEW(IDD_WAITSETTINGS),hwnd,wait_proc,(LPARAM)&change);
    if(ready==IDYES) keep=DialogBoxParamW(instance,MAKEINTRESOURCEW(IDD_CONFIRMSETTINGS),hwnd,confirm_proc,0);
    if(keep==IDYES)
    {
        DWORD err;
        refresh(hwnd);
        for(i=0;i<screen_count;i++)
            ChangeDisplaySettingsExW(screens[i].device,&screens[i].mode,NULL,CDS_UPDATEREGISTRY|CDS_NORESET,NULL);
        if((err=WexDisplaySaveLayout()))
            MessageBoxW(hwnd,L"The settings are in use, but they could not be saved for the next logon.",L"Display Properties",MB_OK|MB_ICONEXCLAMATION);
        return TRUE;
    }
    for(i=0;i<old_count;i++)
        if(ChangeDisplaySettingsExW(old[i].device,&old[i].mode,NULL,CDS_UPDATEREGISTRY|CDS_NORESET,NULL)) restored=FALSE;
    if(ChangeDisplaySettingsExW(NULL,NULL,NULL,0,NULL)) restored=FALSE;
    refresh(hwnd);
    if(!restored) MessageBoxW(hwnd,L"The previous display mode could not be restored.",L"Display Properties",MB_OK|MB_ICONEXCLAMATION);
    return ready==IDYES && restored;
}

static BOOL apply(HWND hwnd)
{
    CHANGE change={0}; WEX_DISPLAY before; INT_PTR ready,keep=IDNO; BOOL restored=TRUE;
    HINSTANCE instance=GetModuleHandleW(L"desk.cpl");
    if(!count) return FALSE;
    if(screen_count) return apply_screen(hwnd);
    change.old_mode.dmSize=sizeof(DEVMODEW);
    if(!EnumDisplaySettingsW(NULL,ENUM_CURRENT_SETTINGS,&change.old_mode)) return FALSE;
    change.new_mode=modes[selected];
    if(change.old_mode.dmPelsWidth==change.new_mode.dmPelsWidth && change.old_mode.dmPelsHeight==change.new_mode.dmPelsHeight) return TRUE;
    if(native)
    {
        if(WexDisplayGet(&before)) return FALSE;
        change.old_host=before.current; change.new_host=host_modes[selected];
        if(WexDisplaySet(&change.new_host,FALSE))
        { WexDisplaySet(&change.old_host,FALSE); return FALSE; }
    }
    ready=DialogBoxParamW(instance,MAKEINTRESOURCEW(IDD_WAITSETTINGS),hwnd,wait_proc,(LPARAM)&change);
    if(ready==IDYES) keep=DialogBoxParamW(instance,MAKEINTRESOURCEW(IDD_CONFIRMSETTINGS),hwnd,confirm_proc,0);
    if(keep==IDYES)
    {
        if(ChangeDisplaySettingsExW(NULL,&change.new_mode,NULL,CDS_UPDATEREGISTRY|CDS_NORESET,NULL)==DISP_CHANGE_SUCCESSFUL &&
           (!native || !WexDisplaySet(&change.new_host,TRUE)))
        { refresh(hwnd); return TRUE; }
    }
    if(native && WexDisplaySet(&change.old_host,FALSE)) restored=FALSE;
    if(!restore_mode(&change.old_mode,keep==IDYES?CDS_UPDATEREGISTRY:0)) restored=FALSE;
    refresh(hwnd);
    if(!restored) MessageBoxW(hwnd,L"The previous display mode could not be restored.",L"Display Properties",MB_OK|MB_ICONEXCLAMATION);
    return ready==IDYES && keep!=IDYES && restored;
}

/* a monitor came or went: the message is for top-level windows, and the property sheet does not pass it on */
static LRESULT CALLBACK sheet_proc(HWND sheet,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR page)
{
    if(msg==WM_DISPLAYCHANGE) PostMessageW((HWND)page,WM_DISPLAYCHANGE,wp,lp);
    if(msg==WM_NCDESTROY) RemoveWindowSubclass(sheet,sheet_proc,id);
    return DefSubclassProc(sheet,msg,wp,lp);
}

INT_PTR CALLBACK settings_page_proc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp)
{
    switch(msg)
    {
    case WM_INITDIALOG:
        dirty=FALSE; refresh(hwnd); SetWindowSubclass(GetParent(hwnd),sheet_proc,1,(DWORD_PTR)hwnd); return TRUE;
    case WM_DESTROY: RemoveWindowSubclass(GetParent(hwnd),sheet_proc,1); break;
    case WM_DISPLAYCHANGE: /* from sheet_proc; not while a change waits for its answer (it is refreshed then) */
        if(!applying)
        {
            DWORD old=screen_count;
            if(!dirty) refresh(hwnd);
            else { refresh_screens(hwnd); if(old!=screen_count) { dirty=FALSE; refresh(hwnd); SendMessageW(GetParent(hwnd),PSM_UNCHANGED,(WPARAM)hwnd,0); } }
        }
        return TRUE;
    case WM_COMMAND:
        if(LOWORD(wp)==IDC_SET_DISPLAY_COMBO && HIWORD(wp)==CBN_SELCHANGE)
        { select_screen(hwnd,SendMessageW((HWND)lp,CB_GETCURSEL,0,0)); return TRUE; }
        if(LOWORD(wp)==IDC_SET_ADVANCED)
        {
            MessageBoxW(hwnd,L"The adapter, monitor, color management and troubleshooting settings do not apply here: the "
                        L"graphics driver and the compositor of this system decide them. The color quality is the one the "
                        L"system uses, and only the screen resolution can be changed.",
                        L"Display Properties",MB_OK|MB_ICONINFORMATION);
            return TRUE;
        }
        break;
    case WM_HSCROLL:
        if((HWND)lp==GetDlgItem(hwnd,IDC_SET_RES_SLIDER))
        { selected=SendDlgItemMessageW(hwnd,IDC_SET_RES_SLIDER,TBM_GETPOS,0,0); label(hwnd); dirty=TRUE; SendMessageW(GetParent(hwnd),PSM_CHANGED,(WPARAM)hwnd,0); }
        return TRUE;
    case WM_NOTIFY:
        if(((NMHDR *)lp)->code==PSN_SETACTIVE && !dirty) { refresh(hwnd); return TRUE; }
        if(((NMHDR *)lp)->code==PSN_APPLY && dirty)
        {
            BOOL applied;
            applying=TRUE; applied=apply(hwnd); applying=FALSE;
            if(applied) dirty=FALSE;
            else
            {
                MessageBoxW(hwnd,L"The selected display mode could not be applied.",L"Display Properties",MB_OK|MB_ICONEXCLAMATION);
                SetWindowLongPtrW(hwnd,DWLP_MSGRESULT,PSNRET_INVALID_NOCHANGEPAGE);
            }
            return TRUE;
        }
    }
    return FALSE;
}

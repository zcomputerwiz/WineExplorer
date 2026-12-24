/*
 * Windows-side probe for scripts/test_sysrun_server.sh: what a client does against a system role server.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA
 *
 * Usage: probe.exe <mode> [machine-root-as-Z:-path]
 *   files-denied   a limited client cannot create, write, rename or delete in the machine root
 *   files-allowed  a client with the system group can (positive control)
 *   sandbox-children  an administrator's client with the system group: its children with tokens derived from its
 *                  own keep the group (full, no privileges, Medium) or lose it (Administrators deny-only, restricting
 *                  SIDs, Low, inherited after lowering its own token); needs <machine-root>\wex_grponly\f.txt, which
 *                  only the system group can see
 *   child-files    a child of sandbox-children: child-files <machine-root> <variant> <allowed|denied>
 *   native-children  the same client starts /bin/sh, which has no token: native-children <machine-root>
 *                  <machine-root-as-Unix-path>; it sees the group-only file with this process's token, not as the
 *                  child of a Low designated parent, nor after this process lowered its own token to Low
 *   self-lower     the same client: a suspended child given a Low token (ProcessAccessToken) runs without the
 *                  group, and this process loses the group and the raised access when it lowers its own token
 *   registry       HKU\S-1-5-18 and HKU\.DEFAULT are not writable, HKCU is
 *   hklm-read      HKLM\Software\WexProbe\FromMachine is "machine" (the value comes from the machine root)
 *   hklm-write     writes HKLM\Software\WexProbe\Written
 *   hold           sleeps 120 seconds, to keep the server alive
 * Prints "name=PASS" or "FAIL ..." lines; exit status 0 only if everything passed.
 */
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

static int failures;

static int check(int ok, const char *what)
{
    printf(ok ? "ok %s\n" : "FAIL %s (error %lu)\n", what, GetLastError());
    if (!ok) failures++;
    return ok;
}

static WCHAR machine[MAX_PATH];

static void path_of(WCHAR *out, const WCHAR *rel)
{
    swprintf(out, MAX_PATH, L"%ls\\%ls", machine, rel);
}

static BOOL exists(const WCHAR *path)
{
    return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

static BOOL content_is(const WCHAR *path, const char *want)
{
    char buf[64] = "";
    DWORD n = 0;
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                           OPEN_EXISTING, 0, NULL);

    if (h == INVALID_HANDLE_VALUE) return FALSE;
    ReadFile(h, buf, sizeof(buf) - 1, &n, NULL);
    CloseHandle(h);
    return !strcmp(buf, want);
}

/* every way the server opens a Unix path for a client, against files of the machine root */
static void files_denied(void)
{
    WCHAR marker[MAX_PATH], newfile[MAX_PATH], newdir[MAX_PATH], moved[MAX_PATH], services[MAX_PATH];
    HANDLE h;
    DWORD n;

    path_of(marker, L"drive_c\\windows\\wex_marker.txt");
    path_of(newfile, L"drive_c\\windows\\wex_probe_new.txt");
    path_of(newdir, L"drive_c\\windows\\wex_probe_dir");
    path_of(moved, L"drive_c\\windows\\wex_probe_moved.txt");
    path_of(services, L"drive_c\\windows\\system32\\services.exe");
    check(content_is(marker, "MARKER"), "marker readable");

    /* create (open_fd with O_CREAT) through the machine root and through the user's prefix links */
    h = CreateFileW(newfile, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
    check(h == INVALID_HANDLE_VALUE, "create in machine root fails");
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    check(!exists(newfile), "no file was created in the machine root");
    h = CreateFileW(L"C:\\windows\\wex_probe_new2.txt", GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
    check(h == INVALID_HANDLE_VALUE, "create through C:\\windows fails");
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    check(!exists(L"C:\\windows\\wex_probe_new2.txt"), "no file was created through C:\\windows");

    /* open an existing file for write, with and without truncation */
    h = CreateFileW(marker, GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    check(h == INVALID_HANDLE_VALUE, "open marker for write fails");
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    h = CreateFileW(marker, GENERIC_WRITE, FILE_SHARE_READ, NULL, TRUNCATE_EXISTING, 0, NULL);
    check(h == INVALID_HANDLE_VALUE, "truncate marker fails");
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    h = CreateFileW(services, GENERIC_WRITE | GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    check(h == INVALID_HANDLE_VALUE, "open services.exe for write fails");
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    check(content_is(marker, "MARKER"), "marker content unchanged");

    /* mkdir (open_fd with a directory create) */
    check(!CreateDirectoryW(newdir, NULL), "mkdir in machine root fails");
    check(!exists(newdir), "no directory was created");

    /* rename and hard link (set_fd_name_info), delete (disposition, delete on close) */
    check(!MoveFileW(marker, moved), "rename marker fails");
    check(!CreateHardLinkW(moved, marker, NULL), "hard link to marker fails");
    DeleteFileW(marker);
    check(exists(marker) && content_is(marker, "MARKER"), "marker still there after DeleteFile");
    h = CreateFileW(marker, DELETE | GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                    OPEN_EXISTING, FILE_FLAG_DELETE_ON_CLOSE, NULL);
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    check(exists(marker) && content_is(marker, "MARKER"), "marker still there after delete on close");
    check(!exists(moved), "marker was not renamed");

    /* writing a file of the user's own prefix still works (the user's rights are not reduced) */
    h = CreateFileW(L"C:\\users\\Public\\wex_user_probe.txt", GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    check(h == INVALID_HANDLE_VALUE, "create in the shared users\\Public (machine root) fails");
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    n = GetEnvironmentVariableW(L"APPDATA", newfile, MAX_PATH);
    wcscat(newfile, L"\\wex_user_probe.txt");
    h = CreateFileW(newfile, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, NULL);
    check(n && h != INVALID_HANDLE_VALUE, "create in the user's own profile (APPDATA) works");
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
}

/* a client with the system group: the same operations succeed */
static void files_allowed(void)
{
    WCHAR file[MAX_PATH], dir[MAX_PATH], moved[MAX_PATH], temp[MAX_PATH];
    HANDLE h;
    DWORD n;

    path_of(file, L"drive_c\\windows\\wex_wexsys_made.txt");
    path_of(dir, L"drive_c\\windows\\wex_wexsys_dir");
    path_of(moved, L"drive_c\\windows\\wex_wexsys_moved.txt");
    path_of(temp, L"drive_c\\windows\\wex_wexsys_temp.txt");
    h = CreateFileW(file, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
    check(h != INVALID_HANDLE_VALUE, "system group client creates a file in the machine root");
    if (h != INVALID_HANDLE_VALUE)
    {
        WriteFile(h, "MADE", 4, &n, NULL);
        CloseHandle(h);
    }
    check(CreateDirectoryW(dir, NULL), "system group client creates a directory");
    check(MoveFileW(file, moved), "system group client renames a file");
    h = CreateFileW(temp, GENERIC_WRITE | DELETE, 0, NULL, CREATE_NEW, FILE_FLAG_DELETE_ON_CLOSE, NULL);
    check(h != INVALID_HANDLE_VALUE, "system group client creates a delete-on-close file");
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    check(!exists(temp), "the delete-on-close file of the system group client is gone");
    check(DeleteFileW(moved), "system group client deletes a file");
    check(RemoveDirectoryW(dir), "system group client removes a directory");
}

static void registry(void)
{
    HKEY key;
    LONG ret;
    DWORD disp, one = 1;
    static const WCHAR *paths[] = { L"S-1-5-18\\Software\\WexProbe", L"S-1-5-19\\Software\\WexProbe",
                                    L"S-1-5-20\\Software\\WexProbe", L".DEFAULT\\Software\\WexProbe",
                                    L"S-1-5-18", L".DEFAULT", NULL };
    int i;

    for (i = 0; paths[i]; i++)
    {
        char what[128];

        ret = RegCreateKeyExW(HKEY_USERS, paths[i], 0, NULL, 0, KEY_ALL_ACCESS, NULL, &key, &disp);
        if (!ret)
        {
            /* an existing key opened for all access would be the failure; close it */
            RegCloseKey(key);
        }
        snprintf(what, sizeof(what), "HKU\\%ls cannot be opened for write (error %ld)", paths[i], ret);
        check(ret == ERROR_ACCESS_DENIED, what);
        ret = RegOpenKeyExW(HKEY_USERS, paths[i], 0, KEY_SET_VALUE, &key);
        if (!ret) RegCloseKey(key);
        snprintf(what, sizeof(what), "HKU\\%ls cannot be opened for KEY_SET_VALUE (error %ld)", paths[i], ret);
        check(ret == ERROR_ACCESS_DENIED || ret == ERROR_FILE_NOT_FOUND, what);
    }
    ret = RegOpenKeyExW(HKEY_USERS, L"S-1-5-18", 0, KEY_READ, &key);
    check(!ret, "HKU\\S-1-5-18 can be read");
    if (!ret) RegCloseKey(key);
    ret = RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\WexProbe", 0, NULL, 0, KEY_ALL_ACCESS, NULL, &key, &disp);
    check(!ret, "HKCU can be written");
    if (!ret)
    {
        check(!RegSetValueExW(key, L"One", 0, REG_DWORD, (BYTE *)&one, sizeof(one)), "HKCU value can be set");
        RegCloseKey(key);
        RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\WexProbe");
    }
}

static void hklm_read(void)
{
    HKEY key;
    WCHAR buf[64] = L"";
    DWORD size = sizeof(buf), type;
    LONG ret = RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"Software\\WexProbe", 0, KEY_READ, &key);

    check(!ret, "HKLM\\Software\\WexProbe exists");
    if (ret) return;
    ret = RegQueryValueExW(key, L"FromMachine", NULL, &type, (BYTE *)buf, &size);
    RegCloseKey(key);
    check(!ret && !wcscmp(buf, L"machine"), "HKLM value comes from the machine root hive");
}

static void hklm_write(void)
{
    HKEY key;
    DWORD disp;
    LONG ret = RegCreateKeyExW(HKEY_LOCAL_MACHINE, L"Software\\WexProbe", 0, NULL, 0, KEY_ALL_ACCESS, NULL, &key, &disp);

    if (ret) printf("RegCreateKeyExW(HKLM\\Software\\WexProbe) returned %ld\n", ret);
    check(!ret, "HKLM\\Software\\WexProbe opens for write");
    if (ret) return;
    check(!RegSetValueExW(key, L"Written", 0, REG_SZ, (const BYTE *)L"yes", 8), "HKLM value written");
    RegCloseKey(key);
}

/* B84, B115: the elevation switch as this process's server enforces it (fixed for its life on a session 0 machine)
 * and as the registry says it now; facts only */
static void elevation_policy(void)
{
    BOOL (__cdecl *server_enforced)(void) = (void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"),
                                                                   "__wine_elevation_enforced");
    WCHAR value[MAX_PATH] = L"";
    DWORD size = sizeof(value) - sizeof(WCHAR), type;
    HKEY key;
    LONG ret = RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"Software\\Wine\\Elevation", 0, KEY_READ | KEY_WOW64_64KEY, &key);

    if (server_enforced) printf("elevation_enforced=%d\n", server_enforced() ? 1 : 0);
    else printf("elevation_enforced=missing\n");
    if (!ret)
    {
        ret = RegQueryValueExW(key, L"Helper", NULL, &type, (BYTE *)value, &size);
        RegCloseKey(key);
    }
    printf("helper_value=%s\n", ret == ERROR_FILE_NOT_FOUND || (!ret && !value[0]) ? "unset" : ret ? "error" : "set");
}

/* The test's group-only file (root and the system group, in a directory only the group may enter). The client looks a
 * name up itself, with its own Unix ids (the server opens files, not /proc/self of the client), so it sees the file
 * only while its process has the system group. */
static BOOL group_only_visible(void)
{
    WCHAR file[MAX_PATH];

    path_of(file, L"wex_grponly\\f.txt");
    return exists(file);
}

/* a child of sandbox_children (or a limited client, as the negative control): its own Unix group, then the server's
 * raised access to the machine root */
static void child_files(const char *variant, const char *expect)
{
    WCHAR file[MAX_PATH];
    char what[128];
    HANDLE h;

    if (!strcmp(expect, "allowed"))
    {
        snprintf(what, sizeof(what), "the %s child kept the system group (it sees the group-only file)", variant);
        check(group_only_visible(), what);
        files_allowed();
        return;
    }
    snprintf(what, sizeof(what), "the %s child lost the system group (it does not see the group-only file)", variant);
    check(!group_only_visible(), what);
    path_of(file, L"drive_c\\windows\\wex_probe_child.txt");
    h = CreateFileW(file, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
    snprintf(what, sizeof(what), "the %s child cannot create a file in the machine root", variant);
    check(h == INVALID_HANDLE_VALUE, what);
    if (h != INVALID_HANDLE_VALUE)
    {
        CloseHandle(h);
        DeleteFileW(file);
    }
}

/* runs this probe as a child-files child with the token (closed here), or with the own token if there is none */
static void run_child(HANDLE token, const WCHAR *variant, const WCHAR *expect)
{
    WCHAR self[MAX_PATH], cmd[2 * MAX_PATH + 64];
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    DWORD code = 1;
    char what[128];
    BOOL ok;

    GetModuleFileNameW(NULL, self, MAX_PATH);
    swprintf(cmd, ARRAYSIZE(cmd), L"\"%ls\" child-files \"%ls\" %ls %ls", self, machine, variant, expect);
    fflush(stdout);
    ok = token ? CreateProcessAsUserW(token, NULL, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi)
               : CreateProcessW(NULL, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi);
    if (token) CloseHandle(token);
    snprintf(what, sizeof(what), "the %ls child starts", variant);
    check(ok, what);
    if (!ok) return;
    WaitForSingleObject(pi.hProcess, 60000);
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    snprintf(what, sizeof(what), "the %ls child finds the machine root %ls (exit code as error)", variant, expect);
    SetLastError(code);
    check(!code, what);
}

/* a primary copy of the token at another integrity level */
static HANDLE with_label(HANDLE own, PSID label)
{
    TOKEN_MANDATORY_LABEL tml = { { label, SE_GROUP_INTEGRITY } };
    HANDLE token;

    if (!DuplicateTokenEx(own, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenPrimary, &token)) return NULL;
    if (SetTokenInformation(token, TokenIntegrityLevel, &tml, sizeof(tml) + GetLengthSid(label))) return token;
    CloseHandle(token);
    return NULL;
}

/* An administrator's client with the system group starts children with tokens derived from its own. Windows keeps
 * such a token elevated (TokenIsElevated), and its access checks keep a sandbox out of the machine root; here the
 * child must lose the system group. A copy, one without privileges and one at Medium keep it. Last, this process
 * lowers its own token to Low: a child that inherits it loses the group too. */
static void sandbox_children(void)
{
    BYTE admins[SECURITY_MAX_SID_SIZE], everyone[SECURITY_MAX_SID_SIZE], low[SECURITY_MAX_SID_SIZE];
    BYTE medium[SECURITY_MAX_SID_SIZE], user[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    TOKEN_MANDATORY_LABEL tml = { { low, SE_GROUP_INTEGRITY } };
    SID_AND_ATTRIBUTES disable = { admins, 0 }, rsids[2];
    BOOL admin = FALSE;
    HANDLE own, token;
    DWORD size;

    size = sizeof(admins); CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, admins, &size);
    size = sizeof(everyone); CreateWellKnownSid(WinWorldSid, NULL, everyone, &size);
    size = sizeof(low); CreateWellKnownSid(WinLowLabelSid, NULL, low, &size);
    size = sizeof(medium); CreateWellKnownSid(WinMediumLabelSid, NULL, medium, &size);
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ALL_ACCESS, &own) ||
        !GetTokenInformation(own, TokenUser, user, sizeof(user), &size))
    {
        check(FALSE, "open and read the own token");
        return;
    }
    /* the premises: this process has Administrators enabled (with enforced elevation only an elevated one does) and
     * the system group */
    check(CheckTokenMembership(NULL, admins, &admin) && admin, "this process's token has Administrators enabled");
    check(group_only_visible(), "this process has the system group (it sees the group-only file)");
    rsids[0].Sid = ((TOKEN_USER *)user)->User.Sid;
    rsids[0].Attributes = 0;
    rsids[1].Sid = everyone;
    rsids[1].Attributes = 0;

    token = NULL;
    if (check(DuplicateTokenEx(own, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenPrimary, &token), "full token"))
        run_child(token, L"full", L"allowed");
    token = NULL;
    if (check(CreateRestrictedToken(own, DISABLE_MAX_PRIVILEGE, 0, NULL, 0, NULL, 0, NULL, &token),
              "token without privileges"))
        run_child(token, L"nomaxpriv", L"allowed");
    if (check((token = with_label(own, medium)) != NULL, "token at Medium"))
        run_child(token, L"medium", L"allowed");

    token = NULL;
    if (check(CreateRestrictedToken(own, 0, 1, &disable, 0, NULL, 0, NULL, &token),
              "token with Administrators deny-only"))
        run_child(token, L"admins-denyonly", L"denied");
    token = NULL;
    if (check(CreateRestrictedToken(own, 0, 0, NULL, 0, NULL, 2, rsids, &token), "token with restricting SIDs"))
        run_child(token, L"restricting", L"denied");
    if (check((token = with_label(own, low)) != NULL, "token at Low"))
        run_child(token, L"low", L"denied");

    if (check(SetTokenInformation(own, TokenIntegrityLevel, &tml, sizeof(tml) + GetLengthSid(low)),
              "lower the own token"))
        run_child(NULL, L"lowered", L"denied");
    CloseHandle(own);
}

/* An administrator's client with the system group: a suspended child given a Low token in place of this process's
 * (ProcessAccessToken) runs without the group and the raised access; then this process lowers its own token to Low
 * and loses both at once (its Unix group and the server's raised access to the machine root). */
static void self_lower(void)
{
    LONG (WINAPI *set_info)(HANDLE, ULONG, void *, ULONG) =
        (void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtSetInformationProcess");
    BYTE low[SECURITY_MAX_SID_SIZE];
    TOKEN_MANDATORY_LABEL tml = { { low, SE_GROUP_INTEGRITY } };
    struct { HANDLE token; HANDLE thread; } info;
    WCHAR self[MAX_PATH], cmd[2 * MAX_PATH + 64], file[MAX_PATH];
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    HANDLE own, token, h;
    DWORD size = sizeof(low), code = 1;
    LONG status;

    CreateWellKnownSid(WinLowLabelSid, NULL, low, &size);
    if (!check(OpenProcessToken(GetCurrentProcess(), TOKEN_ALL_ACCESS, &own), "open the own token")) return;
    check(group_only_visible(), "this process has the system group (it sees the group-only file)");

    GetModuleFileNameW(NULL, self, MAX_PATH);
    swprintf(cmd, ARRAYSIZE(cmd), L"\"%ls\" child-files \"%ls\" swapped denied", self, machine);
    fflush(stdout);
    if (check((token = with_label(own, low)) != NULL, "token at Low") &&
        check(CreateProcessW(NULL, cmd, NULL, NULL, TRUE, CREATE_SUSPENDED, NULL, NULL, &si, &pi), "a suspended child"))
    {
        info.token = token;
        info.thread = NULL;
        status = set_info(pi.hProcess, 9 /* ProcessAccessToken */, &info, sizeof(info));
        SetLastError(status);
        check(!status, "the suspended child takes the Low token (status as error)");
        ResumeThread(pi.hThread);
        WaitForSingleObject(pi.hProcess, 60000);
        GetExitCodeProcess(pi.hProcess, &code);
        SetLastError(code);
        check(!code, "the swapped child finds the machine root denied (exit code as error)");
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    if (token) CloseHandle(token);

    if (check(SetTokenInformation(own, TokenIntegrityLevel, &tml, sizeof(tml) + GetLengthSid(low)),
              "lower the own token"))
    {
        check(!group_only_visible(), "after lowering its token, this process does not see the group-only file");
        path_of(file, L"drive_c\\windows\\wex_probe_child.txt");
        h = CreateFileW(file, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
        check(h == INVALID_HANDLE_VALUE, "after lowering its token, this process cannot create a file in the machine root");
        if (h != INVALID_HANDLE_VALUE)
        {
            CloseHandle(h);
            DeleteFileW(file);
        }
    }
    CloseHandle(own);
}

/* the same through ntdll's own call, as winebrowser and others start Unix programs */
static void run_spawnvp(const char *unix_root, const char *expect)
{
    LONG (WINAPI *spawnvp)(char * const argv[], int wait);
    char sh[] = "/bin/sh", p[] = "-p", c[] = "-c", cmd[2 * MAX_PATH], *argv[] = { sh, p, c, cmd, NULL };
    WCHAR out[MAX_PATH];

    spawnvp = (void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "__wine_unix_spawnvp");
    if (!check(spawnvp != NULL, "ntdll has __wine_unix_spawnvp")) return;
    swprintf(out, ARRAYSIZE(out), L"Z:\\tmp\\wex_native_%lu_spawnvp.txt", GetCurrentProcessId());
    DeleteFileW(out);
    snprintf(cmd, sizeof(cmd), "if test -r %s/wex_grponly/f.txt; then printf visible; else printf hidden; fi > /tmp/wex_native_%lu_spawnvp.txt",
             unix_root, GetCurrentProcessId());
    fflush(stdout);
    check(!spawnvp(argv, TRUE), "the spawnvp Unix child starts");
    check(content_is(out, expect), "the spawnvp Unix child: group-only file hidden");
    DeleteFileW(out);
}

/* starts /bin/sh -p, which writes "visible" or "hidden" (the group-only file) to /tmp, read back through Z: */
static void run_native(const WCHAR *unix_root, const WCHAR *variant, HANDLE parent, const char *expect)
{
    WCHAR out[MAX_PATH], cmd[2 * MAX_PATH + 160];
    STARTUPINFOEXW si;
    PROCESS_INFORMATION pi = { 0 };
    SIZE_T size = 0;
    char what[128];
    BOOL ok;
    int i;

    swprintf(out, ARRAYSIZE(out), L"Z:\\tmp\\wex_native_%lu_%ls.txt", GetCurrentProcessId(), variant);
    DeleteFileW(out);
    /* -p: the shell keeps an effective group that differs from the real one (it drops it otherwise) */
    swprintf(cmd, ARRAYSIZE(cmd), L"sh -p -c \"if test -r %ls/wex_grponly/f.txt; then printf visible; else printf hidden;"
             L" fi > /tmp/wex_native_%lu_%ls.txt\"", unix_root, GetCurrentProcessId(), variant);
    memset(&si, 0, sizeof(si));
    si.StartupInfo.cb = sizeof(si.StartupInfo);
    if (parent)
    {
        si.StartupInfo.cb = sizeof(si);
        InitializeProcThreadAttributeList(NULL, 1, 0, &size);
        si.lpAttributeList = HeapAlloc(GetProcessHeap(), 0, size);
        InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &size);
        UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_PARENT_PROCESS, &parent, sizeof(parent),
                                  NULL, NULL);
    }
    fflush(stdout);
    ok = CreateProcessW(L"Z:\\bin\\sh", cmd, NULL, NULL, FALSE, parent ? EXTENDED_STARTUPINFO_PRESENT : 0, NULL, NULL,
                        &si.StartupInfo, &pi);
    if (parent)
    {
        DeleteProcThreadAttributeList(si.lpAttributeList);
        HeapFree(GetProcessHeap(), 0, si.lpAttributeList);
    }
    snprintf(what, sizeof(what), "the %ls Unix child starts", variant);
    if (!check(ok, what)) return;
    if (pi.hThread) CloseHandle(pi.hThread);
    if (pi.hProcess) CloseHandle(pi.hProcess);
    for (i = 0; i < 300 && !content_is(out, "visible") && !content_is(out, "hidden"); i++) Sleep(100);
    snprintf(what, sizeof(what), "the %ls Unix child: group-only file %s", variant, expect);
    check(content_is(out, expect), what);
    DeleteFileW(out);
}

/* A Unix program never gets the system group (BXSRV-39): not as this process's child (an administrator's), nor as a designated
 * parent's at Low, nor after this process lowered its own token to Low. */
static void native_children(const char *unix_root_a)
{
    BYTE low[SECURITY_MAX_SID_SIZE];
    TOKEN_MANDATORY_LABEL tml = { { low, SE_GROUP_INTEGRITY } };
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    WCHAR unix_root[MAX_PATH], self[MAX_PATH], cmd[MAX_PATH + 16];
    HANDLE own, token;
    DWORD size = sizeof(low);

    MultiByteToWideChar(CP_ACP, 0, unix_root_a, -1, unix_root, MAX_PATH);
    CreateWellKnownSid(WinLowLabelSid, NULL, low, &size);
    if (!check(OpenProcessToken(GetCurrentProcess(), TOKEN_ALL_ACCESS, &own), "open the own token")) return;
    check(group_only_visible(), "this process has the system group (it sees the group-only file)");
    run_native(unix_root, L"own", NULL, "hidden");
    run_spawnvp(unix_root_a, "hidden");
    check(group_only_visible(), "this process still has the system group");

    GetModuleFileNameW(NULL, self, MAX_PATH);
    swprintf(cmd, ARRAYSIZE(cmd), L"\"%ls\" hold", self);
    if (check((token = with_label(own, low)) != NULL, "token at Low") &&
        check(CreateProcessAsUserW(token, NULL, cmd, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, NULL, &si, &pi),
              "a suspended process at Low"))
    {
        run_native(unix_root, L"parent-low", pi.hProcess, "hidden");
        TerminateProcess(pi.hProcess, 0);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    if (token) CloseHandle(token);

    if (check(SetTokenInformation(own, TokenIntegrityLevel, &tml, sizeof(tml) + GetLengthSid(low)),
              "lower the own token"))
        run_native(unix_root, L"lowered", NULL, "hidden");
    CloseHandle(own);
}

int main(int argc, char **argv)
{
    const char *mode = argc > 1 ? argv[1] : "";

    if (argc > 2) MultiByteToWideChar(CP_ACP, 0, argv[2], -1, machine, MAX_PATH);
    if (!strcmp(mode, "files-denied")) files_denied();
    else if (!strcmp(mode, "files-allowed")) files_allowed();
    else if (!strcmp(mode, "sandbox-children")) sandbox_children();
    else if (!strcmp(mode, "child-files") && argc > 4) child_files(argv[3], argv[4]);
    else if (!strcmp(mode, "native-children") && argc > 3) native_children(argv[3]);
    else if (!strcmp(mode, "self-lower")) self_lower();
    else if (!strcmp(mode, "registry")) registry();
    else if (!strcmp(mode, "hklm-read")) hklm_read();
    else if (!strcmp(mode, "hklm-write")) hklm_write();
    else if (!strcmp(mode, "hold"))
    {
        /* a running program means its server is registered with session 0 (elev_hold in test_sysrun_server.sh) */
        printf("hold=ready\n");
        fflush(stdout);
        Sleep(120000);
    }
    else if (!strcmp(mode, "elevation-policy")) elevation_policy();
    else { printf("usage: probe <mode> [machine-root]\n"); return 2; }
    printf("%s=%s\n", mode, failures ? "FAIL" : "PASS");
    return failures != 0;
}

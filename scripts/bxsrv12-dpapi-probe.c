/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * BXSRV-12 (docs/DPAPI_SECRETS.md): CryptProtectData's keys come from the server, per SID or for the machine, and a
 * request another server answers is forwarded (a user's machine scope to session 0, session 0 impersonating a user to
 * that user's server). For the suite section s0_dpapi. Blobs travel as hex on the command line and on stdout; the
 * protected text is fixed test data.
 *   prot user|machine                  CryptProtectData; prints prot=0xERR, and blob=HEX on success
 *   unprot HEX                         CryptUnprotectData; prints unprot=0xERR, and match=1|0 on success
 *   verify HEX                         CryptUnprotectData with CRYPTPROTECT_VERIFY_PROTECTION; prints verify=0xERR
 *                                      last=0xLASTERROR (the last error tells whether new protection is needed)
 *   impserve NAME SECONDS              (session 0) the pipe lrpc\NAME open to everyone; for each client: read the
 *                                      request, ImpersonateNamedPipeClient, protect or unprotect in user scope as the
 *                                      client, RevertToSelf, answer; prints serving=NAME; holds SECONDS
 *   impprot NAME QOS                   ask the server to protect as this client; QOS none, identification or
 *                                      impersonation; prints prot=0xERR and blob=HEX as prot
 *   impunprot NAME QOS HEX             ask the server to unprotect HEX as this client; prints unprot= as unprot
 */
#include <windows.h>
#include <wincrypt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char text[] = "BXSRV-12 test data, not a secret";
#define MAX_BLOB 4096

static void print_hex(const char *label, const BYTE *data, DWORD size)
{
    DWORD i;

    printf(" %s=", label);
    for (i = 0; i < size; i++) printf("%02x", data[i]);
}

static DWORD from_hex(const char *hex, BYTE *out, DWORD max)
{
    DWORD i, len = (DWORD)strlen(hex);
    unsigned int v;

    if (len % 2 || len / 2 > max) return 0;
    for (i = 0; i < len / 2; i++)
    {
        if (sscanf(hex + 2 * i, "%2x", &v) != 1) return 0;
        out[i] = (BYTE)v;
    }
    return len / 2;
}

/* protect the fixed text; 0 or the error; the blob in *blob (LocalFree) */
static DWORD do_protect(DWORD flags, DATA_BLOB *blob)
{
    DATA_BLOB in;

    in.pbData = (BYTE *)text;
    in.cbData = sizeof(text);
    blob->pbData = NULL;
    blob->cbData = 0;
    SetLastError(0xdeadbeef);
    if (CryptProtectData(&in, L"bxsrv12", NULL, NULL, NULL, flags | CRYPTPROTECT_UI_FORBIDDEN, blob)) return 0;
    return GetLastError();
}

/* unprotect; 0 or the error; *match whether the text came back */
static DWORD do_unprotect(const BYTE *data, DWORD size, DWORD flags, int *match, DWORD *last)
{
    DATA_BLOB in, out;

    in.pbData = (BYTE *)data;
    in.cbData = size;
    out.pbData = NULL;
    out.cbData = 0;
    *match = 0;
    SetLastError(0xdeadbeef);
    if (!CryptUnprotectData(&in, NULL, NULL, NULL, NULL, flags | CRYPTPROTECT_UI_FORBIDDEN, &out))
        return GetLastError();
    if (last) *last = GetLastError();
    *match = out.cbData == sizeof(text) && !memcmp(out.pbData, text, sizeof(text));
    SecureZeroMemory(out.pbData, out.cbData);
    LocalFree(out.pbData);
    return 0;
}

static BOOL read_all(HANDLE h, void *buf, DWORD size)
{
    DWORD got, done = 0;

    while (done < size)
    {
        if (!ReadFile(h, (BYTE *)buf + done, size - done, &got, NULL) || !got) return FALSE;
        done += got;
    }
    return TRUE;
}

static BOOL write_all(HANDLE h, const void *buf, DWORD size)
{
    DWORD put;
    return WriteFile(h, buf, size, &put, NULL) && put == size;
}

/* the pipe's request: op ('p' or 'u'), the blob's size, the blob (unprotect only); the answer: the error (0 for
 * success), then for protect the blob's size and the blob, for unprotect the match flag */
static void serve_one(HANDLE pipe)
{
    BYTE op, blob[MAX_BLOB];
    DWORD size = 0, err, n;
    DATA_BLOB out;
    int match = 0;

    if (!read_all(pipe, &op, 1) || !read_all(pipe, &size, 4) || size > MAX_BLOB || (size && !read_all(pipe, blob, size)))
        return;
    if (!ImpersonateNamedPipeClient(pipe)) err = 0x80000000 | GetLastError();
    else
    {
        if (op == 'p') err = do_protect(0, &out);
        else err = do_unprotect(blob, size, 0, &match, NULL);
        RevertToSelf();
    }
    write_all(pipe, &err, 4);
    if (op == 'p')
    {
        n = err ? 0 : out.cbData;
        write_all(pipe, &n, 4);
        if (n) write_all(pipe, out.pbData, n);
        if (!err) LocalFree(out.pbData);
    }
    else
    {
        n = match;
        write_all(pipe, &n, 4);
    }
    FlushFileBuffers(pipe);
    /* wait for the client to close: over the bridge between session 0 and a session the flush returns before the client
     * has read, and the disconnect that follows would drop the answer (the client then gets ERROR_PIPE_NOT_CONNECTED) */
    read_all(pipe, &op, 1);
}

static int impserve(const char *name, int seconds)
{
    char path[MAX_PATH];
    SECURITY_ATTRIBUTES sa;
    SECURITY_DESCRIPTOR sd;
    DWORD end = GetTickCount() + seconds * 1000;
    HANDLE pipe;

    snprintf(path, sizeof(path), "\\\\.\\pipe\\lrpc\\%s", name);
    InitializeSecurityDescriptor(&sd, SECURITY_DESCRIPTOR_REVISION);
    SetSecurityDescriptorDacl(&sd, TRUE, NULL, FALSE);  /* everyone: test data only */
    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = &sd;
    sa.bInheritHandle = FALSE;
    printf("serving=%s\n", name);
    fflush(stdout);
    while ((int)(end - GetTickCount()) > 0)
    {
        pipe = CreateNamedPipeA(path, PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE | PIPE_WAIT, PIPE_UNLIMITED_INSTANCES,
                                MAX_BLOB + 16, MAX_BLOB + 16, 0, &sa);
        if (pipe == INVALID_HANDLE_VALUE)
        {
            printf("FAIL CreateNamedPipe %lu\n", GetLastError());
            return 1;
        }
        if (ConnectNamedPipe(pipe, NULL) || GetLastError() == ERROR_PIPE_CONNECTED) serve_one(pipe);
        DisconnectNamedPipe(pipe);
        CloseHandle(pipe);
    }
    return 0;
}

static HANDLE open_server(const char *name, const char *qos)
{
    char path[MAX_PATH];
    DWORD flags = 0;
    HANDLE pipe = INVALID_HANDLE_VALUE;
    int i;

    snprintf(path, sizeof(path), "\\\\.\\pipe\\lrpc\\%s", name);
    if (!strcmp(qos, "identification")) flags = SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION;
    else if (!strcmp(qos, "impersonation")) flags = SECURITY_SQOS_PRESENT | SECURITY_IMPERSONATION;
    /* the server says "serving" before its first pipe is there, and has none for a moment between two clients */
    for (i = 0; i < 50; i++)
    {
        pipe = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, flags, NULL);
        if (pipe != INVALID_HANDLE_VALUE || (GetLastError() != ERROR_FILE_NOT_FOUND && GetLastError() != ERROR_PIPE_BUSY))
            break;
        Sleep(100);
    }
    return pipe;
}

static int impcall(const char *name, const char *qos, const char *hex)
{
    BYTE blob[MAX_BLOB], op = hex ? 'u' : 'p';
    DWORD size = 0, err, n;
    HANDLE pipe;

    if (hex && !(size = from_hex(hex, blob, sizeof(blob))))
    {
        printf("FAIL bad blob\n");
        return 1;
    }
    if ((pipe = open_server(name, qos)) == INVALID_HANDLE_VALUE)
    {
        printf("FAIL open %lu\n", GetLastError());
        return 1;
    }
    if (!write_all(pipe, &op, 1) || !write_all(pipe, &size, 4) || (size && !write_all(pipe, blob, size)) ||
        !read_all(pipe, &err, 4) || !read_all(pipe, &n, 4))
    {
        printf("FAIL pipe %lu\n", GetLastError());
        CloseHandle(pipe);
        return 1;
    }
    if (op == 'p')
    {
        printf("prot=0x%lx", err);
        if (n > MAX_BLOB || (n && !read_all(pipe, blob, n)))
        {
            printf("\nFAIL pipe reply\n");
            CloseHandle(pipe);
            return 1;
        }
        if (!err) print_hex("blob", blob, n);
    }
    else
    {
        printf("unprot=0x%lx", err);
        if (!err) printf(" match=%lu", n);
    }
    printf("\n");
    CloseHandle(pipe);
    return 0;
}

/* a machine key set of the probe's own: "make" it, "use" it as programs do (no key: generate one), "show" its public
 * key, "del" it */
static int keyset(const char *op)
{
    static const char name[] = "wex dpapi probe";
    BYTE pub[1024];
    DWORD size = sizeof(pub);
    HCRYPTPROV prov;
    HCRYPTKEY key;
    BOOL ret;

    ret = CryptAcquireContextA(&prov, name, MS_ENHANCED_PROV_A, PROV_RSA_FULL, CRYPT_MACHINE_KEYSET |
                               (!strcmp(op, "make") ? CRYPT_NEWKEYSET : !strcmp(op, "del") ? CRYPT_DELETEKEYSET : 0));
    printf("acquire=0x%lx", ret ? 0 : GetLastError());
    if (ret && strcmp(op, "del"))
    {
        if (!strcmp(op, "make")) ret = FALSE;
        else
        {
            ret = CryptGetUserKey(prov, AT_SIGNATURE, &key);
            printf(" get=0x%lx", ret ? 0 : GetLastError());
        }
        if (!ret && strcmp(op, "show"))
        {
            ret = CryptGenKey(prov, AT_SIGNATURE, 1024 << 16, &key);
            printf(" gen=0x%lx", ret ? 0 : GetLastError());
        }
        if (ret && CryptExportKey(key, 0, PUBLICKEYBLOB, 0, pub, &size)) print_hex("pub", pub, size);
        if (ret) CryptDestroyKey(key);
        CryptReleaseContext(prov, 0);
    }
    printf("\n");
    return 0;
}

int main(int argc, char **argv)
{
    const char *mode = argc > 1 ? argv[1] : "";
    BYTE blob[MAX_BLOB];
    DWORD size, err, last = 0;
    DATA_BLOB out;
    int match;

    if (!strcmp(mode, "prot") && argc == 3)
    {
        err = do_protect(!strcmp(argv[2], "machine") ? CRYPTPROTECT_LOCAL_MACHINE : 0, &out);
        printf("prot=0x%lx", err);
        if (!err)
        {
            print_hex("blob", out.pbData, out.cbData);
            LocalFree(out.pbData);
        }
        printf("\n");
        return 0;
    }
    if ((!strcmp(mode, "unprot") || !strcmp(mode, "verify")) && argc == 3)
    {
        if (!(size = from_hex(argv[2], blob, sizeof(blob))))
        {
            printf("FAIL bad blob\n");
            return 1;
        }
        if (!strcmp(mode, "unprot"))
        {
            err = do_unprotect(blob, size, 0, &match, NULL);
            printf("unprot=0x%lx", err);
            if (!err) printf(" match=%d", match);
        }
        else
        {
            err = do_unprotect(blob, size, CRYPTPROTECT_VERIFY_PROTECTION, &match, &last);
            printf("verify=0x%lx last=0x%lx", err, last);
        }
        printf("\n");
        return 0;
    }
    if (!strcmp(mode, "keyset") && argc == 3) return keyset(argv[2]);
    if (!strcmp(mode, "impserve") && argc == 4) return impserve(argv[2], atoi(argv[3]));
    if (!strcmp(mode, "impprot") && argc == 4) return impcall(argv[2], argv[3], NULL);
    if (!strcmp(mode, "impunprot") && argc == 5) return impcall(argv[2], argv[3], argv[4]);
    printf("FAIL usage\n");
    return 1;
}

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
 *   keyset|userkeyset|newkeyset|dsskeyset OP
 *                                      a key set of the probe's own, the machine's, the user's, another of the user's, and one with
 *                                      a DSA key; OP: make, use, show, del, lose (make a key and end at once, as a crash), or over (make
 *                                      a key in a set that exists, whatever it has)
 *   grant                              (session 0) every user may read the machine's key set of keyset; prints grant=0xERR
 *   mixed rsa|dss                      the closed key pair of userkeyset or dsskeyset beside an open one in one set: does it open
 *                                      (mixed=), is its name taken (new=), are the open pair's stored bytes the same afterwards
 *                                      (same=), and can it be deleted (del=) and made anew (again=)
 *   certkey HEX                        the key of that certificate when it names the key set of userkeyset; prints certkey=0xERR
 *   credentials make|HEX               a certificate of the probe's own with a key pair in the user's store (cert=HEX); use it
 *                                      for schannel (AcquireCredentialsHandle); prints credentials=0xSTATUS
 */
#define SECURITY_WIN32
#include <windows.h>
#include <wincrypt.h>
#include <security.h>
#include <schannel.h>
#include <winternl.h>
#include <wtsapi32.h>
#include <sddl.h>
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

/* a key set of the probe's own, the machine's or the user's: "make" it, "use" it as programs do (no key: generate one),
 * "show" its public key, "del" it */
static int keyset(const char *op, DWORD where, const char *name, BOOL dss)
{
    BYTE pub[1024];
    DWORD size = sizeof(pub);
    HCRYPTPROV prov;
    HCRYPTKEY key;
    BOOL ret;

    ret = CryptAcquireContextA(&prov, name, dss ? MS_DEF_DSS_PROV_A : MS_ENHANCED_PROV_A, dss ? PROV_DSS : PROV_RSA_FULL, where |
                               (!strcmp(op, "make") || !strcmp(op, "lose") ? CRYPT_NEWKEYSET : !strcmp(op, "del") ? CRYPT_DELETEKEYSET : 0));
    printf("acquire=0x%lx", ret ? 0 : GetLastError());
    if (ret && strcmp(op, "del"))
    {
        if (!strcmp(op, "make") || !strcmp(op, "lose") || !strcmp(op, "over")) ret = FALSE;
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
        if (!strcmp(op, "lose"))
        {
            printf("\n");
            fflush(stdout);
            TerminateProcess(GetCurrentProcess(), 0);  /* the key set is never closed */
        }
        if (ret) CryptDestroyKey(key);
        CryptReleaseContext(prov, 0);
    }
    printf("\n");
    return 0;
}

/* a machine key set is its maker's and the administrators' only; as the access list that an administrator can give one on Windows */
static int grant(void)
{
    PSECURITY_DESCRIPTOR sd;
    HKEY key;
    LONG err;

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorA("D:P(A;;KA;;;SY)(A;;KA;;;BA)(A;;KR;;;BU)", SDDL_REVISION_1, &sd, NULL)) return 1;
    if (!(err = RegOpenKeyExA(HKEY_LOCAL_MACHINE, "Software\\Wine\\Crypto\\RSA2\\wex dpapi probe", 0, WRITE_DAC, &key)))
    {
        err = RegSetKeySecurity(key, DACL_SECURITY_INFORMATION, sd);
        RegCloseKey(key);
    }
    LocalFree(sd);
    printf("grant=0x%lx\n", err);
    return 0;
}

/* a set with the closed key pair of another one, copied in the registry, and an open pair of its own */
static int mixed(BOOL dss)
{
    static const char mix[] = "wex dpapi probe mixed", path[] = "Software\\Wine\\Crypto\\%s\\%s";
    const char *type = dss ? "DSS" : "RSA", *prov_name = dss ? MS_DEF_DSS_PROV_A : MS_ENHANCED_PROV_A;
    const DWORD prov_type = dss ? PROV_DSS : PROV_RSA_FULL;
    BYTE closed[MAX_BLOB], before[MAX_BLOB], after[MAX_BLOB];
    DWORD closed_size = sizeof(closed), before_size = sizeof(before), after_size = sizeof(after), err[4];
    char from[200], to[200];
    HCRYPTPROV prov;
    HCRYPTKEY key;
    BOOL same;

    sprintf(from, path, type, dss ? "wex dpapi probe dss" : "wex dpapi probe");
    sprintf(to, path, type, mix);
    CryptAcquireContextA(&prov, mix, prov_name, prov_type, CRYPT_DELETEKEYSET);
    if (!CryptAcquireContextA(&prov, mix, prov_name, prov_type, CRYPT_NEWKEYSET) || !CryptGenKey(prov, AT_SIGNATURE, 1024 << 16, &key))
    {
        printf("FAIL cannot make the set 0x%lx\n", GetLastError());
        return 1;
    }
    CryptDestroyKey(key);
    CryptReleaseContext(prov, 0);
    if (RegGetValueA(HKEY_CURRENT_USER, from, "SignatureKeyPair", RRF_RT_ANY, NULL, closed, &closed_size) ||
        RegSetKeyValueA(HKEY_CURRENT_USER, to, "KeyExchangeKeyPair", REG_BINARY, closed, closed_size) ||
        RegGetValueA(HKEY_CURRENT_USER, to, "SignatureKeyPair", RRF_RT_ANY, NULL, before, &before_size))
    {
        printf("FAIL cannot copy the closed pair\n");
        return 1;
    }
    err[0] = CryptAcquireContextA(&prov, mix, prov_name, prov_type, 0) ? 0 : GetLastError();
    err[1] = CryptAcquireContextA(&prov, mix, prov_name, prov_type, CRYPT_NEWKEYSET) ? 0 : GetLastError();
    same = !RegGetValueA(HKEY_CURRENT_USER, to, "SignatureKeyPair", RRF_RT_ANY, NULL, after, &after_size) &&
           after_size == before_size && !memcmp(before, after, before_size);
    after_size = sizeof(after);
    same = same && !RegGetValueA(HKEY_CURRENT_USER, to, "KeyExchangeKeyPair", RRF_RT_ANY, NULL, after, &after_size) &&
           after_size == closed_size && !memcmp(closed, after, closed_size);
    err[2] = CryptAcquireContextA(&prov, mix, prov_name, prov_type, CRYPT_DELETEKEYSET) ? 0 : GetLastError();
    err[3] = CryptAcquireContextA(&prov, mix, prov_name, prov_type, CRYPT_NEWKEYSET) ? 0 : GetLastError();
    if (!err[3])
    {
        CryptReleaseContext(prov, 0);
        CryptAcquireContextA(&prov, mix, prov_name, prov_type, CRYPT_DELETEKEYSET);
    }
    printf("mixed=0x%lx new=0x%lx same=%d del=0x%lx again=0x%lx\n", err[0], err[1], same, err[2], err[3]);
    return 0;
}

/* crypt32 tries the machine's key set of the same name when the user's does not open; not when that is only closed */
static int certkey(const char *hex)
{
    static WCHAR container[] = L"wex dpapi probe", provider[] = MS_ENHANCED_PROV_W;
    CRYPT_KEY_PROV_INFO info = { container, provider, PROV_RSA_FULL, 0, 0, NULL, AT_SIGNATURE };
    BYTE encoded[MAX_BLOB];
    const CERT_CONTEXT *cert;
    HCRYPTPROV prov;
    DWORD size, spec;
    BOOL free_prov, ret;

    if (!(size = from_hex(hex, encoded, sizeof(encoded))) || !(cert = CertCreateCertificateContext(X509_ASN_ENCODING, encoded, size)) ||
        !CertSetCertificateContextProperty(cert, CERT_KEY_PROV_INFO_PROP_ID, 0, &info))
    {
        printf("FAIL certificate 0x%lx\n", GetLastError());
        return 1;
    }
    ret = CryptAcquireCertificatePrivateKey(cert, 0, NULL, &prov, &spec, &free_prov);
    printf("certkey=0x%lx\n", ret ? 0 : GetLastError());
    if (ret && free_prov) CryptReleaseContext(prov, 0);
    CertFreeCertificateContext(cert);
    return 0;
}

/* "make" a self-signed certificate whose key pair is in the user's store, printed as cert=HEX; HEX: schannel credentials
 * with that certificate, whose key schannel then reads from the store itself */
static int credentials(const char *op)
{
    static WCHAR container[] = L"wex dpapi probe tls", subject[] = L"CN=wex dpapi probe";
    CRYPT_KEY_PROV_INFO info = { container, NULL, PROV_RSA_AES, 0, 0, NULL, AT_KEYEXCHANGE };
    CRYPT_ALGORITHM_IDENTIFIER alg = { (char *)szOID_RSA_SHA256RSA };
    SCHANNEL_CRED cred = { SCHANNEL_CRED_VERSION };
    BYTE encoded[MAX_BLOB];
    const CERT_CONTEXT *cert;
    CERT_NAME_BLOB name;
    CredHandle handle;
    HCRYPTPROV prov;
    HCRYPTKEY key;
    SECURITY_STATUS status;
    DWORD size;

    if (!strcmp(op, "make"))
    {
        CryptAcquireContextW(&prov, container, NULL, PROV_RSA_AES, CRYPT_DELETEKEYSET);
        name.cbData = sizeof(encoded);
        name.pbData = encoded;
        if (!CryptAcquireContextW(&prov, container, NULL, PROV_RSA_AES, CRYPT_NEWKEYSET) ||
            !CryptGenKey(prov, AT_KEYEXCHANGE, 2048 << 16, &key) ||
            !CertStrToNameW(X509_ASN_ENCODING, subject, CERT_X500_NAME_STR, NULL, encoded, &name.cbData, NULL) ||
            !(cert = CertCreateSelfSignCertificate(prov, &name, 0, &info, &alg, NULL, NULL, NULL)))
        {
            printf("FAIL certificate 0x%lx\n", GetLastError());
            return 1;
        }
        print_hex("cert", cert->pbCertEncoded, cert->cbCertEncoded);
        printf("\n");
        CertFreeCertificateContext(cert);
        CryptDestroyKey(key);
        CryptReleaseContext(prov, 0);
        return 0;
    }
    if (!(size = from_hex(op, encoded, sizeof(encoded))) ||
        !(cert = CertCreateCertificateContext(X509_ASN_ENCODING, encoded, size)) ||
        !CertSetCertificateContextProperty(cert, CERT_KEY_PROV_INFO_PROP_ID, 0, &info))
    {
        printf("FAIL certificate 0x%lx\n", GetLastError());
        return 1;
    }
    cred.cCreds = 1;
    cred.paCred = &cert;
    status = AcquireCredentialsHandleW(NULL, (WCHAR *)UNISP_NAME_W, SECPKG_CRED_INBOUND, NULL, &cred, NULL, NULL, &handle, NULL);
    printf("credentials=0x%lx\n", status);
    if (!status) FreeCredentialsHandle(&handle);
    CertFreeCertificateContext(cert);
    return 0;
}

/* as TOKEN: protect, then unprotect a blob of that user: the first one made here */
static void use_token(const char *what, HANDLE token)
{
    static DATA_BLOB first;
    DATA_BLOB blob;
    DWORD err, uerr = 0;
    int match = 0;

    if (!ImpersonateLoggedOnUser(token))
    {
        printf("%s impersonate=0x%lx\n", what, GetLastError());
        return;
    }
    if (!(err = do_protect(0, &blob)))
    {
        if (!first.pbData) first = blob;
        else LocalFree(blob.pbData);
    }
    if (first.pbData) uerr = do_unprotect(first.pbData, first.cbData, 0, &match, NULL);
    RevertToSelf();
    printf("%s prot=0x%lx unprot=0x%lx match=%d\n", what, err, uerr, match);
}

/* the token of the first session that has a user. Session numbers are not reused while session 0 runs, so they can be any */
static HANDLE session_user_token(void)
{
    WTS_SESSION_INFOA *info = NULL;
    HANDLE token = NULL;
    DWORD i, count = 0;

    if (!WTSEnumerateSessionsA(WTS_CURRENT_SERVER_HANDLE, 0, 1, &info, &count))
    {
        printf("FAIL cannot list the sessions %lu\n", GetLastError());
        return NULL;
    }
    for (i = 0; i < count && !token; i++)
        if (info[i].SessionId && WTSQueryUserToken(info[i].SessionId, &token)) fprintf(stderr, "session %lu\n", info[i].SessionId);
    if (!token)
    {
        printf("FAIL no session's user token %lu, sessions:", GetLastError());
        for (i = 0; i < count; i++) printf(" %lu", info[i].SessionId);
        printf("\n");
    }
    WTSFreeMemory(info);
    return token;
}

/* session 0: keep a session user's token, and use it each time the file FOLDER\\step1, step2, ... appears */
static int held(const char *folder, int steps)
{
    HANDLE token = NULL;
    char path[MAX_PATH], what[16];
    DWORD start;
    int i;

    if (!(token = session_user_token())) return 1;
    use_token("step0", token);
    fflush(stdout);
    for (i = 1; i <= steps; i++)
    {
        snprintf(path, sizeof(path), "%s\\step%d", folder, i);
        while (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) Sleep(100);
        snprintf(what, sizeof(what), "step%d", i);
        start = GetTickCount();
        use_token(what, token);
        printf("%s took=%lu\n", what, (GetTickCount() - start) / 1000);
        fflush(stdout);
    }
    CloseHandle(token);
    return 0;
}

/* session 0 (LocalSystem): the token of a session's user as a service gets it, a duplicate and a filtered copy of it;
 * and a token for the same user made here, without a logon, if this system lets anyone make one */
static int tokens(void)
{
    typedef NTSTATUS (WINAPI *create_token_t)(HANDLE *, ACCESS_MASK, OBJECT_ATTRIBUTES *, TOKEN_TYPE, LUID *,
        LARGE_INTEGER *, TOKEN_USER *, TOKEN_GROUPS *, TOKEN_PRIVILEGES *, TOKEN_OWNER *, TOKEN_PRIMARY_GROUP *,
        TOKEN_DEFAULT_DACL *, TOKEN_SOURCE *);
    create_token_t create = (create_token_t)(void *)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtCreateToken");
    HANDLE token = NULL, copy;
    DWORD size;
    BYTE buf[256], gbuf[4096];

    if (!(token = session_user_token())) return 1;
    use_token("session", token);
    if (DuplicateTokenEx(token, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenImpersonation, &copy))
    {
        use_token("duplicate", copy);
        CloseHandle(copy);
    }
    else printf("duplicate make=0x%lx\n", GetLastError());
    if (CreateRestrictedToken(token, DISABLE_MAX_PRIVILEGE, 0, NULL, 0, NULL, 0, NULL, &copy))
    {
        use_token("filtered", copy);
        CloseHandle(copy);
    }
    else printf("filtered make=0x%lx\n", GetLastError());

    if (create && GetTokenInformation(token, TokenUser, buf, sizeof(buf), &size) &&
        GetTokenInformation(token, TokenPrimaryGroup, gbuf, sizeof(gbuf), &size))
    {
        SECURITY_QUALITY_OF_SERVICE qos = { sizeof(qos), SecurityImpersonation, SECURITY_STATIC_TRACKING, FALSE };
        OBJECT_ATTRIBUTES attr = { sizeof(attr) };
        LUID auth = { 0x3e7, 0 };   /* the system's logon */
        LARGE_INTEGER never;
        TOKEN_USER *user = (TOKEN_USER *)buf;
        TOKEN_GROUPS groups = { 0 };
        TOKEN_PRIVILEGES privs = { 0 };
        TOKEN_OWNER owner = { user->User.Sid };
        TOKEN_DEFAULT_DACL dacl = { NULL };
        TOKEN_SOURCE source = { "probe" };
        NTSTATUS status;

        never.QuadPart = 0x7fffffffffffffffll;
        attr.SecurityQualityOfService = &qos;
        status = create(&copy, TOKEN_ALL_ACCESS, &attr, TokenImpersonation, &auth, &never, user, &groups, &privs, &owner,
                        (TOKEN_PRIMARY_GROUP *)gbuf, &dacl, &source);
        if (status) printf("made status=0x%lx\n", (DWORD)status);
        else
        {
            use_token("made", copy);
            CloseHandle(copy);
        }
    }
    CloseHandle(token);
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
    if (!strcmp(mode, "tokens") && argc == 2) return tokens();
    if (!strcmp(mode, "keyset") && argc == 3) return keyset(argv[2], CRYPT_MACHINE_KEYSET, "wex dpapi probe", FALSE);
    if (!strcmp(mode, "userkeyset") && argc == 3) return keyset(argv[2], 0, "wex dpapi probe", FALSE);
    if (!strcmp(mode, "newkeyset") && argc == 3) return keyset(argv[2], 0, "wex dpapi probe 2", FALSE);
    if (!strcmp(mode, "dsskeyset") && argc == 3) return keyset(argv[2], 0, "wex dpapi probe dss", TRUE);
    if (!strcmp(mode, "grant") && argc == 2) return grant();
    if (!strcmp(mode, "mixed") && argc == 3) return mixed(!strcmp(argv[2], "dss"));
    if (!strcmp(mode, "certkey") && argc == 3) return certkey(argv[2]);
    if (!strcmp(mode, "credentials") && argc == 3) return credentials(argv[2]);
    if (!strcmp(mode, "held") && argc == 4) return held(argv[2], atoi(argv[3]));
    if (!strcmp(mode, "impserve") && argc == 4) return impserve(argv[2], atoi(argv[3]));
    if (!strcmp(mode, "impprot") && argc == 4) return impcall(argv[2], argv[3], NULL);
    if (!strcmp(mode, "impunprot") && argc == 5) return impcall(argv[2], argv[3], argv[4]);
    printf("FAIL usage\n");
    return 1;
}

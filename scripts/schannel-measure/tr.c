/* SPDX-License-Identifier: GPL-2.0-or-later
   Copyright 2026 WineExplorer contributors */
/* tr.c: what Schannel and LDAP say about servers whose issuer is trusted. Everything runs on 127.0.0.1 in this process:
   TLS servers (9700 + n), the same with LDAP's StartTLS (9750 + n), a server for the list of revoked certificates (9780)
   and one that never answers (9781). Needs root.cer in the store of trusted issuers. */
#define SECURITY_WIN32
#define SCHANNEL_USE_BLACKLISTS
#define _WIN32_WINNT 0x0A00
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <winternl.h>
#include <ncrypt.h>
#include <wincrypt.h>
#include <security.h>
#include <schannel.h>
#include <winldap.h>
#include <stdio.h>
#define CB (ISC_REQ_SEQUENCE_DETECT | ISC_REQ_REPLAY_DETECT | ISC_REQ_CONFIDENTIALITY | ISC_REQ_EXTENDED_ERROR | ISC_REQ_ALLOCATE_MEMORY | ISC_REQ_STREAM)
#define SB (ASC_REQ_SEQUENCE_DETECT | ASC_REQ_REPLAY_DETECT | ASC_REQ_CONFIDENTIALITY | ASC_REQ_EXTENDED_ERROR | ASC_REQ_ALLOCATE_MEMORY | ASC_REQ_STREAM)
#define MAN 0x00080000
#define SERVER_CERTIFICATE 0x81
enum { GOOD, REVOKED, EXPIRED, DATEREV, NOLIST, SILENT, GONE, CLOSED, USAGE, USAGEDATE, DAMAGED, SILENT2, USAGEREV, GONE2, CLOSED2, SILENT3, COUNT };
static const char *names[COUNT] = {"good", "revoked", "date", "daterev", "nolist", "silent", "gone", "closed", "usage", "usagedate", "damaged", "silent2", "usagerev", "gone2", "closed2", "silent3"};
static CredHandle server_cred[COUNT]; static const CERT_CONTEXT *certs[COUNT]; static HCERTSTORE stores[COUNT]; static char crl[20000]; static int crl_len, called, answer;
static int load(const char *name, const char *ext, char *buf, int size) { char p[60]; FILE *f; int n; sprintf(p, "%s.%s", name, ext); if (!(f = fopen(p, "rb"))) { printf("no file %s\n", p); return 0; } n = (int)fread(buf, 1, size, f); fclose(f); return n; }
static SOCKET open_port(int port) { struct sockaddr_in a = {0}; SOCKET s = socket(AF_INET, SOCK_STREAM, 0); a.sin_family = AF_INET; a.sin_port = htons(port); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); if (bind(s, (void *)&a, sizeof(a)) || listen(s, 50)) printf("port %d: error %d\n", port, WSAGetLastError()); return s; }
static DWORD WINAPI http_one(void *arg)
{
    SOCKET s = (SOCKET)arg; char b[2000], h[200]; int n = recv(s, b, sizeof(b) - 1, 0); if (n > 0) { b[n] = 0; if (strstr(b, "list.crl")) { sprintf(h, "HTTP/1.1 200 OK\r\nContent-Type: application/pkix-crl\r\nContent-Length: %d\r\nConnection: close\r\n\r\n", crl_len); send(s, h, (int)strlen(h), 0); send(s, crl, crl_len, 0); }
    else { strcpy(h, "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"); send(s, h, (int)strlen(h), 0); } } shutdown(s, SD_SEND); recv(s, b, 1, 0); closesocket(s); return 0;
}
static DWORD WINAPI http(void *arg) { SOCKET l = (SOCKET)arg, s; while ((s = accept(l, 0, 0)) != INVALID_SOCKET) CloseHandle(CreateThread(0, 0, http_one, (void *)s, 0, 0)); return 0; }
static DWORD WINAPI silent(void *arg) { SOCKET l = (SOCKET)arg; while (accept(l, 0, 0) != INVALID_SOCKET); return 0; }
struct conn { SOCKET s; int n, start_tls; };
static DWORD WINAPI tls_one(void *arg)
{
    struct conn *c = arg; char *buf = malloc(70000); int have = 0, n; CtxtHandle x; BOOL first = TRUE; SECURITY_STATUS st; ULONG attr; TimeStamp ts; DWORD to = 20000; setsockopt(c->s, SOL_SOCKET, SO_RCVTIMEO, (char *)&to, sizeof(to));
    if (c->start_tls) { unsigned char r[] = {0x30, 0x0c, 2, 1, 1, 0x78, 7, 10, 1, 0, 4, 0, 4, 0}; n = recv(c->s, buf, 70000, 0); if (n < 5) goto done; for (st = 0; st < n - 3; st++) if (buf[st] == 2 && buf[st + 1] == 1) { r[4] = buf[st + 2]; break; } send(c->s, (char *)r, sizeof(r), 0); }
    for (;;)
    {
        SecBuffer in[2] = {{0, SECBUFFER_TOKEN, buf}, {0, SECBUFFER_EMPTY, 0}}, out[2] = {{0, SECBUFFER_TOKEN, 0}, {0, SECBUFFER_ALERT, 0}}; SecBufferDesc id = {SECBUFFER_VERSION, 2, in}, od = {SECBUFFER_VERSION, 2, out};
        if ((n = recv(c->s, buf + have, 70000 - have, 0)) <= 0) break;
        have += n; in[0].cbBuffer = have; st = AcceptSecurityContext(&server_cred[c->n], first ? NULL : &x, &id, SB, 0, first ? &x : NULL, &od, &attr, &ts); if (st == SEC_E_INCOMPLETE_MESSAGE) continue;
        if (first && FAILED(st)) { printf("server %s: %08lx\n", names[c->n], st); break; } first = FALSE; if (out[0].cbBuffer && out[0].pvBuffer) { send(c->s, out[0].pvBuffer, out[0].cbBuffer, 0); FreeContextBuffer(out[0].pvBuffer); }
        have = 0; if (st != SEC_I_CONTINUE_NEEDED) { if (!st) recv(c->s, buf, 100, 0); break; }
    }
    if (!first) DeleteSecurityContext(&x);
done: closesocket(c->s); free(buf); free(c); return 0;
}
static DWORD WINAPI tls(void *arg) { struct conn *l = arg, *c; for (;;) { c = malloc(sizeof(*c)); *c = *l; if ((c->s = accept(l->s, 0, 0)) == INVALID_SOCKET) return 0; CloseHandle(CreateThread(0, 0, tls_one, c, 0, 0)); } }
static void one(int n, const WCHAR *target, DWORD flags, DWORD req)
{
    SCHANNEL_CRED o = {0}; CredHandle c; CtxtHandle ctx; SECURITY_STATUS st; static char buf[70000]; int have = 0, first = 1, r, i; char tail[64] = "-"; DWORD attr, t0; TimeStamp ts; struct sockaddr_in a = {0}; SOCKET s = socket(AF_INET, SOCK_STREAM, 0);
    a.sin_family = AF_INET; a.sin_port = htons(9700 + n); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); if (connect(s, (void *)&a, sizeof(a))) { printf("no connection\n"); return; }
    o.dwVersion = SCHANNEL_CRED_VERSION; o.dwFlags = flags | SCH_CRED_NO_DEFAULT_CREDS; if ((st = AcquireCredentialsHandleW(NULL, (WCHAR *)UNISP_NAME_W, SECPKG_CRED_OUTBOUND, NULL, &o, NULL, NULL, &c, &ts))) { printf("credentials %08lx\n", st); return; } t0 = GetTickCount();
    for (;;)
    {
        SecBuffer in[2] = {{have, SECBUFFER_TOKEN, buf}, {0, SECBUFFER_EMPTY, 0}}, out[2] = {{0, SECBUFFER_TOKEN, 0}, {0, SECBUFFER_ALERT, 0}}; SecBufferDesc id = {SECBUFFER_VERSION, 2, in}, od = {SECBUFFER_VERSION, 2, out};
        st = InitializeSecurityContextW(&c, first ? NULL : &ctx, (WCHAR *)target, CB | req, 0, 0, first ? NULL : &id, 0, first ? &ctx : NULL, &od, &attr, &ts); if (st == SEC_E_INCOMPLETE_MESSAGE) goto more; if (first && FAILED(st)) break; first = 0;
        if (out[0].cbBuffer && out[0].pvBuffer) { send(s, out[0].pvBuffer, out[0].cbBuffer, 0); FreeContextBuffer(out[0].pvBuffer); }
        if (out[1].cbBuffer && out[1].pvBuffer) { tail[0] = 0; for (i = 0; i < (int)out[1].cbBuffer && i < 8; i++) sprintf(tail + strlen(tail), "%02x", ((BYTE *)out[1].pvBuffer)[i]); FreeContextBuffer(out[1].pvBuffer); }
        have = 0; if (st != SEC_I_CONTINUE_NEEDED) break;
more:   if ((r = recv(s, buf + have, sizeof(buf) - have, 0)) <= 0) { strcpy(tail, "server closes"); break; } have += r;
    }
    printf("%-10s name %-14ls flags %05lx%s: %08lx alert %s, %lu s\n", names[n], target, flags, req ? " manual" : "", st, tail, (GetTickCount() - t0 + 500) / 1000); fflush(stdout); if (!first) DeleteSecurityContext(&ctx); closesocket(s); FreeCredentialsHandle(&c);
}
static BOOLEAN __cdecl verify(LDAP *ld, const CERT_CONTEXT **c) { called++; return answer; }
static void ldap(int n, const char *host, int mode, int start_tls, int connect_first)
{
    LDAP *ld = start_tls ? ldap_initA((char *)host, 9750 + n) : ldap_sslinitA((char *)host, 9700 + n, 1); ULONG v = 3, r = 0, r2 = 0; struct l_timeval tv = {20, 0}; DWORD t = GetTickCount(); if (!ld) return; called = 0; answer = mode == 1;
    ldap_set_optionW(ld, LDAP_OPT_PROTOCOL_VERSION, &v); if (mode < 2) ldap_set_optionW(ld, SERVER_CERTIFICATE, (void *)&verify); if (!start_tls || connect_first) r = ldap_connect(ld, &tv); if (start_tls) r2 = ldap_start_tls_sW(ld, NULL, NULL, NULL, NULL);
    printf("ldap %-9s host %-10s callback %-5s %s%s: connect %lx start_tls %lx called %d, %lu s\n", names[n], host, mode == 2 ? "none" : mode ? "TRUE" : "FALSE", start_tls ? "StartTLS" : "SSL", connect_first ? " after connect" : "", r, r2, called, (GetTickCount() - t + 500) / 1000); fflush(stdout); ldap_unbind(ld);
}
int main(int argc, char **argv)
{
    static const DWORD rev[] = {0, 0x100, 0x200, 0x400, 0x200 | 0x800, 0x200 | 0x1000, 0x200 | 0x1800, 0x400 | 0x1800}; WSADATA w; int i, j, m, quick = argc > 1 && !strcmp(argv[1], "quick"), memory = argc > 1 && !strcmp(argv[1], "memory"), lists = argc > 1 && !strcmp(argv[1], "lists"), from = lists ? GONE2 : 0, to = lists ? COUNT : GONE2; static char buf[20000]; WSAStartup(0x202, &w); crl_len = load("list", "crl", crl, sizeof(crl));
    CreateThread(0, 0, http, (void *)open_port(9780), 0, 0); CreateThread(0, 0, silent, (void *)open_port(9781), 0, 0);
    for (i = from; i < to; i++)
    {
        CRYPT_DATA_BLOB b = {load(names[i], "pfx", buf, sizeof(buf)), (BYTE *)buf}; SCHANNEL_CRED o = {0}; TimeStamp ts; SECURITY_STATUS st; struct conn *c; if (!(stores[i] = PFXImportCertStore(&b, L"x", 0x200))) { printf("%s: import %lx\n", names[i], GetLastError()); continue; }
        certs[i] = CertFindCertificateInStore(stores[i], X509_ASN_ENCODING, 0, CERT_FIND_HAS_PRIVATE_KEY, NULL, NULL); if (!certs[i]) certs[i] = CertEnumCertificatesInStore(stores[i], NULL); o.dwVersion = SCHANNEL_CRED_VERSION; o.cCreds = 1; o.paCred = &certs[i]; o.grbitEnabledProtocols = SP_PROT_TLS1_2_SERVER;
        if ((st = AcquireCredentialsHandleW(NULL, (WCHAR *)UNISP_NAME_W, SECPKG_CRED_INBOUND, NULL, &o, NULL, NULL, &server_cred[i], &ts))) printf("%s: server credentials %lx\n", names[i], st);
        for (j = 0; j < 2; j++) { c = malloc(sizeof(*c)); c->n = i; c->start_tls = j; c->s = open_port((j ? 9750 : 9700) + i); CreateThread(0, 0, tls, c, 0, 0); }
    }
    if (lists) /* these have an issuer of their own (root2.cer), and no list of it was ever read */
    {
        printf("-- no list of this issuer can be had\n"); for (j = 0; j < 2; j++) for (i = from; i < to; i++) { one(i, L"localhost", 0x200, 0); one(i, L"wrong.example", 0x200, 0); }
        for (i = from; i < SILENT3; i++) for (j = 0; j < 8; j++) one(i, L"localhost", rev[j], 0);
        one(SILENT3, L"localhost", 0x200 | 0x1000, 0); goto done;
    }
    printf("-- order and reasons, name right and wrong, without and with the check for revoked ones\n");
    for (i = 0; i < to; i++) if (i != SILENT && i != SILENT2) for (j = 0; j < 2; j++) { one(i, L"localhost", j ? 0x200 : 0, 0); one(i, L"wrong.example", j ? 0x200 : 0, 0); }
    printf("-- revocation flags\n"); for (i = 0; i < COUNT; i++) if (i == GOOD || i == REVOKED || i == NOLIST || i == SILENT || i == GONE || i == CLOSED) for (j = 0; j < 8; j++) if (!quick || i != SILENT || j == 0 || j == 2 || j == 6) one(i, L"localhost", rev[j], 0);
    one(SILENT2, L"wrong.example", 0x200, 0); one(SILENT2, L"localhost", 0x200, MAN);
    if (memory) { static const int wait[] = {0, 0, 10, 10, 10, 10, 10, 60}; printf("-- how long is a silent list server remembered\n"); for (i = 0; i < 8; i++) { Sleep(wait[i] * 1000); printf("after %d s more: ", wait[i]); one(SILENT, L"localhost", 0x200, 0); } }
    printf("-- LDAP\n"); for (m = 2; m >= 0; m--) for (j = 0; j < 2; j++) { ldap(GOOD, "localhost", m, j, 0); ldap(GOOD, "127.0.0.1", m, j, 0); ldap(EXPIRED, "localhost", m, j, 0); ldap(REVOKED, "localhost", m, j, 0); } ldap(GOOD, "localhost", 2, 1, 1); ldap(GOOD, "localhost", 0, 1, 1);
done:
    for (i = from; i < to; i++) /* the keys were put into the key store of the user by the import */
    {
        CRYPT_KEY_PROV_INFO *pi = (void *)buf; DWORD n = sizeof(buf); NCRYPT_PROV_HANDLE p; NCRYPT_KEY_HANDLE k; HCRYPTPROV h; if (!certs[i] || !CertGetCertificateContextProperty(certs[i], CERT_KEY_PROV_INFO_PROP_ID, pi, &n)) continue; FreeCredentialsHandle(&server_cred[i]);
        if (pi->dwProvType) { if (!CryptAcquireContextW(&h, pi->pwszContainerName, pi->pwszProvName, pi->dwProvType, CRYPT_DELETEKEYSET)) printf("key %s not deleted: %lx\n", names[i], GetLastError()); } else if (NCryptOpenStorageProvider(&p, pi->pwszProvName, 0) || NCryptOpenKey(p, &k, pi->pwszContainerName, 0, 0) || NCryptDeleteKey(k, 0)) printf("key %s not deleted\n", names[i]);
    }
    printf("done\n"); return 0;
}

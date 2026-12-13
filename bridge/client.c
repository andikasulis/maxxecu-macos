/* Wine-side transport to ftdi-bridge. Each calling thread gets its own
 * localhost TCP connection, so a blocking FT_Read on one thread doesn't
 * stall FT_Write on another.
 *
 * Based on ftd2xx.c from hardparking/link-ecu-linux-tuning (MIT). */
#include <ws2tcpip.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "client.h"

static INIT_ONCE init_once = INIT_ONCE_STATIC_INIT;
static DWORD tls_index = TLS_OUT_OF_INDEXES;
static unsigned short bridge_port = BRIDGE_DEFAULT_PORT;
static char trace_path[MAX_PATH];
static CRITICAL_SECTION trace_lock;

static BOOL CALLBACK init_client(INIT_ONCE *once, void *param, void **ctx)
{
    WSADATA wsa;
    char buf[16];

    InitializeCriticalSection(&trace_lock);
    if (!GetEnvironmentVariableA("FTD2XX_TRACE", trace_path, sizeof(trace_path))) trace_path[0] = 0;
    if (GetEnvironmentVariableA("FTDI_BRIDGE_PORT", buf, sizeof(buf)) && atoi(buf) > 0)
        bridge_port = (unsigned short)atoi(buf);
    if (WSAStartup(MAKEWORD(2, 2), &wsa)) return FALSE;
    tls_index = TlsAlloc();
    return tls_index != TLS_OUT_OF_INDEXES;
}

static BOOL client_ready(void)
{
    return InitOnceExecuteOnce(&init_once, init_client, NULL, NULL);
}

void trace(const char *fmt, ...)
{
    char line[512];
    va_list ap;
    HANDLE f;
    DWORD n;
    int len;

    if (!client_ready() || !trace_path[0]) return;
    len = snprintf(line, sizeof(line), "%5lu ", GetCurrentThreadId());
    va_start(ap, fmt);
    len += vsnprintf(line + len, sizeof(line) - len - 2, fmt, ap);
    va_end(ap);
    if (len > (int)sizeof(line) - 2) len = sizeof(line) - 2;
    line[len++] = '\r';
    line[len++] = '\n';
    EnterCriticalSection(&trace_lock);
    f = CreateFileA(trace_path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS,
                    FILE_ATTRIBUTE_NORMAL, NULL);
    if (f != INVALID_HANDLE_VALUE)
    {
        WriteFile(f, line, len, &n, NULL);
        CloseHandle(f);
    }
    LeaveCriticalSection(&trace_lock);
}

static void drop_socket(SOCKET s);

static SOCKET get_socket(void)
{
    SOCKET s;
    struct sockaddr_in addr;
    int one = 1;

    if (!client_ready()) return INVALID_SOCKET;
    s = (SOCKET)(ULONG_PTR)TlsGetValue(tls_index);
    if (s) return s;

    s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return s;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(bridge_port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(s, (struct sockaddr *)&addr, sizeof(addr)))
    {
        closesocket(s);
        return INVALID_SOCKET;
    }
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (char *)&one, sizeof(one));
    TlsSetValue(tls_index, (void *)(ULONG_PTR)s);
    return s;
}

void client_thread_detach(void)
{
    SOCKET s;

    if (tls_index == TLS_OUT_OF_INDEXES) return;
    s = (SOCKET)(ULONG_PTR)TlsGetValue(tls_index);
    if (s) drop_socket(s);
}

static void drop_socket(SOCKET s)
{
    closesocket(s);
    TlsSetValue(tls_index, NULL);
}

static BOOL send_all(SOCKET s, const void *buf, DWORD len)
{
    const char *p = buf;
    while (len)
    {
        int n = send(s, p, (int)len, 0);
        if (n <= 0) return FALSE;
        p += n;
        len -= (DWORD)n;
    }
    return TRUE;
}

static BOOL recv_all(SOCKET s, void *buf, DWORD len)
{
    char *p = buf;
    while (len)
    {
        int n = recv(s, p, (int)len, 0);
        if (n <= 0) return FALSE;
        p += n;
        len -= (DWORD)n;
    }
    return TRUE;
}

FT_STATUS bridge_call(struct bridge_req *req, const void *data, struct bridge_resp *resp,
                      void *out, DWORD out_max)
{
    SOCKET s = get_socket();
    DWORD keep;
    char sink[256];

    if (s == INVALID_SOCKET) return FT_OTHER_ERROR;
    if (!send_all(s, req, sizeof(*req)) || (req->len && !send_all(s, data, req->len)) ||
        !recv_all(s, resp, sizeof(*resp)))
        goto fail;
    keep = min(resp->len, out_max);
    if (keep && !recv_all(s, out, keep)) goto fail;
    for (DWORD left = resp->len - keep; left; )
    {
        DWORD n = min(left, (DWORD)sizeof(sink));
        if (!recv_all(s, sink, n)) goto fail;
        left -= n;
    }
    return resp->status;

fail:
    drop_socket(s);
    return FT_IO_ERROR;
}

FT_STATUS bridge_simple(UINT op, FT_HANDLE h, UINT a0, UINT a1, UINT a2)
{
    struct bridge_req req = { op, HANDLE_ID(h), a0, a1, a2, 0 };
    struct bridge_resp resp;
    return bridge_call(&req, NULL, &resp, NULL, 0);
}

FT_STATUS bridge_value(UINT op, FT_HANDLE h, UINT a0, DWORD *val)
{
    struct bridge_req req = { op, HANDLE_ID(h), a0 };
    struct bridge_resp resp;
    FT_STATUS st = bridge_call(&req, NULL, &resp, NULL, 0);

    if (val) *val = st == FT_OK ? resp.val0 : 0;
    return st;
}

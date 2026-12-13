/* Drop-in ftd2xx64.dll for MaxxECU MTune under Wine. MTune talks to its
 * FT230X through FTDI's .NET wrapper (FTD2XX_NET.dll), which resolves 55
 * FT_* functions by name and loads this DLL instead of FTDI's. Each call is
 * forwarded to the native ftdi-bridge over localhost TCP.
 *
 * Calls the bridge can't do return FT_NOT_SUPPORTED, so FTD2XX_NET never
 * shows its "failed to load function" box. Set FTD2XX_TRACE to a file path
 * to log every call. */
#include <string.h>
#include "client.h"
#include "events.h"

#define DRIVER_VERSION  0x00021236  /* 2.12.36, the CDM driver MTune ships */
#define LIBRARY_VERSION 0x00030211  /* 3.02.11, FTDI's ftd2xx64.dll it replaces */

#define FT_OPEN_BY_SERIAL_NUMBER 1
#define FT_OPEN_BY_DESCRIPTION   2
#define FT_OPEN_BY_LOCATION      4

typedef struct {
    ULONG Flags;
    ULONG Type;
    ULONG ID;
    DWORD LocId;
    char SerialNumber[16];
    char Description[64];
    FT_HANDLE ftHandle;
} FT_DEVICE_LIST_INFO_NODE;

#define EXPORT __declspec(dllexport)

static FT_STATUS traced(const char *name, FT_HANDLE h, FT_STATUS st)
{
    trace("%s h=%x -> %lu", name, HANDLE_ID(h), st);
    return st;
}

/* ---------- device list ---------- */

EXPORT FT_STATUS WINAPI FT_CreateDeviceInfoList(LPDWORD num)
{
    struct bridge_req req = { OP_LIST };
    struct bridge_resp resp;
    FT_STATUS st = bridge_call(&req, NULL, &resp, NULL, 0);

    if (num) *num = st == FT_OK ? resp.val0 : 0;
    trace("FT_CreateDeviceInfoList -> %lu, %lu device(s)", st, num ? *num : 0);
    /* no bridge running looks like "no devices", not a failure */
    return st == FT_IO_ERROR || st == FT_OTHER_ERROR ? FT_OK : st;
}

static FT_STATUS device_info(DWORD index, struct bridge_resp *resp, struct bridge_info *info)
{
    struct bridge_req req = { OP_INFO, 0, index };

    memset(info, 0, sizeof(*info));
    return bridge_call(&req, NULL, resp, info, sizeof(*info));
}

EXPORT FT_STATUS WINAPI FT_GetDeviceInfoDetail(DWORD index, LPDWORD flags, LPDWORD type, LPDWORD id,
                                               LPDWORD loc_id, LPVOID serial, LPVOID description,
                                               FT_HANDLE *handle)
{
    struct bridge_resp resp;
    struct bridge_info info;
    FT_STATUS st = device_info(index, &resp, &info);

    trace("FT_GetDeviceInfoDetail %lu -> %lu '%s' '%s'", index, st, info.serial, info.description);
    if (st != FT_OK) return st;
    if (flags) *flags = resp.val0;
    if (type) *type = resp.val1;
    if (id) *id = resp.val2;
    if (loc_id) *loc_id = info.loc_id;
    if (serial) memcpy(serial, info.serial, sizeof(info.serial));
    if (description) memcpy(description, info.description, sizeof(info.description));
    if (handle) *handle = NULL;  /* handles only come from FT_Open */
    return FT_OK;
}

EXPORT FT_STATUS WINAPI FT_GetDeviceInfoList(FT_DEVICE_LIST_INFO_NODE *dest, LPDWORD num)
{
    DWORD n = 0;
    FT_STATUS st = FT_CreateDeviceInfoList(&n);

    for (DWORD i = 0; st == FT_OK && dest && i < n; i++)
    {
        memset(&dest[i], 0, sizeof(dest[i]));
        st = FT_GetDeviceInfoDetail(i, &dest[i].Flags, &dest[i].Type, &dest[i].ID, &dest[i].LocId,
                                    dest[i].SerialNumber, dest[i].Description, &dest[i].ftHandle);
    }
    if (num) *num = n;
    return st;
}

/* FTD2XX_NET looks this name up; FTDI's DLL has no such export. */
EXPORT FT_STATUS WINAPI FT_GetDeviceInfoListDetail(FT_DEVICE_LIST_INFO_NODE *dest, LPDWORD num)
{
    return FT_GetDeviceInfoList(dest, num);
}

/* ---------- open / close ---------- */

EXPORT FT_STATUS WINAPI FT_Open(int index, FT_HANDLE *handle)
{
    struct bridge_req req = { OP_OPEN, 0, (UINT)index };
    struct bridge_resp resp;
    FT_STATUS st;

    if (!handle) return FT_INVALID_PARAMETER;
    st = bridge_call(&req, NULL, &resp, NULL, 0);
    *handle = st == FT_OK ? (FT_HANDLE)(ULONG_PTR)resp.val0 : NULL;
    trace("FT_Open %d -> %lu h=%x", index, st, HANDLE_ID(*handle));
    return st;
}

static BOOL device_matches(DWORD index, PVOID arg, DWORD flags)
{
    struct bridge_resp resp;
    struct bridge_info info;

    if (device_info(index, &resp, &info) != FT_OK) return FALSE;
    if (flags & FT_OPEN_BY_SERIAL_NUMBER) return !strncmp(info.serial, arg, sizeof(info.serial));
    if (flags & FT_OPEN_BY_DESCRIPTION) return !strncmp(info.description, arg, sizeof(info.description));
    if (flags & FT_OPEN_BY_LOCATION) return info.loc_id == (DWORD)(ULONG_PTR)arg;
    return FALSE;
}

EXPORT FT_STATUS WINAPI FT_OpenEx(PVOID arg, DWORD flags, FT_HANDLE *handle)
{
    DWORD n = 0;

    if (!handle) return FT_INVALID_PARAMETER;
    *handle = NULL;
    trace("FT_OpenEx flags=%lu arg='%s'", flags,
          flags & FT_OPEN_BY_LOCATION || !arg ? "" : (const char *)arg);
    FT_CreateDeviceInfoList(&n);
    for (DWORD i = 0; i < n; i++)
        if (device_matches(i, arg, flags)) return FT_Open((int)i, handle);
    return FT_DEVICE_NOT_FOUND;
}

EXPORT FT_STATUS WINAPI FT_Close(FT_HANDLE h)
{
    events_forget(h);
    return traced("FT_Close", h, bridge_simple(OP_CLOSE, h, 0, 0, 0));
}

/* ---------- data ---------- */

EXPORT FT_STATUS WINAPI FT_Read(FT_HANDLE h, LPVOID buf, DWORD len, LPDWORD read)
{
    struct bridge_req req = { OP_READ, HANDLE_ID(h), len };
    struct bridge_resp resp;
    FT_STATUS st;

    if (read) *read = 0;
    if (len > BRIDGE_MAX_IO) req.arg0 = len = BRIDGE_MAX_IO;
    st = bridge_call(&req, NULL, &resp, buf, len);
    if (read && st == FT_OK) *read = min(resp.len, len);
    trace("FT_Read h=%x %lu -> %lu got %lu", HANDLE_ID(h), len, st, st == FT_OK ? min(resp.len, len) : 0);
    return st;
}

EXPORT FT_STATUS WINAPI FT_Write(FT_HANDLE h, LPVOID buf, DWORD len, LPDWORD written)
{
    struct bridge_req req = { OP_WRITE, HANDLE_ID(h) };
    struct bridge_resp resp;
    FT_STATUS st;

    if (written) *written = 0;
    if (len > BRIDGE_MAX_IO) len = BRIDGE_MAX_IO;
    req.len = len;
    st = bridge_call(&req, buf, &resp, NULL, 0);
    if (written && st == FT_OK) *written = resp.val0;
    trace("FT_Write h=%x %lu -> %lu", HANDLE_ID(h), len, st);
    return st;
}

EXPORT FT_STATUS WINAPI FT_GetQueueStatus(FT_HANDLE h, DWORD *rx)
{
    return bridge_value(OP_QUEUE, h, 0, rx);
}

EXPORT FT_STATUS WINAPI FT_GetStatus(FT_HANDLE h, DWORD *rx, DWORD *tx, DWORD *event)
{
    FT_STATUS st = bridge_value(OP_QUEUE, h, 0, rx);

    if (tx) *tx = 0;   /* ftdi_write_data returns once the bytes are sent */
    if (event) *event = events_take(h);
    return st;
}

EXPORT FT_STATUS WINAPI FT_Purge(FT_HANDLE h, ULONG mask)
{
    return traced("FT_Purge", h, bridge_simple(OP_PURGE, h, mask, 0, 0));
}

EXPORT FT_STATUS WINAPI FT_SetTimeouts(FT_HANDLE h, ULONG read_ms, ULONG write_ms)
{
    trace("FT_SetTimeouts h=%x %lu %lu", HANDLE_ID(h), read_ms, write_ms);
    return bridge_simple(OP_TIMEOUTS, h, read_ms, write_ms, 0);
}

EXPORT FT_STATUS WINAPI FT_SetEventNotification(FT_HANDLE h, DWORD mask, PVOID event)
{
    trace("FT_SetEventNotification h=%x mask=%lu", HANDLE_ID(h), mask);
    return events_watch(h, mask, (HANDLE)event);
}

/* ---------- line settings ---------- */

EXPORT FT_STATUS WINAPI FT_SetBaudRate(FT_HANDLE h, ULONG baud)
{
    trace("FT_SetBaudRate h=%x %lu", HANDLE_ID(h), baud);
    return bridge_simple(OP_BAUD, h, baud, 0, 0);
}

EXPORT FT_STATUS WINAPI FT_SetDataCharacteristics(FT_HANDLE h, UCHAR bits, UCHAR stop, UCHAR parity)
{
    trace("FT_SetDataCharacteristics h=%x %u %u %u", HANDLE_ID(h), bits, stop, parity);
    return bridge_simple(OP_DATACHAR, h, bits, stop, parity);
}

EXPORT FT_STATUS WINAPI FT_SetFlowControl(FT_HANDLE h, USHORT flow, UCHAR xon, UCHAR xoff)
{
    trace("FT_SetFlowControl h=%x 0x%x", HANDLE_ID(h), flow);
    return bridge_simple(OP_FLOW, h, flow, xon, xoff);
}

EXPORT FT_STATUS WINAPI FT_SetDtr(FT_HANDLE h) { return traced("FT_SetDtr", h, bridge_simple(OP_MODEM_LINES, h, MODEM_DTR, 1, 0)); }
EXPORT FT_STATUS WINAPI FT_ClrDtr(FT_HANDLE h) { return traced("FT_ClrDtr", h, bridge_simple(OP_MODEM_LINES, h, MODEM_DTR, 0, 0)); }
EXPORT FT_STATUS WINAPI FT_SetRts(FT_HANDLE h) { return traced("FT_SetRts", h, bridge_simple(OP_MODEM_LINES, h, MODEM_RTS, 1, 0)); }
EXPORT FT_STATUS WINAPI FT_ClrRts(FT_HANDLE h) { return traced("FT_ClrRts", h, bridge_simple(OP_MODEM_LINES, h, MODEM_RTS, 0, 0)); }
EXPORT FT_STATUS WINAPI FT_SetBreakOn(FT_HANDLE h) { return traced("FT_SetBreakOn", h, bridge_simple(OP_BREAK, h, 1, 0, 0)); }
EXPORT FT_STATUS WINAPI FT_SetBreakOff(FT_HANDLE h) { return traced("FT_SetBreakOff", h, bridge_simple(OP_BREAK, h, 0, 0, 0)); }

EXPORT FT_STATUS WINAPI FT_GetModemStatus(FT_HANDLE h, ULONG *status)
{
    DWORD v = 0;
    FT_STATUS st = bridge_value(OP_MODEM_STATUS, h, 0, &v);

    if (status) *status = v;
    return st;
}

EXPORT FT_STATUS WINAPI FT_SetChars(FT_HANDLE h, UCHAR event_ch, UCHAR event_on, UCHAR error_ch, UCHAR error_on)
{
    return traced("FT_SetChars", h, FT_OK);  /* only affects event timing; the poller doesn't use it */
}

EXPORT FT_STATUS WINAPI FT_SetLatencyTimer(FT_HANDLE h, UCHAR ms)
{
    trace("FT_SetLatencyTimer h=%x %u", HANDLE_ID(h), ms);
    return bridge_simple(OP_LATENCY, h, ms, 0, 0);
}

EXPORT FT_STATUS WINAPI FT_GetLatencyTimer(FT_HANDLE h, PUCHAR ms)
{
    DWORD v = 0;
    FT_STATUS st = bridge_value(OP_GET_LATENCY, h, 0, &v);

    if (ms) *ms = (UCHAR)v;
    return st;
}

EXPORT FT_STATUS WINAPI FT_SetBitMode(FT_HANDLE h, UCHAR mask, UCHAR mode)
{
    trace("FT_SetBitMode h=%x mask=0x%x mode=0x%x", HANDLE_ID(h), mask, mode);
    return bridge_simple(OP_BITMODE, h, mask, mode, 0);
}

EXPORT FT_STATUS WINAPI FT_GetBitMode(FT_HANDLE h, PUCHAR pins)
{
    DWORD v = 0;
    FT_STATUS st = bridge_value(OP_GET_BITMODE, h, 0, &v);

    if (pins) *pins = (UCHAR)v;
    return st;
}

/* ---------- device ---------- */

EXPORT FT_STATUS WINAPI FT_GetDeviceInfo(FT_HANDLE h, ULONG *type, LPDWORD id, PCHAR serial,
                                         PCHAR description, LPVOID dummy)
{
    struct bridge_req req = { OP_HINFO, HANDLE_ID(h) };
    struct bridge_resp resp;
    struct bridge_info info;
    FT_STATUS st;

    memset(&info, 0, sizeof(info));
    st = bridge_call(&req, NULL, &resp, &info, sizeof(info));
    trace("FT_GetDeviceInfo h=%x -> %lu '%s' '%s'", HANDLE_ID(h), st, info.serial, info.description);
    if (st != FT_OK) return st;
    if (type) *type = resp.val1;
    if (id) *id = resp.val2;
    if (serial) memcpy(serial, info.serial, sizeof(info.serial));
    if (description) memcpy(description, info.description, sizeof(info.description));
    return FT_OK;
}

EXPORT FT_STATUS WINAPI FT_ResetDevice(FT_HANDLE h) { return traced("FT_ResetDevice", h, bridge_simple(OP_RESET, h, 0, 0, 0)); }
EXPORT FT_STATUS WINAPI FT_ResetPort(FT_HANDLE h) { return traced("FT_ResetPort", h, bridge_simple(OP_RESET, h, 0, 0, 0)); }
EXPORT FT_STATUS WINAPI FT_CyclePort(FT_HANDLE h) { return traced("FT_CyclePort", h, bridge_simple(OP_RESET, h, 0, 0, 0)); }

EXPORT FT_STATUS WINAPI FT_ReadEE(FT_HANDLE h, DWORD offset, LPWORD value)
{
    DWORD v = 0;
    FT_STATUS st = bridge_value(OP_EE_READ, h, offset, &v);

    if (value) *value = (WORD)v;
    trace("FT_ReadEE h=%x %lu -> %lu 0x%04lx", HANDLE_ID(h), offset, st, v);
    return st;
}

EXPORT FT_STATUS WINAPI FT_GetDriverVersion(FT_HANDLE h, LPDWORD version)
{
    if (version) *version = DRIVER_VERSION;
    return traced("FT_GetDriverVersion", h, FT_OK);
}

EXPORT FT_STATUS WINAPI FT_GetLibraryVersion(LPDWORD version)
{
    if (version) *version = LIBRARY_VERSION;
    return traced("FT_GetLibraryVersion", NULL, FT_OK);
}

EXPORT FT_STATUS WINAPI FT_GetComPortNumber(FT_HANDLE h, LPLONG port)
{
    if (port) *port = -1;   /* no virtual COM port: D2XX only */
    return traced("FT_GetComPortNumber", h, FT_OK);
}

/* Accepted and ignored: they tune the Windows driver, not the device. */
EXPORT FT_STATUS WINAPI FT_SetUSBParameters(FT_HANDLE h, ULONG in, ULONG out) { return traced("FT_SetUSBParameters", h, FT_OK); }
EXPORT FT_STATUS WINAPI FT_SetDeadmanTimeout(FT_HANDLE h, ULONG ms) { return traced("FT_SetDeadmanTimeout", h, FT_OK); }
EXPORT FT_STATUS WINAPI FT_SetResetPipeRetryCount(FT_HANDLE h, DWORD n) { return traced("FT_SetResetPipeRetryCount", h, FT_OK); }
EXPORT FT_STATUS WINAPI FT_StopInTask(FT_HANDLE h) { return traced("FT_StopInTask", h, FT_OK); }
EXPORT FT_STATUS WINAPI FT_RestartInTask(FT_HANDLE h) { return traced("FT_RestartInTask", h, FT_OK); }
EXPORT FT_STATUS WINAPI FT_Rescan(void) { return traced("FT_Rescan", NULL, FT_OK); }
EXPORT FT_STATUS WINAPI FT_Reload(WORD vid, WORD pid) { return traced("FT_Reload", NULL, FT_OK); }

/* Not supported: EEPROM writes and vendor commands. MTune doesn't need
 * them to tune; refusing is safer than half-programming the FT230X. */
EXPORT FT_STATUS WINAPI FT_WriteEE(FT_HANDLE h, DWORD offset, WORD value) { return traced("FT_WriteEE", h, FT_NOT_SUPPORTED); }
EXPORT FT_STATUS WINAPI FT_EraseEE(FT_HANDLE h) { return traced("FT_EraseEE", h, FT_NOT_SUPPORTED); }
EXPORT FT_STATUS WINAPI FT_EE_Program(FT_HANDLE h, PVOID data) { return traced("FT_EE_Program", h, FT_NOT_SUPPORTED); }
EXPORT FT_STATUS WINAPI FT_EE_Read(FT_HANDLE h, PVOID data) { return traced("FT_EE_Read", h, FT_NOT_SUPPORTED); }
EXPORT FT_STATUS WINAPI FT_EE_UASize(FT_HANDLE h, LPDWORD size) { if (size) *size = 0; return traced("FT_EE_UASize", h, FT_NOT_SUPPORTED); }
EXPORT FT_STATUS WINAPI FT_EE_UAWrite(FT_HANDLE h, PUCHAR data, DWORD len) { return traced("FT_EE_UAWrite", h, FT_NOT_SUPPORTED); }
EXPORT FT_STATUS WINAPI FT_EE_UARead(FT_HANDLE h, PUCHAR data, DWORD len, LPDWORD read) { if (read) *read = 0; return traced("FT_EE_UARead", h, FT_NOT_SUPPORTED); }
EXPORT FT_STATUS WINAPI FT_EEPROM_Read(FT_HANDLE h, void *data, DWORD size, char *m, char *mid, char *d, char *s) { return traced("FT_EEPROM_Read", h, FT_NOT_SUPPORTED); }
EXPORT FT_STATUS WINAPI FT_EEPROM_Program(FT_HANDLE h, void *data, DWORD size, char *m, char *mid, char *d, char *s) { return traced("FT_EEPROM_Program", h, FT_NOT_SUPPORTED); }
EXPORT FT_STATUS WINAPI FT_VendorCmdGet(FT_HANDLE h, UCHAR req, UCHAR *buf, USHORT len) { return traced("FT_VendorCmdGet", h, FT_NOT_SUPPORTED); }
EXPORT FT_STATUS WINAPI FT_VendorCmdSet(FT_HANDLE h, UCHAR req, UCHAR *buf, USHORT len) { return traced("FT_VendorCmdSet", h, FT_NOT_SUPPORTED); }
EXPORT FT_STATUS WINAPI FT_VendorCmdSetX(FT_HANDLE h, USHORT value, UCHAR *buf, USHORT len) { return traced("FT_VendorCmdSetX", h, FT_NOT_SUPPORTED); }

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, void *reserved)
{
    /* .NET calls FT_* from pool threads that come and go: close each
     * thread's bridge connection when it exits, or the bridge collects them */
    if (reason == DLL_THREAD_DETACH) client_thread_detach();
    return TRUE;
}

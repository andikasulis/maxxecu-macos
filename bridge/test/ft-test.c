/* Exercises ftd2xx64.dll under Wine against test/fake-bridge.py, which
 * pretends to be one MaxxECU (FT230X, serial MX000001) that echoes what is
 * written to it. Run with no bridge at all and pass "nobridge" to check
 * that a missing bridge looks like "no devices".
 *
 *   wine ft-test.exe [nobridge]
 */
#include <windows.h>
#include <stdio.h>
#include <string.h>

typedef ULONG FT_STATUS;
typedef PVOID FT_HANDLE;

#define FN(ret, name, args) typedef ret (WINAPI *name##_t) args; static name##_t p##name
FN(FT_STATUS, FT_CreateDeviceInfoList, (LPDWORD));
FN(FT_STATUS, FT_GetDeviceInfoDetail, (DWORD, LPDWORD, LPDWORD, LPDWORD, LPDWORD, LPVOID, LPVOID, FT_HANDLE *));
FN(FT_STATUS, FT_OpenEx, (PVOID, DWORD, FT_HANDLE *));
FN(FT_STATUS, FT_Close, (FT_HANDLE));
FN(FT_STATUS, FT_Read, (FT_HANDLE, LPVOID, DWORD, LPDWORD));
FN(FT_STATUS, FT_Write, (FT_HANDLE, LPVOID, DWORD, LPDWORD));
FN(FT_STATUS, FT_SetBaudRate, (FT_HANDLE, ULONG));
FN(FT_STATUS, FT_SetDataCharacteristics, (FT_HANDLE, UCHAR, UCHAR, UCHAR));
FN(FT_STATUS, FT_SetFlowControl, (FT_HANDLE, USHORT, UCHAR, UCHAR));
FN(FT_STATUS, FT_SetTimeouts, (FT_HANDLE, ULONG, ULONG));
FN(FT_STATUS, FT_SetLatencyTimer, (FT_HANDLE, UCHAR));
FN(FT_STATUS, FT_GetLatencyTimer, (FT_HANDLE, PUCHAR));
FN(FT_STATUS, FT_SetEventNotification, (FT_HANDLE, DWORD, PVOID));
FN(FT_STATUS, FT_GetQueueStatus, (FT_HANDLE, DWORD *));
FN(FT_STATUS, FT_GetStatus, (FT_HANDLE, DWORD *, DWORD *, DWORD *));
FN(FT_STATUS, FT_GetDeviceInfo, (FT_HANDLE, ULONG *, LPDWORD, PCHAR, PCHAR, LPVOID));
FN(FT_STATUS, FT_GetModemStatus, (FT_HANDLE, ULONG *));
FN(FT_STATUS, FT_Purge, (FT_HANDLE, ULONG));
FN(FT_STATUS, FT_EE_Read, (FT_HANDLE, PVOID));

static int failures;

static void check(int ok, const char *what)
{
    printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) failures++;
}

static BOOL load(void)
{
    HMODULE dll = LoadLibraryA("ftd2xx64.dll");
#define GET(name) if (!(p##name = (name##_t)GetProcAddress(dll, #name))) return FALSE
    if (!dll) return FALSE;
    GET(FT_CreateDeviceInfoList); GET(FT_GetDeviceInfoDetail); GET(FT_OpenEx); GET(FT_Close);
    GET(FT_Read); GET(FT_Write); GET(FT_SetBaudRate); GET(FT_SetDataCharacteristics);
    GET(FT_SetFlowControl); GET(FT_SetTimeouts); GET(FT_SetLatencyTimer); GET(FT_GetLatencyTimer);
    GET(FT_SetEventNotification); GET(FT_GetQueueStatus); GET(FT_GetStatus); GET(FT_GetDeviceInfo);
    GET(FT_GetModemStatus); GET(FT_Purge); GET(FT_EE_Read);
    return TRUE;
}

static void test_open_device(void)
{
    DWORD n = 0, flags, type, id, loc, got = 0, rx = 0, tx, ev = 0;
    char serial[16] = "", desc[64] = "", buf[16] = "";
    FT_HANDLE h = NULL, bad = NULL;
    UCHAR lat = 0;
    ULONG modem = 0, dtype = 0;
    HANDLE event = CreateEventA(NULL, FALSE, FALSE, NULL);
    DWORD t0;

    check(pFT_CreateDeviceInfoList(&n) == 0 && n == 1, "one device listed");
    check(pFT_GetDeviceInfoDetail(0, &flags, &type, &id, &loc, serial, desc, &h) == 0 &&
          type == 9 && id == 0x04039728 && !strcmp(serial, "MX000001") && !strcmp(desc, "MaxxECU"),
          "device 0 is a MaxxECU FT230X, 0403:9728");
    check(pFT_OpenEx("NOPE", 1, &bad) == 2 && !bad, "open by unknown serial -> FT_DEVICE_NOT_FOUND");
    check(pFT_OpenEx("MX000001", 1, &h) == 0 && h, "open by serial number");
    check(pFT_SetBaudRate(h, 115200) == 0, "set baud rate");
    check(pFT_SetDataCharacteristics(h, 8, 0, 0) == 0, "set 8N1");
    check(pFT_SetFlowControl(h, 0, 0x11, 0x13) == 0, "set no flow control");
    check(pFT_SetLatencyTimer(h, 2) == 0 && pFT_GetLatencyTimer(h, &lat) == 0 && lat == 2, "latency timer 2 ms");
    check(pFT_SetTimeouts(h, 300, 300) == 0, "set timeouts");
    check(pFT_SetEventNotification(h, 1, event) == 0, "event notification on RX");

    check(pFT_Write(h, "hello", 5, &got) == 0 && got == 5, "write 5 bytes");
    check(WaitForSingleObject(event, 1000) == WAIT_OBJECT_0, "RX event signalled");
    check(pFT_GetQueueStatus(h, &rx) == 0 && rx == 5, "5 bytes queued");
    check(pFT_GetStatus(h, &rx, &tx, &ev) == 0 && (ev & 1), "FT_GetStatus reports the RX event");
    check(pFT_Read(h, buf, 5, &got) == 0 && got == 5 && !memcmp(buf, "hello", 5), "read back 'hello'");

    t0 = GetTickCount();
    check(pFT_Read(h, buf, 3, &got) == 0 && got == 0, "read on empty queue returns 0 bytes");
    check(GetTickCount() - t0 >= 250, "... after the 300 ms read timeout");

    check(pFT_GetDeviceInfo(h, &dtype, &id, serial, desc, NULL) == 0 && dtype == 9 &&
          !strcmp(serial, "MX000001"), "device info from the open handle");
    check(pFT_GetModemStatus(h, &modem) == 0 && modem == 0x6030, "modem status");
    check(pFT_Purge(h, 3) == 0, "purge");
    check(pFT_EE_Read(h, NULL) == 17, "EEPROM programming calls -> FT_NOT_SUPPORTED");
    check(pFT_Close(h) == 0, "close");
    check(pFT_Close(h) == 1, "second close -> FT_INVALID_HANDLE");
    CloseHandle(event);
}

int main(int argc, char **argv)
{
    DWORD n = 99;

    if (!load())
    {
        printf("FAIL can't load ftd2xx64.dll and its exports\n");
        return 1;
    }
    if (argc > 1 && !strcmp(argv[1], "nobridge"))
        check(pFT_CreateDeviceInfoList(&n) == 0 && n == 0, "no bridge -> FT_OK, 0 devices");
    else
        test_open_device();
    printf("%s\n", failures ? "FAILED" : "ALL PASSED");
    return failures ? 1 : 0;
}

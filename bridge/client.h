/* Wine-side transport to ftdi-bridge, shared by the FT_* entry points. */
#ifndef FTDI_BRIDGE_CLIENT_H
#define FTDI_BRIDGE_CLIENT_H

#include <winsock2.h>
#include <windows.h>
#include "protocol.h"

typedef ULONG FT_STATUS;
typedef PVOID FT_HANDLE;

/* One round trip to the bridge. Response payload beyond out_max is dropped. */
FT_STATUS bridge_call(struct bridge_req *req, const void *data, struct bridge_resp *resp,
                      void *out, DWORD out_max);

/* A request with no payload either way. */
FT_STATUS bridge_simple(UINT op, FT_HANDLE h, UINT a0, UINT a1, UINT a2);

/* Same, returning resp.val0 through val (if non-NULL). */
FT_STATUS bridge_value(UINT op, FT_HANDLE h, UINT a0, DWORD *val);

/* Closes the calling thread's bridge connection; call on DLL_THREAD_DETACH. */
void client_thread_detach(void);

/* Appends a line to the file named by FTD2XX_TRACE, if that is set. */
void trace(const char *fmt, ...);

#define HANDLE_ID(h) ((UINT)(ULONG_PTR)(h))

#endif

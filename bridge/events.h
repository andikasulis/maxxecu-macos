/* FT_SetEventNotification: a poller thread signals the caller's event
 * when bytes arrive or the modem lines change. */
#ifndef FTDI_BRIDGE_EVENTS_H
#define FTDI_BRIDGE_EVENTS_H

#include "client.h"

#define FT_EVENT_RXCHAR       1
#define FT_EVENT_MODEM_STATUS 2
#define FT_EVENT_LINE_STATUS  4

FT_STATUS events_watch(FT_HANDLE h, DWORD mask, HANDLE event);
void events_forget(FT_HANDLE h);
/* Event bits raised since the last call, for FT_GetStatus. */
DWORD events_take(FT_HANDLE h);

#endif

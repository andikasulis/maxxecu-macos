/* FT_SetEventNotification for the bridge. FTDI's driver signals the
 * event from its USB completion routine; here a poller thread asks the
 * bridge how many bytes are waiting (it answers from its buffer, without
 * touching USB) and signals when that count changes. */
#include "events.h"

#define MAX_WATCHES        16
#define POLL_MS            1
#define IDLE_MS            50
#define MODEM_EVERY_POLLS  20   /* modem lines change rarely; poll them every 20 ms */

struct watch {
    FT_HANDLE h;
    DWORD mask;
    HANDLE event;
    DWORD last_rx, last_modem, pending;
    BOOL active;
};

static struct watch watches[MAX_WATCHES];
static CRITICAL_SECTION watch_lock;
static INIT_ONCE init_once = INIT_ONCE_STATIC_INIT;
static HANDLE poller;

static struct watch *find_watch(FT_HANDLE h)
{
    for (int i = 0; i < MAX_WATCHES; i++)
        if (watches[i].active && watches[i].h == h) return &watches[i];
    return NULL;
}

/* Signals w's event if anything it watches changed. Caller holds watch_lock. */
static void check_watch(struct watch *w, DWORD rx, BOOL have_rx, DWORD modem, BOOL have_modem)
{
    DWORD raised = 0;

    if (have_rx && (w->mask & FT_EVENT_RXCHAR) && rx && rx != w->last_rx) raised |= FT_EVENT_RXCHAR;
    if (have_rx) w->last_rx = rx;
    if (have_modem && (w->mask & FT_EVENT_MODEM_STATUS) && (modem & 0xff) != (w->last_modem & 0xff))
        raised |= FT_EVENT_MODEM_STATUS;
    if (have_modem && (w->mask & FT_EVENT_LINE_STATUS) && (modem & 0xff00) != (w->last_modem & 0xff00))
        raised |= FT_EVENT_LINE_STATUS;
    if (have_modem) w->last_modem = modem;
    if (!raised) return;
    w->pending |= raised;
    if (w->event) SetEvent(w->event);
}

static DWORD WINAPI poll_loop(void *arg)
{
    for (unsigned tick = 0;; tick++)
    {
        FT_HANDLE handles[MAX_WATCHES];
        int n = 0;

        EnterCriticalSection(&watch_lock);
        for (int i = 0; i < MAX_WATCHES; i++) if (watches[i].active) handles[n++] = watches[i].h;
        LeaveCriticalSection(&watch_lock);
        if (!n) { Sleep(IDLE_MS); continue; }

        for (int i = 0; i < n; i++)
        {
            DWORD rx = 0, modem = 0;
            BOOL have_modem = tick % MODEM_EVERY_POLLS == 0;
            BOOL have_rx = bridge_value(OP_QUEUE, handles[i], 0, &rx) == FT_OK;
            struct watch *w;

            if (have_modem) have_modem = bridge_value(OP_MODEM_STATUS, handles[i], 0, &modem) == FT_OK;
            EnterCriticalSection(&watch_lock);
            if ((w = find_watch(handles[i]))) check_watch(w, rx, have_rx, modem, have_modem);
            LeaveCriticalSection(&watch_lock);
        }
        Sleep(POLL_MS);
    }
    return 0;
}

static BOOL CALLBACK init_events(INIT_ONCE *once, void *param, void **ctx)
{
    InitializeCriticalSection(&watch_lock);
    return TRUE;
}

FT_STATUS events_watch(FT_HANDLE h, DWORD mask, HANDLE event)
{
    struct watch *w;

    if (!InitOnceExecuteOnce(&init_once, init_events, NULL, NULL)) return FT_OTHER_ERROR;
    EnterCriticalSection(&watch_lock);
    if (!(w = find_watch(h)))
        for (int i = 0; i < MAX_WATCHES && !w; i++) if (!watches[i].active) w = &watches[i];
    if (!w)
    {
        LeaveCriticalSection(&watch_lock);
        return FT_INSUFFICIENT_RESOURCES;
    }
    w->h = h;
    w->mask = mask;
    w->event = event;
    w->last_rx = 0;
    w->last_modem = 0;
    w->pending = 0;
    w->active = mask != 0;
    if (!poller) poller = CreateThread(NULL, 0, poll_loop, NULL, 0, NULL);
    LeaveCriticalSection(&watch_lock);
    return poller ? FT_OK : FT_OTHER_ERROR;
}

void events_forget(FT_HANDLE h)
{
    struct watch *w;

    if (!InitOnceExecuteOnce(&init_once, init_events, NULL, NULL)) return;
    EnterCriticalSection(&watch_lock);
    if ((w = find_watch(h))) w->active = FALSE;
    LeaveCriticalSection(&watch_lock);
}

DWORD events_take(FT_HANDLE h)
{
    struct watch *w;
    DWORD bits = 0;

    if (!InitOnceExecuteOnce(&init_once, init_events, NULL, NULL)) return 0;
    EnterCriticalSection(&watch_lock);
    if ((w = find_watch(h)))
    {
        bits = w->pending;
        w->pending = 0;
    }
    LeaveCriticalSection(&watch_lock);
    return bits;
}

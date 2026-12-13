/* ftdi-bridge: native macOS end of the ftd2xx bridge.
 * Serves FT_* requests from the Wine-side ftd2xx64.dll on 127.0.0.1 and
 * performs them on the real device with libftdi/libusb.
 *
 * Based on ftdi-bridge from hardparking/link-ecu-linux-tuning (MIT). This
 * version adds a reader thread per open device, so FT_GetQueueStatus can
 * answer at once the way FTDI's driver does, plus the extra FT_* calls
 * that FTDI's .NET wrapper (used by MaxxECU MTune) makes.
 *
 *   FTDI_BRIDGE_PORT  TCP port (default 9728)
 *   FTDI_BRIDGE_PIDS  comma-separated USB PIDs to expose (hex, VID 0403);
 *                     default: every FTDI device
 *   FTDI_BRIDGE_LOG   set to log every request to stderr
 */
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include <libusb.h>
#include <ftdi.h>
#include "protocol.h"

#define FTDI_VID        0x0403
#define MAX_DEVS        16
#define HANDLE_BASE     0x100
#define RX_BUF_SIZE     (256 * 1024)
#define USB_CHUNK       4096
#define MAX_READ        (RX_BUF_SIZE - USB_CHUNK)   /* the reader stops filling here */
#define USB_TIMEOUT_MS  100
#define DEAD_AFTER_ERRS 25   /* consecutive failed USB reads, about 0.5 s */
#define ERR_BACKOFF_US  20000
#define ACCEPT_BACKOFF_US 10000

struct dev_entry {
    uint8_t bus, addr;
    uint16_t pid, bcd;
    struct bridge_info info;
};

struct open_dev {
    int in_use;
    int busy;   /* reads/writes in flight; teardown waits for them */
    uint8_t bus, addr;
    uint16_t pid, bcd;
    struct ftdi_context *ftdi;
    uint32_t read_ms, write_ms;
    int bits, stop_bits, parity;
    struct bridge_info info;

    /* receive side: the reader thread fills rx, FT_Read drains it */
    pthread_t reader;
    pthread_mutex_t io_lock;   /* serialises ftdi_read_data with purge/reset */
    pthread_mutex_t rx_lock;   /* guards rx, rx_len, stop, dead */
    pthread_cond_t rx_cond;    /* data arrived, space freed, or stop/dead */
    pthread_mutex_t write_lock;
    unsigned char *rx;
    uint32_t rx_len;
    int stop, dead;
};

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static libusb_context *usb;
static struct dev_entry devs[MAX_DEVS];
static int ndevs;
static struct open_dev opens[MAX_DEVS];
static int verbose;
static uint16_t pid_filter[MAX_DEVS];
static int npid_filter;

static void dbg(const char *fmt, ...)
{
    va_list ap;
    if (!verbose) return;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
}

static uint32_t chip_type(uint16_t bcd)
{
    switch (bcd)
    {
    case 0x400: return 0;  /* BM */
    case 0x200: return 1;  /* AM */
    case 0x500: return 4;  /* 2232C */
    case 0x600: return 5;  /* 232R */
    case 0x700: return 6;  /* 2232H */
    case 0x800: return 7;  /* 4232H */
    case 0x900: return 8;  /* 232H */
    case 0x1000: return 9; /* X series, e.g. MaxxECU's FT230X */
    default: return 3;     /* unknown */
    }
}

static int pid_wanted(uint16_t pid)
{
    if (!npid_filter) return 1;
    for (int i = 0; i < npid_filter; i++) if (pid_filter[i] == pid) return 1;
    return 0;
}

static struct open_dev *find_open(uint8_t bus, uint8_t addr)
{
    for (int i = 0; i < MAX_DEVS; i++)
        if (opens[i].in_use && opens[i].bus == bus && opens[i].addr == addr) return &opens[i];
    return NULL;
}

static void read_strings(libusb_device *dev, const struct libusb_device_descriptor *desc,
                         struct bridge_info *info)
{
    libusb_device_handle *h;

    if (libusb_open(dev, &h)) return;
    if (desc->iSerialNumber)
        libusb_get_string_descriptor_ascii(h, desc->iSerialNumber, (unsigned char *)info->serial,
                                           sizeof(info->serial) - 1);
    if (desc->iProduct)
        libusb_get_string_descriptor_ascii(h, desc->iProduct, (unsigned char *)info->description,
                                           sizeof(info->description) - 1);
    libusb_close(h);
}

/* Rebuild the device table. Caller holds lock. */
static void enumerate(void)
{
    libusb_device **list;
    ssize_t n = libusb_get_device_list(usb, &list);

    ndevs = 0;
    if (n < 0) return;
    for (ssize_t i = 0; i < n && ndevs < MAX_DEVS; i++)
    {
        struct libusb_device_descriptor desc;
        struct dev_entry *e = &devs[ndevs];
        struct open_dev *o;

        if (libusb_get_device_descriptor(list[i], &desc) || desc.idVendor != FTDI_VID ||
            !pid_wanted(desc.idProduct))
            continue;
        memset(e, 0, sizeof(*e));
        e->bus = libusb_get_bus_number(list[i]);
        e->addr = libusb_get_device_address(list[i]);
        e->pid = desc.idProduct;
        e->bcd = desc.bcdDevice;
        e->info.loc_id = (e->bus << 4) | libusb_get_port_number(list[i]);
        if ((o = find_open(e->bus, e->addr)))
            e->info = o->info;
        else
            read_strings(list[i], &desc, &e->info);
        dbg("  dev %d: %03u/%03u 0403:%04x bcd %04x serial '%s' desc '%s'\n", ndevs, e->bus, e->addr,
            e->pid, e->bcd, e->info.serial, e->info.description);
        ndevs++;
    }
    libusb_free_device_list(list, 1);
}

static void deadline_after(struct timespec *ts, uint32_t ms)
{
    clock_gettime(CLOCK_REALTIME, ts);
    ts->tv_sec += ms / 1000;
    ts->tv_nsec += (long)(ms % 1000) * 1000000L;
    if (ts->tv_nsec >= 1000000000L) { ts->tv_sec++; ts->tv_nsec -= 1000000000L; }
}

/* Keeps reading the device, like FTDI's driver does, so received bytes
 * wait in rx until FT_Read collects them. */
static void *reader(void *arg)
{
    struct open_dev *o = arg;
    unsigned char chunk[USB_CHUNK];
    int errors = 0;

    for (;;)
    {
        int n;

        pthread_mutex_lock(&o->rx_lock);
        while (!o->stop && o->rx_len + USB_CHUNK > RX_BUF_SIZE)
        {
            struct timespec ts;
            deadline_after(&ts, 50);
            pthread_cond_timedwait(&o->rx_cond, &o->rx_lock, &ts);
        }
        if (o->stop) { pthread_mutex_unlock(&o->rx_lock); break; }
        pthread_mutex_unlock(&o->rx_lock);

        /* io_lock is held until the bytes are in rx, so a purge or reset
         * can't slip in between and leave pre-purge bytes behind */
        pthread_mutex_lock(&o->io_lock);
        n = ftdi_read_data(o->ftdi, chunk, sizeof(chunk));
        if (n > 0)
        {
            pthread_mutex_lock(&o->rx_lock);
            memcpy(o->rx + o->rx_len, chunk, (size_t)n);
            o->rx_len += (uint32_t)n;
            pthread_cond_broadcast(&o->rx_cond);
            pthread_mutex_unlock(&o->rx_lock);
        }
        pthread_mutex_unlock(&o->io_lock);

        if (n < 0)
        {
            if (++errors < DEAD_AFTER_ERRS) { usleep(ERR_BACKOFF_US); continue; }
            dbg("  reader: device gone (%s)\n", ftdi_get_error_string(o->ftdi));
            pthread_mutex_lock(&o->rx_lock);
            o->dead = 1;
            pthread_cond_broadcast(&o->rx_cond);
            pthread_mutex_unlock(&o->rx_lock);
            break;
        }
        errors = 0;
    }
    return NULL;
}

/* Caller holds lock. */
static void free_dev(struct open_dev *o)
{
    pthread_mutex_lock(&o->rx_lock);
    o->stop = 1;
    pthread_cond_broadcast(&o->rx_cond);
    pthread_mutex_unlock(&o->rx_lock);
    pthread_join(o->reader, NULL);
    ftdi_usb_close(o->ftdi);
    ftdi_free(o->ftdi);
    free(o->rx);
    pthread_mutex_destroy(&o->io_lock);
    pthread_mutex_destroy(&o->rx_lock);
    pthread_cond_destroy(&o->rx_cond);
    pthread_mutex_destroy(&o->write_lock);
    memset(o, 0, sizeof(*o));
}

/* Invalidate the handle now; free the device once in-flight I/O drains.
 * Caller holds lock. */
static void close_dev(struct open_dev *o)
{
    o->in_use = 0;
    pthread_mutex_lock(&o->rx_lock);
    o->stop = 1;   /* wakes a blocked FT_Read */
    pthread_cond_broadcast(&o->rx_cond);
    pthread_mutex_unlock(&o->rx_lock);
    if (!o->busy) free_dev(o);
}

/* Caller holds lock. */
static void release_dev(struct open_dev *o)
{
    if (!--o->busy && !o->in_use) free_dev(o);
}

static struct open_dev *handle_dev(uint32_t handle)
{
    uint32_t i = handle - HANDLE_BASE;
    return i < MAX_DEVS && opens[i].in_use ? &opens[i] : NULL;
}

static int start_dev(struct open_dev *o, const struct dev_entry *e)
{
    if (!(o->rx = malloc(RX_BUF_SIZE))) return -1;
    o->ftdi->usb_read_timeout = USB_TIMEOUT_MS;
    o->bus = e->bus;
    o->addr = e->addr;
    o->pid = e->pid;
    o->bcd = e->bcd;
    o->info = e->info;
    o->bits = BITS_8;
    o->stop_bits = STOP_BIT_1;
    o->parity = NONE;
    pthread_mutex_init(&o->io_lock, NULL);
    pthread_mutex_init(&o->rx_lock, NULL);
    pthread_cond_init(&o->rx_cond, NULL);
    pthread_mutex_init(&o->write_lock, NULL);
    if (pthread_create(&o->reader, NULL, reader, o))
    {
        free(o->rx);
        return -1;
    }
    o->in_use = 1;
    return 0;
}

static uint32_t op_open(uint32_t index, uint32_t *handle)
{
    struct dev_entry *e;
    struct open_dev *o = NULL;

    if (!ndevs) enumerate();
    if (index >= (uint32_t)ndevs) return FT_DEVICE_NOT_FOUND;
    e = &devs[index];
    /* a stale handle from a crashed program would otherwise lock us out */
    if ((o = find_open(e->bus, e->addr))) close_dev(o);
    o = NULL;
    for (int i = 0; i < MAX_DEVS && !o; i++) if (!opens[i].in_use && !opens[i].busy) o = &opens[i];
    if (!o) return FT_INSUFFICIENT_RESOURCES;
    memset(o, 0, sizeof(*o));

    if (!(o->ftdi = ftdi_new())) return FT_INSUFFICIENT_RESOURCES;
    ftdi_set_interface(o->ftdi, INTERFACE_A);
    if (ftdi_usb_open_bus_addr(o->ftdi, e->bus, e->addr) < 0)
    {
        dbg("  open failed: %s\n", ftdi_get_error_string(o->ftdi));
        ftdi_free(o->ftdi);
        o->ftdi = NULL;
        return FT_DEVICE_NOT_OPENED;
    }
    if (start_dev(o, e))
    {
        ftdi_usb_close(o->ftdi);
        ftdi_free(o->ftdi);
        memset(o, 0, sizeof(*o));
        return FT_INSUFFICIENT_RESOURCES;
    }
    *handle = HANDLE_BASE + (uint32_t)(o - opens);
    return FT_OK;
}

/* FT_Read semantics: wait until all bytes arrive or the read timeout
 * expires (0 = wait forever), then return what we have. */
static uint32_t op_read(struct open_dev *o, unsigned char *buf, uint32_t want, uint32_t *got)
{
    struct timespec ts;
    uint32_t st = FT_OK;

    if (want > MAX_READ) want = MAX_READ;
    if (o->read_ms) deadline_after(&ts, o->read_ms);
    pthread_mutex_lock(&o->rx_lock);
    while (o->rx_len < want && !o->stop && !o->dead)
    {
        if (!o->read_ms)
            pthread_cond_wait(&o->rx_cond, &o->rx_lock);
        else if (pthread_cond_timedwait(&o->rx_cond, &o->rx_lock, &ts) == ETIMEDOUT)
            break;
    }
    *got = o->rx_len < want ? o->rx_len : want;
    if (*got)
    {
        memcpy(buf, o->rx, *got);
        memmove(o->rx, o->rx + *got, o->rx_len - *got);
        o->rx_len -= *got;
        pthread_cond_broadcast(&o->rx_cond);
    }
    else if (o->dead)
        st = FT_IO_ERROR;
    pthread_mutex_unlock(&o->rx_lock);
    return st;
}

static uint32_t op_write(struct open_dev *o, const unsigned char *buf, uint32_t len, uint32_t *written)
{
    int n;

    pthread_mutex_lock(&o->write_lock);
    o->ftdi->usb_write_timeout = o->write_ms ? (int)o->write_ms : 5000;
    n = ftdi_write_data(o->ftdi, buf, (int)len);
    pthread_mutex_unlock(&o->write_lock);
    *written = n > 0 ? (uint32_t)n : 0;
    return n < 0 ? FT_IO_ERROR : FT_OK;
}

static uint32_t op_purge(struct open_dev *o, uint32_t mask)
{
    uint32_t st = FT_OK;

    if (mask & FT_PURGE_RX)
    {
        pthread_mutex_lock(&o->io_lock);
        if (ftdi_tciflush(o->ftdi) < 0) st = FT_IO_ERROR;
        pthread_mutex_lock(&o->rx_lock);
        o->rx_len = 0;
        pthread_cond_broadcast(&o->rx_cond);
        pthread_mutex_unlock(&o->rx_lock);
        pthread_mutex_unlock(&o->io_lock);
    }
    if ((mask & FT_PURGE_TX) && ftdi_tcoflush(o->ftdi) < 0) st = FT_IO_ERROR;
    return st;
}

static uint32_t op_queue(struct open_dev *o, uint32_t *count)
{
    uint32_t st;

    pthread_mutex_lock(&o->rx_lock);
    *count = o->rx_len;
    st = o->dead && !o->rx_len ? FT_IO_ERROR : FT_OK;
    pthread_mutex_unlock(&o->rx_lock);
    return st;
}

static uint32_t ok_if(int rc, uint32_t failure)
{
    return rc < 0 ? failure : FT_OK;
}

/* Requests on an open device other than open/close/read/write. Runs
 * without the global lock (they may wait on USB); the caller holds a busy
 * reference, so the device can't be freed underneath. */
static uint32_t device_op(const struct bridge_req *req, struct open_dev *o, struct bridge_resp *resp,
                          struct bridge_info *info)
{
    unsigned char uc;
    unsigned short us;

    switch (req->op)
    {
    case OP_BAUD:
        return ok_if(ftdi_set_baudrate(o->ftdi, (int)req->arg0), FT_INVALID_BAUD_RATE);
    case OP_DATACHAR:
        if (ftdi_set_line_property(o->ftdi, (enum ftdi_bits_type)req->arg0,
                                   (enum ftdi_stopbits_type)req->arg1,
                                   (enum ftdi_parity_type)req->arg2) < 0)
            return FT_INVALID_PARAMETER;
        o->bits = (int)req->arg0;
        o->stop_bits = (int)req->arg1;
        o->parity = (int)req->arg2;
        return FT_OK;
    case OP_PURGE:
        return op_purge(o, req->arg0);
    case OP_TIMEOUTS:
        o->read_ms = req->arg0;
        o->write_ms = req->arg1;
        return FT_OK;
    case OP_QUEUE:
        return op_queue(o, &resp->val0);
    case OP_HINFO:
        resp->val1 = chip_type(o->bcd);
        resp->val2 = (FTDI_VID << 16) | o->pid;
        resp->len = sizeof(struct bridge_info);
        *info = o->info;
        return FT_OK;
    case OP_LATENCY:
        return ok_if(ftdi_set_latency_timer(o->ftdi, (unsigned char)req->arg0), FT_IO_ERROR);
    case OP_GET_LATENCY:
        if (ftdi_get_latency_timer(o->ftdi, &uc) < 0) return FT_IO_ERROR;
        resp->val0 = uc;
        return FT_OK;
    case OP_FLOW:
        if (req->arg0 == FT_FLOW_XON_XOFF)
            return ok_if(ftdi_setflowctrl_xonxoff(o->ftdi, (unsigned char)req->arg1,
                                                  (unsigned char)req->arg2), FT_IO_ERROR);
        return ok_if(ftdi_setflowctrl(o->ftdi, (int)req->arg0), FT_IO_ERROR);
    case OP_MODEM_LINES:
        if (req->arg0 == MODEM_DTR) return ok_if(ftdi_setdtr(o->ftdi, req->arg1 ? 1 : 0), FT_IO_ERROR);
        if (req->arg0 == MODEM_RTS) return ok_if(ftdi_setrts(o->ftdi, req->arg1 ? 1 : 0), FT_IO_ERROR);
        return FT_INVALID_PARAMETER;
    case OP_MODEM_STATUS:
        if (ftdi_poll_modem_status(o->ftdi, &us) < 0) return FT_IO_ERROR;
        resp->val0 = us;   /* modem status in byte 0, line status in byte 1, as FTDI's driver */
        return FT_OK;
    case OP_RESET:
        pthread_mutex_lock(&o->io_lock);
        resp->status = ok_if(ftdi_usb_reset(o->ftdi), FT_IO_ERROR);
        pthread_mutex_lock(&o->rx_lock);
        o->rx_len = 0;
        pthread_cond_broadcast(&o->rx_cond);
        pthread_mutex_unlock(&o->rx_lock);
        pthread_mutex_unlock(&o->io_lock);
        return resp->status;
    case OP_BITMODE:
        return ok_if(ftdi_set_bitmode(o->ftdi, (unsigned char)req->arg0, (unsigned char)req->arg1),
                     FT_IO_ERROR);
    case OP_GET_BITMODE:
        if (ftdi_read_pins(o->ftdi, &uc) < 0) return FT_IO_ERROR;
        resp->val0 = uc;
        return FT_OK;
    case OP_BREAK:
        return ok_if(ftdi_set_line_property2(o->ftdi, (enum ftdi_bits_type)o->bits,
                                             (enum ftdi_stopbits_type)o->stop_bits,
                                             (enum ftdi_parity_type)o->parity,
                                             req->arg0 ? BREAK_ON : BREAK_OFF), FT_IO_ERROR);
    case OP_EE_READ:
        if (ftdi_read_eeprom_location(o->ftdi, (int)req->arg0, &us) < 0) return FT_EEPROM_READ_FAILED;
        resp->val0 = us;
        return FT_OK;
    default:
        return FT_INVALID_PARAMETER;
    }
}

/* Requests that don't need an open device. Caller holds lock. */
static uint32_t global_op(const struct bridge_req *req, struct bridge_resp *resp, struct bridge_info *info)
{
    switch (req->op)
    {
    case OP_LIST:
        enumerate();
        resp->val0 = (uint32_t)ndevs;
        return FT_OK;
    case OP_INFO:
        if (req->arg0 >= (uint32_t)ndevs) return FT_DEVICE_NOT_FOUND;
        resp->val0 = (find_open(devs[req->arg0].bus, devs[req->arg0].addr) ? FT_FLAGS_OPENED : 0) |
                     (devs[req->arg0].bcd >= 0x700 && devs[req->arg0].bcd <= 0x900 ? FT_FLAGS_HISPEED : 0);
        resp->val1 = chip_type(devs[req->arg0].bcd);
        resp->val2 = (FTDI_VID << 16) | devs[req->arg0].pid;
        resp->len = sizeof(struct bridge_info);
        *info = devs[req->arg0].info;
        return FT_OK;
    case OP_OPEN:
        return op_open(req->arg0, &resp->val0);
    default:
        return FT_INVALID_PARAMETER;
    }
}

static void serve_io(const struct bridge_req *req, unsigned char *buf, struct bridge_resp *resp,
                     const void **out)
{
    struct open_dev *o;

    /* don't hold the global lock across blocking I/O; the busy count
     * keeps a concurrent FT_Close from freeing the device */
    pthread_mutex_lock(&lock);
    if ((o = handle_dev(req->handle))) o->busy++;
    pthread_mutex_unlock(&lock);
    if (!o)
        resp->status = FT_INVALID_HANDLE;
    else if (req->op == OP_READ)
    {
        resp->status = op_read(o, buf, req->arg0 > BRIDGE_MAX_IO ? BRIDGE_MAX_IO : req->arg0, &resp->len);
        *out = buf;
    }
    else
        resp->status = op_write(o, buf, req->len, &resp->val0);
    if (o)
    {
        pthread_mutex_lock(&lock);
        release_dev(o);
        pthread_mutex_unlock(&lock);
    }
    dbg("%s h=%x n=%u -> st=%u n=%u\n", req->op == OP_READ ? "READ" : "WRITE", req->handle,
        req->op == OP_READ ? req->arg0 : req->len, resp->status, req->op == OP_READ ? resp->len : resp->val0);
}

static void serve_device_op(const struct bridge_req *req, struct bridge_resp *resp, struct bridge_info *info)
{
    struct open_dev *o;

    pthread_mutex_lock(&lock);
    if ((o = handle_dev(req->handle))) o->busy++;
    pthread_mutex_unlock(&lock);
    if (!o)
    {
        resp->status = FT_INVALID_HANDLE;
        return;
    }
    resp->status = device_op(req, o, resp, info);
    pthread_mutex_lock(&lock);
    release_dev(o);
    pthread_mutex_unlock(&lock);
}

static int recv_all(int fd, void *buf, size_t len)
{
    char *p = buf;
    while (len)
    {
        ssize_t n = recv(fd, p, len, 0);
        if (n <= 0) return -1;
        p += n;
        len -= (size_t)n;
    }
    return 0;
}

static int send_all(int fd, const void *buf, size_t len)
{
    const char *p = buf;
    while (len)
    {
        ssize_t n = send(fd, p, len, 0);
        if (n <= 0) return -1;
        p += n;
        len -= (size_t)n;
    }
    return 0;
}

static void *serve(void *arg)
{
    int fd = (int)(intptr_t)arg;
    unsigned char *buf = malloc(BRIDGE_MAX_IO);
    struct bridge_req req;

    while (buf && !recv_all(fd, &req, sizeof(req)))
    {
        struct bridge_resp resp = { FT_OK };
        struct bridge_info info;
        const void *out = NULL;

        if (req.len > BRIDGE_MAX_IO || (req.len && recv_all(fd, buf, req.len))) break;

        if (req.op == OP_READ || req.op == OP_WRITE)
            serve_io(&req, buf, &resp, &out);
        else
        {
            pthread_mutex_lock(&lock);
            if (req.op <= OP_OPEN)
                resp.status = global_op(&req, &resp, &info);
            else if (req.op == OP_CLOSE)
            {
                struct open_dev *o = handle_dev(req.handle);
                if (o) close_dev(o); else resp.status = FT_INVALID_HANDLE;
            }
            pthread_mutex_unlock(&lock);
            if (req.op > OP_OPEN && req.op != OP_CLOSE) serve_device_op(&req, &resp, &info);
            if (resp.len) out = &info;
            if (req.op != OP_QUEUE)
                dbg("op %u h=%x args %u %u %u -> st=%u val0=%u\n", req.op, req.handle, req.arg0,
                    req.arg1, req.arg2, resp.status, resp.val0);
        }
        if (send_all(fd, &resp, sizeof(resp)) || (resp.len && send_all(fd, out, resp.len))) break;
    }
    free(buf);
    close(fd);
    return NULL;
}

static void parse_pids(const char *env)
{
    char *copy = strdup(env), *tok, *save;

    for (tok = strtok_r(copy, ",", &save); tok && npid_filter < MAX_DEVS; tok = strtok_r(NULL, ",", &save))
        pid_filter[npid_filter++] = (uint16_t)strtoul(tok, NULL, 16);
    free(copy);
}

int main(void)
{
    struct sockaddr_in addr = { .sin_family = AF_INET };
    const char *env;
    int srv, one = 1;
    int port = BRIDGE_DEFAULT_PORT;

    signal(SIGPIPE, SIG_IGN);
    verbose = getenv("FTDI_BRIDGE_LOG") != NULL;
    if ((env = getenv("FTDI_BRIDGE_PORT")) && atoi(env) > 0) port = atoi(env);
    if ((env = getenv("FTDI_BRIDGE_PIDS"))) parse_pids(env);
    if (libusb_init(&usb))
    {
        fprintf(stderr, "ftdi-bridge: libusb_init failed\n");
        return 1;
    }

    srv = socket(AF_INET, SOCK_STREAM, 0);
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    addr.sin_port = htons((uint16_t)port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(srv, (struct sockaddr *)&addr, sizeof(addr)) || listen(srv, 8))
    {
        fprintf(stderr, "ftdi-bridge: can't listen on 127.0.0.1:%d: %s\n", port, strerror(errno));
        return 1;
    }
    fprintf(stderr, "ftdi-bridge: listening on 127.0.0.1:%d\n", port);
    pthread_mutex_lock(&lock);
    enumerate();
    fprintf(stderr, "ftdi-bridge: %d FTDI device(s) present\n", ndevs);
    pthread_mutex_unlock(&lock);

    for (;;)
    {
        pthread_t t;
        int fd = accept(srv, NULL, NULL);
        if (fd < 0) { usleep(ACCEPT_BACKOFF_US); continue; }
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
        if (pthread_create(&t, NULL, serve, (void *)(intptr_t)fd)) close(fd);
        else pthread_detach(t);
    }
}

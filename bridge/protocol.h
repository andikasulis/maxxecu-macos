/* Wire protocol between ftd2xx64.dll (Windows, under Wine) and ftdi-bridge
 * (native macOS). Little-endian on both ends; one request, one response,
 * over a localhost TCP connection per client thread.
 *
 * Ops 1-10 are the protocol of hardparking/link-ecu-linux-tuning's
 * ftdi-bridge, unchanged, so its 32-bit ftd2xx.dll works with this bridge
 * too. Ops from 11 on are additions for MaxxECU MTune. */
#ifndef FTDI_BRIDGE_PROTOCOL_H
#define FTDI_BRIDGE_PROTOCOL_H

#include <stdint.h>

#define BRIDGE_DEFAULT_PORT 9728   /* MaxxECU's USB product id, 0403:9728 */
#define BRIDGE_MAX_IO       (1 << 20)

enum bridge_op {
    OP_LIST = 1,      /* -> val0 = number of devices */
    OP_INFO,          /* arg0 = index -> val0 flags, val1 type, val2 id, payload bridge_info */
    OP_OPEN,          /* arg0 = index -> val0 = handle */
    OP_CLOSE,
    OP_READ,          /* arg0 = bytes wanted -> payload = bytes read */
    OP_WRITE,         /* payload = bytes -> val0 = bytes written */
    OP_BAUD,          /* arg0 = baud rate */
    OP_DATACHAR,      /* arg0 = word length, arg1 = stop bits, arg2 = parity */
    OP_PURGE,         /* arg0 = FT_PURGE_RX | FT_PURGE_TX */
    OP_TIMEOUTS,      /* arg0 = read ms, arg1 = write ms */
    /* additions */
    OP_QUEUE = 11,    /* -> val0 = bytes waiting to be read */
    OP_HINFO,         /* open handle -> val1 type, val2 id, payload bridge_info */
    OP_LATENCY,       /* arg0 = ms */
    OP_GET_LATENCY,   /* -> val0 = ms */
    OP_FLOW,          /* arg0 = FT_FLOW_*, arg1 = xon, arg2 = xoff */
    OP_MODEM_LINES,   /* arg0 = line (MODEM_DTR/MODEM_RTS), arg1 = 0/1 */
    OP_MODEM_STATUS,  /* -> val0 = modem status | line status << 8 */
    OP_RESET,         /* reset the device */
    OP_BITMODE,       /* arg0 = mask, arg1 = mode */
    OP_GET_BITMODE,   /* -> val0 = pin states */
    OP_BREAK,         /* arg0 = 0/1 */
    OP_EE_READ,       /* arg0 = word address -> val0 = word */
};

enum { MODEM_DTR = 1, MODEM_RTS = 2 };

#pragma pack(push, 1)
struct bridge_req {
    uint32_t op, handle, arg0, arg1, arg2, len;
};
struct bridge_resp {
    uint32_t status, val0, val1, val2, len;
};
struct bridge_info {
    uint32_t loc_id;
    char serial[16];
    char description[64];
};
#pragma pack(pop)

/* FT_STATUS values (from FTDI's ftd2xx.h) */
#define FT_OK                   0
#define FT_INVALID_HANDLE       1
#define FT_DEVICE_NOT_FOUND     2
#define FT_DEVICE_NOT_OPENED    3
#define FT_IO_ERROR             4
#define FT_INSUFFICIENT_RESOURCES 5
#define FT_INVALID_PARAMETER    6
#define FT_INVALID_BAUD_RATE    7
#define FT_EEPROM_READ_FAILED   11
#define FT_NOT_SUPPORTED        17
#define FT_OTHER_ERROR          18

#define FT_PURGE_RX 1
#define FT_PURGE_TX 2
#define FT_FLAGS_OPENED  1
#define FT_FLAGS_HISPEED 2

#define FT_FLOW_NONE     0x0000
#define FT_FLOW_RTS_CTS  0x0100
#define FT_FLOW_DTR_DSR  0x0200
#define FT_FLOW_XON_XOFF 0x0400

#endif

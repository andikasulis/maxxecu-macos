/*
 * Write the main icon of a Windows .exe as a .ico file.
 *
 *     exe-icon MaxxECU.exe out.ico
 *
 * Reads the PE resource directory: the first RT_GROUP_ICON and the RT_ICON
 * images it lists. install.sh uses it to give the macOS launcher MTune's own
 * icon, taken from the user's own MTune install. (A C tool rather than a
 * script, so the installer needs nothing that macOS doesn't ship.)
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RT_ICON         3
#define RT_GROUP_ICON   14
#define MAX_IMAGES      64
#define MAX_DEPTH       4
#define ICO_HEADER      6
#define ICO_ENTRY       16
#define GROUP_ENTRY     14

struct buf { const uint8_t *p; size_t n; };

static const uint8_t *exe;
static size_t exe_len;
static uint32_t pe, nsec, sec_table, res_base;

static void __attribute__((noreturn)) fail(const char *why)
{
    fprintf(stderr, "exe-icon: %s\n", why);
    exit(1);
}

static void need(size_t off, size_t len)
{
    if (off > exe_len || len > exe_len - off) fail("truncated or malformed PE file");
}

static uint16_t u16(size_t off) { need(off, 2); return (uint16_t)(exe[off] | exe[off + 1] << 8); }
static uint32_t u32(size_t off) { need(off, 4); return u16(off) | (uint32_t)u16(off + 2) << 16; }

static size_t rva_to_off(uint32_t rva)
{
    for (uint32_t i = 0; i < nsec; i++)
    {
        size_t s = sec_table + i * 40;
        uint32_t vsize = u32(s + 8), va = u32(s + 12), rsize = u32(s + 16), raw = u32(s + 20);
        uint32_t size = vsize > rsize ? vsize : rsize;
        if (rva >= va && rva - va < size) return (size_t)(rva - va) + raw;
    }
    fail("resource outside every section");
    return 0;
}

static uint32_t dir_count(size_t dir) { return (uint32_t)u16(dir + 12) + u16(dir + 14); }
static uint32_t entry_id(size_t dir, uint32_t i) { return u32(dir + 16 + i * 8); }
static uint32_t entry_target(size_t dir, uint32_t i) { return u32(dir + 20 + i * 8); }

/* Subdirectory (or data entry) of DIR whose id is ID, or 0. */
static size_t find_entry(size_t dir, uint32_t id)
{
    for (uint32_t i = 0; i < dir_count(dir); i++)
        if (entry_id(dir, i) == id) return res_base + (entry_target(dir, i) & 0x7fffffff);
    return 0;
}

/* Follow the first entry down (name -> language) to the resource data. */
static struct buf first_leaf(size_t node, int depth)
{
    struct buf b;
    uint32_t target;

    if (depth > MAX_DEPTH || !dir_count(node)) fail("empty resource directory");
    target = entry_target(node, 0);
    if (target & 0x80000000) return first_leaf(res_base + (target & 0x7fffffff), depth + 1);
    node = res_base + target;
    b.n = u32(node + 4);
    {
        size_t off = rva_to_off(u32(node));
        need(off, b.n);
        b.p = exe + off;
    }
    return b;
}

static void load(const char *path)
{
    FILE *f = fopen(path, "rb");
    long len;
    uint8_t *data;

    if (!f) fail("cannot open the .exe");
    if (fseek(f, 0, SEEK_END) || (len = ftell(f)) <= 0 || fseek(f, 0, SEEK_SET)) fail("cannot read the .exe");
    data = malloc((size_t)len);
    if (!data || fread(data, 1, (size_t)len, f) != (size_t)len) fail("cannot read the .exe");
    fclose(f);
    exe = data;
    exe_len = (size_t)len;
}

static void parse_headers(void)
{
    uint16_t magic;
    size_t data_dirs;

    if (u16(0) != 0x5a4d) fail("not a Windows executable");
    pe = u32(0x3c);
    if (u32(pe) != 0x4550) fail("not a PE file");
    nsec = u16(pe + 6);
    sec_table = pe + 24 + u16(pe + 20);
    magic = u16(pe + 24);
    data_dirs = pe + 24 + (magic == 0x10b ? 96 : 112);
    res_base = (uint32_t)rva_to_off(u32(data_dirs + 2 * 8));
}

int main(int argc, char **argv)
{
    size_t types, icons, groups;
    struct buf group, images[MAX_IMAGES];
    uint16_t count;
    uint32_t data_off;
    FILE *out;

    if (argc != 3)
    {
        fprintf(stderr, "usage: exe-icon program.exe out.ico\n");
        return 2;
    }
    load(argv[1]);
    parse_headers();
    types = res_base;
    if (!(icons = find_entry(types, RT_ICON)) || !(groups = find_entry(types, RT_GROUP_ICON)))
        fail("the .exe has no icon");
    group = first_leaf(groups, 0);
    if (group.n < ICO_HEADER) fail("bad icon group");
    count = (uint16_t)(group.p[4] | group.p[5] << 8);
    if (!count || count > MAX_IMAGES || group.n < ICO_HEADER + (size_t)count * GROUP_ENTRY) fail("bad icon group");

    for (uint16_t i = 0; i < count; i++)
    {
        const uint8_t *e = group.p + ICO_HEADER + i * GROUP_ENTRY;
        size_t node = find_entry(icons, (uint32_t)(e[12] | e[13] << 8));
        if (!node) fail("icon image missing");
        images[i] = first_leaf(node, 0);
    }

    if (!(out = fopen(argv[2], "wb"))) fail("cannot write the .ico");
    {
        uint8_t hdr[ICO_HEADER] = { 0, 0, 1, 0, (uint8_t)count, (uint8_t)(count >> 8) };
        fwrite(hdr, 1, sizeof hdr, out);
    }
    data_off = ICO_HEADER + (uint32_t)count * ICO_ENTRY;
    for (uint16_t i = 0; i < count; i++)
    {
        const uint8_t *e = group.p + ICO_HEADER + i * GROUP_ENTRY;
        uint32_t size = (uint32_t)images[i].n;
        uint8_t ent[ICO_ENTRY] = {
            e[0], e[1], e[2], 0, e[4], e[5], e[6], e[7],     /* w h colors 0 planes bpp */
            (uint8_t)size, (uint8_t)(size >> 8), (uint8_t)(size >> 16), (uint8_t)(size >> 24),
            (uint8_t)data_off, (uint8_t)(data_off >> 8), (uint8_t)(data_off >> 16), (uint8_t)(data_off >> 24),
        };
        fwrite(ent, 1, sizeof ent, out);
        data_off += size;
    }
    for (uint16_t i = 0; i < count; i++) fwrite(images[i].p, 1, images[i].n, out);
    if (fclose(out)) fail("cannot write the .ico");
    return 0;
}

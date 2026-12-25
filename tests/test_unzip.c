// unzip.c against well-formed and crafted zips: the crafted ones read outside the file before their checks were
// worked out in 64 bits (an offset near 4 GiB, a name longer than the file, an empty name).
//   make test   (ASan and UBSan; `valgrind build/host/test_unzip` also sees the over-long name's read)
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <zlib.h>

#include "../src/unzip.h"

static int fails = 0;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static uint8_t buf[4096];
static size_t len;

static void p16(uint8_t* p, uint32_t v) { p[0] = v; p[1] = v >> 8; }
static void p32(uint8_t* p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }

typedef struct {
    const char* name;  // stored as given (nlen may say otherwise)
    const uint8_t* data;
    uint32_t size;
    int deflate;
    size_t nl;  // the name's length when it isn't strlen's (a name with a NUL)
} member;

// a zip with the members in order; offsets of the pieces returned so a test can spoil one field
typedef struct { size_t cd, eocd, cdent[4], local[4]; } layout;

static layout build(const member* m, int count)
{
    layout L = { 0 };
    len = 0;
    uint8_t packed[4][1024];
    uint32_t psize[4];
    for (int i = 0; i < count; i++) {
        L.local[i] = len;
        if (m[i].deflate) {
            z_stream s = { 0 };
            deflateInit2(&s, 9, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY);
            s.next_in = (Bytef*)m[i].data;
            s.avail_in = m[i].size;
            s.next_out = packed[i];
            s.avail_out = sizeof packed[i];
            deflate(&s, Z_FINISH);
            psize[i] = s.total_out;
            deflateEnd(&s);
        } else {
            memcpy(packed[i], m[i].data, m[i].size);
            psize[i] = m[i].size;
        }
        size_t nl = m[i].nl ? m[i].nl : strlen(m[i].name);
        uint8_t* h = buf + len;
        memset(h, 0, 30);
        p32(h, 0x04034b50);
        p16(h + 8, m[i].deflate ? 8 : 0);
        p32(h + 18, psize[i]);
        p32(h + 22, m[i].size);
        p16(h + 26, nl);
        memcpy(h + 30, m[i].name, nl);
        memcpy(h + 30 + nl, packed[i], psize[i]);
        len += 30 + nl + psize[i];
    }
    L.cd = len;
    for (int i = 0; i < count; i++) {
        L.cdent[i] = len;
        size_t nl = m[i].nl ? m[i].nl : strlen(m[i].name);
        uint8_t* c = buf + len;
        memset(c, 0, 46);
        p32(c, 0x02014b50);
        p16(c + 10, m[i].deflate ? 8 : 0);
        p32(c + 20, psize[i]);
        p32(c + 24, m[i].size);
        p16(c + 28, nl);
        p32(c + 42, L.local[i]);
        memcpy(c + 46, m[i].name, nl);
        len += 46 + nl;
    }
    L.eocd = len;
    uint8_t* e = buf + len;
    memset(e, 0, 22);
    p32(e, 0x06054b50);
    p16(e + 8, count);
    p16(e + 10, count);
    p32(e + 12, len - L.cd);
    p32(e + 16, L.cd);
    len += 22;
    return L;
}

// buf[0..len) written to a file of exactly that size (bf_read_file's buffer then ends where the file does)
static void* unzip_buf(char* name, size_t* size)
{
    char path[] = "/tmp/bf-test-unzip-XXXXXX";
    int fd = mkstemp(path);
    if (fd < 0 || write(fd, buf, len) != (ssize_t)len) { perror("tmp"); exit(1); }
    close(fd);
    name[0] = 0;
    void* r = bf_unzip_first(path, "gb|gbc", name, 512, size);
    unlink(path);
    return r;
}

static const uint8_t rom[] = "a game's bytes, long enough that deflate has something to do: abcabcabcabcabcabcabc";

int main(void)
{
    char name[512];
    size_t size = 0;
    void* r;

    // well-formed: stored, then deflated
    member ok[] = { { "game.gb", rom, sizeof rom, 0 } };
    build(ok, 1);
    r = unzip_buf(name, &size);
    CHECK(r && size == sizeof rom && !memcmp(r, rom, size) && !strcmp(name, "game.gb"));
    free(r);
    member okd[] = { { "readme.txt", rom, 4, 0 }, { "dir/game.gbc", rom, sizeof rom, 1 } };
    build(okd, 2);
    r = unzip_buf(name, &size);
    CHECK(r && size == sizeof rom && !memcmp(r, rom, size) && !strcmp(name, "dir/game.gbc"));
    free(r);

    // line 43: the central directory's offset near 4 GiB; at + 46 wrapped to a small number and passed the check
    layout L = build(ok, 1);
    p32(buf + L.eocd + 16, 0xFFFFFFE0u);
    CHECK(!unzip_buf(name, &size));

    // line 47: a name length that runs past the end of the file (the directory entry is the file's last piece here)
    L = build(ok, 1);
    len = L.eocd;  // drop the end record...
    {   // ...and put it before the directory, so the directory's name is the last thing in the file
        uint8_t ent[64];
        size_t elen = L.eocd - L.cd;
        memcpy(ent, buf + L.cd, elen);
        uint8_t* e = buf + L.cd;
        memset(e, 0, 22);
        p32(e, 0x06054b50);
        p16(e + 8, 1);
        p16(e + 10, 1);
        p32(e + 12, elen);
        p32(e + 16, L.cd + 22);
        memcpy(buf + L.cd + 22, ent, elen);
        p16(buf + L.cd + 22 + 28, 400);  // 400 bytes of name, 7 in the file
        len = L.cd + 22 + elen;
    }
    CHECK(!unzip_buf(name, &size));

    // line 49: an empty name (nm[strlen(nm) - 1] was nm[-1]); the next member is still found
    member empty[] = { { "", rom, sizeof rom, 0 }, { "game.gb", rom, sizeof rom, 0 } };
    build(empty, 2);
    r = unzip_buf(name, &size);
    CHECK(r && !strcmp(name, "game.gb"));
    free(r);
    // the same with a name whose first byte is a NUL
    member nul[] = { { "\0x.gb", rom, sizeof rom, 0, 5 }, { "game.gb", rom, sizeof rom, 0 } };
    build(nul, 2);
    r = unzip_buf(name, &size);
    CHECK(r && !strcmp(name, "game.gb"));
    free(r);

    // line 50: the local header's offset near 4 GiB; loc + 30 wrapped and passed the check
    L = build(ok, 1);
    p32(buf + L.cdent[0] + 42, 0xFFFFFFF0u);
    CHECK(!unzip_buf(name, &size));

    // the local header's name and extra lengths point the data past the end of the file
    L = build(ok, 1);
    p16(buf + L.local[0] + 28, 0xFFFF);
    CHECK(!unzip_buf(name, &size));

    // a compressed size past the end of the file
    L = build(ok, 1);
    p32(buf + L.cdent[0] + 20, 0xFFFFFF00u);
    CHECK(!unzip_buf(name, &size));

    if (fails) { fprintf(stderr, "test_unzip: %d failed\n", fails); return 1; }
    printf("test_unzip: ok\n");
    return 0;
}

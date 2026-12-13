// Web page for adding games: http://<apple tv>/ serves index.html, which uploads ROMs here.
// The consoles come from the console apps' Info.plists (RetroSystem, RetroTitle, RetroExtensions),
// so a new console app shows up without changes here.
//   GET  /                                     index.html
//   GET  /api/consoles                         [{"system","title","exts":[..],"games":[..]}, ...]
//   POST /api/upload?name=<file>[&system=<s>]  body = the file; a .zip has its ROMs extracted.
//                                              Without system, the console is picked by extension.
//   POST /api/delete?system=<s>&name=<file>    deletes one game
//   GET  /remote                               portrait Apple TV remote and landscape gamepad
//   POST /api/press?button=<up|down|left|right|select|menu|play>   taps a remote button
//   POST /api/close                            closes the open app (like holding Menu)
//   GET  /api/screenshot                       PNG of what's on the TV
// One forked process per connection, so an idle browser connection can't block the others.
// POSTs must carry an X-ATV header: other websites can't add one without CORS, so they can't drive the TV.
// Runs as mobile once port 80 is open. `atvromsd selftest` checks the zip and name handling.
#include <CoreFoundation/CoreFoundation.h>
#include <arpa/inet.h>
#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#ifdef __APPLE__
#include <CommonCrypto/CommonDigest.h>
#include <sys/mount.h>
#else
#include <openssl/evp.h>
#include <sys/vfs.h>
#endif
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <zlib.h>
#include "../sdk/atvremote.h"
#include "../sdk/atvpsx.h"
#include "power.h"

#define PORT 80
#define PAGE_DIR "/usr/share/atvroms/"
#define MAX_UPLOAD (64 << 20)  // the biggest GBA ROM is 32 MB
#define MAX_PSX_UPLOAD (2u << 30)
#define MOBILE_UID 501

// ---- consoles ----

typedef struct { char system[16], title[64], exts[12][8]; int nexts; } Console;
static Console consoles[16];
static int nconsoles;

static void cfstr(CFTypeRef s, char *out, size_t n) {
    out[0] = 0;
    if (s && CFGetTypeID(s) == CFStringGetTypeID()) CFStringGetCString(s, out, n, kCFStringEncodingUTF8);
}

static void loadConsoles(void) {
    DIR *d = opendir("/Applications");
    struct dirent *e;
    nconsoles = 0;
    while (d && (e = readdir(d)) && nconsoles < 16) {
        char path[512];
        snprintf(path, sizeof path, "/Applications/%s/Info.plist", e->d_name);
        CFURLRef url = CFURLCreateFromFileSystemRepresentation(NULL, (UInt8 *)path, strlen(path), false);
        CFReadStreamRef st = CFReadStreamCreateWithFile(NULL, url);
        CFPropertyListRef pl = NULL;
        if (st && CFReadStreamOpen(st)) {
            pl = CFPropertyListCreateWithStream(NULL, st, 0, kCFPropertyListImmutable, NULL, NULL);
            CFReadStreamClose(st);
        }
        if (st) CFRelease(st);
        CFRelease(url);
        if (!pl) continue;
        Console *c = &consoles[nconsoles];
        if (CFGetTypeID(pl) == CFDictionaryGetTypeID()) {
            cfstr(CFDictionaryGetValue(pl, CFSTR("RetroSystem")), c->system, sizeof c->system);
            cfstr(CFDictionaryGetValue(pl, CFSTR("RetroTitle")), c->title, sizeof c->title);
            CFArrayRef exts = CFDictionaryGetValue(pl, CFSTR("RetroExtensions"));
            c->nexts = 0;
            if (exts && CFGetTypeID(exts) == CFArrayGetTypeID())
                for (CFIndex i = 0; i < CFArrayGetCount(exts) && c->nexts < 12; i++)
                    cfstr(CFArrayGetValueAtIndex(exts, i), c->exts[c->nexts++], 8);
            if (c->system[0] && c->nexts) nconsoles++;
        }
        CFRelease(pl);
    }
    if (d) closedir(d);
}

static Console *consoleNamed(const char *system) {
    for (int i = 0; i < nconsoles; i++) if (!strcmp(consoles[i].system, system)) return &consoles[i];
    return NULL;
}

static const char *extOf(const char *name) { const char *dot = strrchr(name, '.'); return dot ? dot + 1 : ""; }

static int takesExt(Console *c, const char *ext) {
    for (int i = 0; i < c->nexts; i++) if (!strcasecmp(c->exts[i], ext)) return 1;
    return 0;
}

static int keepsZip(const Console *c) { return c && !strcmp(c->system, "neogeo"); }
static int isPSX(const Console *c) { return c && !strcmp(c->system, "psx"); }
static int isNeoGeoBios(const Console *c, const char *name) {
    return keepsZip(c) && !strcasecmp(name, "neogeo.zip");
}

static Console *consoleForExt(const char *ext) {
    for (int i = 0; i < nconsoles; i++) if (takesExt(&consoles[i], ext)) return &consoles[i];
    return NULL;
}

// a plain file name: no folders, not hidden, no control characters
static int safeName(const char *n) {
    if (!n[0] || n[0] == '.' || strlen(n) > 200) return 0;
    for (const unsigned char *p = (const unsigned char *)n; *p; p++) if (*p < 32 || *p == '/' || *p == '\\') return 0;
    return 1;
}

// ---- responses ----

static void reply(int fd, const char *status, const char *type, const char *body, size_t len) {
    char h[256];
    int n = snprintf(h, sizeof h, "HTTP/1.0 %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n", status, type, len);
    write(fd, h, n);
    if (len) write(fd, body, len);
}

static void replyFile(int fd, const char *path, const char *type) {
    int f = open(path, O_RDONLY);
    struct stat st;
    if (f < 0 || fstat(f, &st)) { if (f >= 0) close(f); reply(fd, "500 Internal Server Error", "text/plain", "file missing", 12); return; }
    char *body = malloc(st.st_size);
    ssize_t len = read(f, body, st.st_size);
    close(f);
    reply(fd, "200 OK", type, body, len > 0 ? len : 0);
    free(body);
}

static void replyJSON(int fd, const char *status, const char *json) { reply(fd, status, "application/json", json, strlen(json)); }

static void replyError(int fd, const char *msg) {
    char j[512];
    snprintf(j, sizeof j, "{\"error\":\"%s\"}", msg);  // msg is always one of our own literals plus a safe name
    replyJSON(fd, "400 Bad Request", j);
}

typedef struct { char *s; size_t len, cap; } Buf;
static void put(Buf *b, const char *s, size_t n) {
    if (b->len + n + 1 > b->cap) { b->cap = (b->len + n + 1) * 2; b->s = realloc(b->s, b->cap); }
    memcpy(b->s + b->len, s, n); b->len += n; b->s[b->len] = 0;
}
static void puts_(Buf *b, const char *s) { put(b, s, strlen(s)); }
static void putJSONString(Buf *b, const char *s) {
    puts_(b, "\"");
    for (; *s; s++) {
        char e[8];
        if (*s == '"' || *s == '\\') { e[0] = '\\'; e[1] = *s; put(b, e, 2); }
        else if ((unsigned char)*s < 32) { snprintf(e, sizeof e, "\\u%04x", *s); puts_(b, e); }
        else put(b, s, 1);
    }
    puts_(b, "\"");
}

static int byName(const void *a, const void *b) { return strcasecmp(*(char **)a, *(char **)b); }

static const struct { const char *system, *name, *md5, *kind; unsigned size; } extraFirmware[] = {
    {"gba", "gba_bios.bin", "a860e8c0b6d573d191e4ec7db1b1e4f6", "gba", 16384},
    {"nes", "disksys.rom", "ca30b50f880eb660a320674ed365ef7a", "fds", 8192}
};
#ifndef ATV_SYSTEM_DIR
#define ATV_SYSTEM_DIR "/var/mobile/Documents/retro/system"
#endif

static int extraBiosIndex(const Console *console, const char *name) {
    for (unsigned i = 0; console && i < sizeof extraFirmware / sizeof *extraFirmware; ++i)
        if (!strcmp(console->system, extraFirmware[i].system) &&
            (!name || !strcasecmp(name, extraFirmware[i].name))) return i;
    return -1;
}

static int biosMatches(int input, unsigned expectedSize, const char *hash) {
    struct stat s;
    if (fstat(input, &s) || !S_ISREG(s.st_mode) || s.st_size != expectedSize) return 0;
    unsigned char data[16384], digest[16];
#ifdef __APPLE__
    CC_MD5_CTX md5;
    CC_MD5_Init(&md5);
#else
    EVP_MD_CTX *md5 = EVP_MD_CTX_new();
    if (!md5) return 0;
    if (!EVP_DigestInit_ex(md5, EVP_md5(), NULL)) { EVP_MD_CTX_free(md5); return 0; }
#endif
    int ok = 1;
    for (off_t pos = 0; pos < s.st_size; pos += sizeof data) {
        size_t remaining = (size_t)(s.st_size - pos);
        size_t length = remaining < sizeof data ? remaining : sizeof data;
        if (pread(input, data, length, pos) != (ssize_t)length) { ok = 0; break; }
#ifdef __APPLE__
        CC_MD5_Update(&md5, data, length);
#else
        if (!EVP_DigestUpdate(md5, data, length)) { ok = 0; break; }
#endif
    }
#ifdef __APPLE__
    CC_MD5_Final(digest, &md5);
#else
    if (!EVP_DigestFinal_ex(md5, digest, NULL)) ok = 0;
    EVP_MD_CTX_free(md5);
#endif
    if (!ok) return 0;
    char hex[33];
    for (unsigned i = 0; i < sizeof digest; ++i) snprintf(hex + i * 2, 3, "%02x", digest[i]);
    return !strcmp(hex, hash);
}

static void putBiosStatus(Buf *out, Console *console) {
    if (keepsZip(console)) {
        int f = open(ATVGAME_ROM_DIR "/neogeo/neogeo.zip", O_RDONLY | O_NOFOLLOW);
        char signature[4];
        int valid = f >= 0 && read(f, signature, sizeof signature) == sizeof signature &&
            !memcmp(signature, "PK\x03\x04", 4);
        if (f >= 0) close(f);
        puts_(out, ",\"bios\":{\"required\":true,\"present\":");
        puts_(out, valid ? "true,\"files\":[\"neogeo.zip\"]}" : "false,\"files\":[]}");
    } else if (isPSX(console)) {
        char path[512];
        unsigned matched = 0, invalid = 0;
        puts_(out, ",\"bios\":{\"required\":false,\"files\":[");
        for (unsigned i = 0; i < sizeof psxBioses / sizeof *psxBioses; ++i) {
            snprintf(path, sizeof path, ATVPSX_BIOS_DIR "/%s", psxBioses[i].name);
            int f = open(path, O_RDONLY | O_NOFOLLOW);
            if (f < 0) continue;
            if (biosMatches(f, 524288, psxBioses[i].md5)) {
                if (matched++) puts_(out, ",");
                putJSONString(out, psxBioses[i].name);
            } else ++invalid;
            close(f);
        }
        puts_(out, matched ? "],\"present\":true" : "],\"present\":false");
        if (invalid) puts_(out, ",\"invalid\":true");
        puts_(out, "}");
    } else if (!strcmp(console->system, "gb")) {
        puts_(out, ",\"bios\":{\"kind\":\"gb\",\"present\":false,\"files\":[]}");
    } else {
        int i = extraBiosIndex(console, NULL);
        if (i < 0) return;
        char path[512], info[192];
        snprintf(path, sizeof path, ATV_SYSTEM_DIR "/%s", extraFirmware[i].name);
        int f = open(path, O_RDONLY | O_NOFOLLOW);
        int present = f >= 0 && biosMatches(f, extraFirmware[i].size, extraFirmware[i].md5);
        snprintf(info, sizeof info, ",\"bios\":{\"kind\":\"%s\",\"present\":%s,\"invalid\":%s,\"files\":[",
                 extraFirmware[i].kind, present ? "true" : "false", f >= 0 && !present ? "true" : "false");
        if (f >= 0) close(f);
        puts_(out, info);
        if (present) putJSONString(out, extraFirmware[i].name);
        puts_(out, "]}");
    }
}

static void listConsoles(int fd) {
    Buf b = {0};
    puts_(&b, "[");
    for (int i = 0; i < nconsoles; i++) {
        Console *c = &consoles[i];
        if (i) puts_(&b, ",");
        puts_(&b, "{\"system\":"); putJSONString(&b, c->system);
        puts_(&b, ",\"title\":"); putJSONString(&b, c->title);
        puts_(&b, ",\"exts\":[");
        for (int k = 0; k < c->nexts; k++) { if (k) puts_(&b, ","); putJSONString(&b, c->exts[k]); }
        puts_(&b, "],\"games\":[");
        char dir[256], *names[1024];
        int n = 0;
        snprintf(dir, sizeof dir, ATVGAME_ROM_DIR "/%s", c->system);
        DIR *d = opendir(dir);
        struct dirent *e;
        while (d && (e = readdir(d)) && n < 1024)
            if (e->d_name[0] != '.') {
                if (isPSX(c) && !strcasecmp(extOf(e->d_name), "psxset") && psxPlain(e->d_name)) {
                    char group[768], game[256];
                    snprintf(group, sizeof group, "%s/%s", dir, e->d_name);
                    if (psxGroupGame(group, game)) names[n++] = strdup(e->d_name);
                } else if (takesExt(c, extOf(e->d_name)) && !isNeoGeoBios(c, e->d_name) &&
                           (!isPSX(c) || !psxHidden(dir, e->d_name))) names[n++] = strdup(e->d_name);
            }
        if (d) closedir(d);
        qsort(names, n, sizeof *names, byName);
        for (int k = 0; k < n; k++) { if (k) puts_(&b, ","); putJSONString(&b, names[k]); free(names[k]); }
        puts_(&b, "]");
        putBiosStatus(&b, c);
        puts_(&b, "}");
    }
    puts_(&b, "]");
    replyJSON(fd, "200 OK", b.s);
    free(b.s);
}

// ---- saving ----

static int ensureDir(Console *c, char *dir, size_t n) {
    snprintf(dir, n, ATVGAME_ROM_DIR "/%s", c->system);
    mkdir(ATVGAME_ROM_DIR, 0755);
    return !mkdir(dir, 0755) || errno == EEXIST;
}

// writes via a temp file so a half-finished upload never shows up as a game
static int saveFile(Console *c, const char *name, const void *data, size_t len) {
    char dir[256], tmp[512], path[512];
    if (!ensureDir(c, dir, sizeof dir)) return 0;
    snprintf(tmp, sizeof tmp, "%s/.upload-%d", dir, getpid());
    snprintf(path, sizeof path, "%s/%s", dir, name);
    int f = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (f < 0) return 0;
    int ok = write(f, data, len) == (ssize_t)len;
    ok = !close(f) && ok;
    if (ok) ok = !rename(tmp, path);
    if (!ok) unlink(tmp);
    return ok;
}

static uint16_t le16(const uint8_t *p) { return p[0] | p[1] << 8; }
static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
#include "psx-zip.h"

// Extracts the ROMs in a zip (stored or deflated entries) into the console's folder. With no console
// given, the first ROM picks it. Appends the saved names to *saved; returns the console or NULL.
// shortcut: no zip64 or encrypted entries; ROM zips never need them.
// Offsets come from the upload, so bounds checks are done in 64 bits: on the ATV2 size_t is 32 and offset + n could wrap.
static Console *saveZip(Console *c, const uint8_t *z, size_t len, Buf *saved, const char **err) {
    *err = c ? "That zip has no games for this console in it" : "That zip has no games in it";
    if (len < 22) { *err = "That zip is damaged"; return NULL; }
    size_t eocd = len - 22, stop = len > 65557 ? len - 65557 : 0;
    while (eocd > stop && le32(z + eocd) != 0x06054b50) eocd--;
    if (le32(z + eocd) != 0x06054b50) { *err = "That zip is damaged"; return NULL; }
    size_t p = le32(z + eocd + 16), count = le16(z + eocd + 10), nsaved = 0;
    for (size_t i = 0; i < count; i++) {
        if ((uint64_t)p + 46 > len || le32(z + p) != 0x02014b50) { *err = "That zip is damaged"; break; }
        int method = le16(z + p + 10), flags = le16(z + p + 8);
        size_t csize = le32(z + p + 20), usize = le32(z + p + 24), nlen = le16(z + p + 28);
        size_t next = p + 46 + nlen + le16(z + p + 30) + le16(z + p + 32), loc = le32(z + p + 42);
        if (p + 46 + nlen > len) { *err = "That zip is damaged"; break; }
        char full[512], *name;
        snprintf(full, sizeof full, "%.*s", (int)nlen, z + p + 46);
        name = strrchr(full, '/') ? strrchr(full, '/') + 1 : full;
        p = next;
        Console *target = c ? c : consoleForExt(extOf(name));
        if (!target || keepsZip(target) || !takesExt(target, extOf(name)) || !safeName(name) || (flags & 1) || usize > MAX_UPLOAD) continue;
        if ((uint64_t)loc + 30 > len || le32(z + loc) != 0x04034b50) continue;
        size_t data = loc + 30 + le16(z + loc + 26) + le16(z + loc + 28);
        if ((uint64_t)data + csize > len) continue;
        uint8_t *out = malloc(usize ? usize : 1);
        int ok = 0;
        if (method == 0 && csize == usize) { memcpy(out, z + data, usize); ok = 1; }
        else if (method == 8) {
            z_stream s = {0};
            s.next_in = (Bytef *)(z + data); s.avail_in = csize; s.next_out = out; s.avail_out = usize;
            ok = inflateInit2(&s, -MAX_WBITS) == Z_OK && inflate(&s, Z_FINISH) == Z_STREAM_END && s.total_out == usize;
            inflateEnd(&s);
        }
        if (ok && saveFile(target, name, out, usize)) {
            c = target;
            if (nsaved++) puts_(saved, ",");
            putJSONString(saved, name);
        }
        free(out);
    }
    return nsaved ? c : NULL;
}

// ---- requests ----

static int hexval(int ch) { return ch >= '0' && ch <= '9' ? ch - '0' : (ch | 32) >= 'a' && (ch | 32) <= 'f' ? (ch | 32) - 'a' + 10 : -1; }

// copies query parameter `key` (url-decoded) into out; returns 1 if present
static int param(const char *query, const char *key, char *out, size_t n) {
    size_t kl = strlen(key);
    for (const char *p = query; p && *p; p = strchr(p, '&') ? strchr(p, '&') + 1 : NULL) {
        if (strncmp(p, key, kl) || p[kl] != '=') continue;
        size_t o = 0;
        for (p += kl + 1; *p && *p != '&' && o + 1 < n; p++) {
            if (*p == '%' && hexval(p[1]) >= 0 && hexval(p[2]) >= 0) { out[o++] = hexval(p[1]) * 16 + hexval(p[2]); p += 2; }
            else out[o++] = *p == '+' ? ' ' : *p;
        }
        out[o] = 0;
        return 1;
    }
    return 0;
}

static void upload(int fd, const char *query, size_t clen, const char *body, size_t have) {
    char name[256], system[32] = "";
    param(query, "system", system, sizeof system);
    if (!param(query, "name", name, sizeof name) || !safeName(name)) return replyError(fd, "Bad file name");
    if (clen == 0) return replyError(fd, "That file is empty");
    Console *c = system[0] ? consoleNamed(system) : NULL;
    if (system[0] && !c) return replyError(fd, "Unknown console");
    if (clen > (isPSX(c) ? MAX_PSX_UPLOAD : MAX_UPLOAD))
        return replyError(fd, "File too large. For PlayStation discs, choose PlayStation first.");
    int zip = !strcasecmp(extOf(name), "zip");
    // Keep auto-detection for existing zipped console ROMs. The BIOS has an unambiguous name.
    if (!c && !strcasecmp(name, "neogeo.zip")) c = consoleNamed("neogeo");
    if (!c && !strcasecmp(extOf(name), "bin") && consoleNamed("psx"))
        return replyError(fd, "Choose PlayStation or Genesis explicitly for .bin files");
    int keep = keepsZip(c);
    int psxBios = isPSX(c) ? psxBiosIndex(name) : -1;
    int extraBios = extraBiosIndex(c, name);
    if (psxBios >= 0 && clen != 524288) return replyError(fd, "A PlayStation BIOS must be exactly 512 KiB");
    if (extraBios >= 0 && clen != extraFirmware[extraBios].size) return replyError(fd, "BIOS file has the wrong size");
    if (isPSX(c) && zip && (!psxPlain(name) || strlen(name) <= 4 || strlen(name) > 197))
        return replyError(fd, "Use a plain file name for the PlayStation ZIP");
    if (keep && !zip) return replyError(fd, "Neo Geo needs the original romset ZIP");
    if (keep) strcpy(strrchr(name, '.'), ".zip"); // the core looks for a lowercase extension
    int bios = isNeoGeoBios(c, name) || psxBios >= 0 || extraBios >= 0;
    if (isNeoGeoBios(c, name)) strcpy(name, "neogeo.zip");
    if (psxBios >= 0) strcpy(name, psxBioses[psxBios].name);
    if (extraBios >= 0) strcpy(name, extraFirmware[extraBios].name);
    if (!zip) {
        if (!c) c = consoleForExt(extOf(name));
        if (!c) return replyError(fd, "Can't tell which console this is for. Pick the console and try again.");
        int sidecar = isPSX(c) && !strcasecmp(extOf(name), "sbi");
        if (psxBios < 0 && extraBios < 0 && !sidecar && !takesExt(c, extOf(name)))
            return replyError(fd, "That console can't play this kind of file");
    }
    // stream the body to a temp file: the ATV2 has 256 MB of RAM
    char tmp[256], dir[256], path[512];
    snprintf(tmp, sizeof tmp, ATVGAME_ROM_DIR "/.upload-%d", getpid());
    mkdir(ATVGAME_ROM_DIR, 0755);
    if (isPSX(c)) {
        struct statfs disk;
        if (statfs(ATVGAME_ROM_DIR, &disk) || (uint64_t)disk.f_bavail * disk.f_bsize < clen + 8ull * 1024 * 1024)
            return replyError(fd, "Not enough free space for this PlayStation file");
    }
    int f = open(tmp, O_RDWR | O_CREAT | O_TRUNC, 0644);
    if (f < 0) return replyError(fd, "Couldn't save the file on the Apple TV");
    int ok = write(f, body, have) == (ssize_t)have;
    char chunk[65536];
    for (size_t got = have; ok && got < clen;) {
        ssize_t r = read(fd, chunk, clen - got < sizeof chunk ? clen - got : sizeof chunk);
        if (r <= 0) { close(f); unlink(tmp); return; }  // the browser went away
        ok = write(f, chunk, r) == r;
        got += r;
    }
    Buf saved = {0};
    puts_(&saved, "[");
    const char *err = "Couldn't save the file on the Apple TV";
    if (!ok) c = NULL;
    else if (psxBios >= 0 || extraBios >= 0) {
        unsigned size = psxBios >= 0 ? 524288 : extraFirmware[extraBios].size;
        const char *hash = psxBios >= 0 ? psxBioses[psxBios].md5 : extraFirmware[extraBios].md5;
        if (!biosMatches(f, size, hash)) { err = "This BIOS checksum does not match the selected filename"; c = NULL; }
        else {
            mkdir("/var/mobile/Documents/retro", 0755);
            mkdir(ATV_SYSTEM_DIR, 0755);
            if (psxBios >= 0) mkdir(ATVPSX_BIOS_DIR, 0755);
            snprintf(path, sizeof path, "%s/%s", psxBios >= 0 ? ATVPSX_BIOS_DIR : ATV_SYSTEM_DIR, name);
            if (!rename(tmp, path)) putJSONString(&saved, name);
            else c = NULL;
        }
    } else if (keep) {
        uint8_t signature[4];
        if (pread(f, signature, sizeof signature, 0) != sizeof signature ||
            le32(signature) != 0x04034b50) {
            err = "Expected a Neo Geo ZIP archive";
            c = NULL;
        } else if (ensureDir(c, dir, sizeof dir)) {
            snprintf(path, sizeof path, "%s/%s", dir, name);
            if (!rename(tmp, path)) putJSONString(&saved, name);
            else c = NULL;
        } else c = NULL;
    } else if (zip && isPSX(c)) {
        char group[216];
        if (!ensureDir(c, dir, sizeof dir) || !psxImportZip(f, clen, dir, name, group, takesExt(c, "chd"))) {
            c = NULL;
            err = "Invalid PlayStation ZIP or insufficient space. Keep files flat and add one M3U for multiple discs.";
        } else putJSONString(&saved, group);
    } else if (zip) {
        void *z = mmap(NULL, clen, PROT_READ, MAP_PRIVATE, f, 0);
        c = z == MAP_FAILED ? NULL : saveZip(c, z, clen, &saved, &err);
        if (z != MAP_FAILED) munmap(z, clen);
    } else if (ensureDir(c, dir, sizeof dir)) {
        snprintf(path, sizeof path, "%s/%s", dir, name);
        if (!rename(tmp, path)) putJSONString(&saved, name);
        else c = NULL;
    } else c = NULL;
    close(f);
    unlink(tmp);  // already gone if it was renamed into place
    puts_(&saved, "]");
    if (!c) { free(saved.s); return replyError(fd, err); }
    Buf b = {0};
    puts_(&b, "{\"system\":"); putJSONString(&b, c->system);
    puts_(&b, ",\"title\":"); putJSONString(&b, c->title);
    if (bios) puts_(&b, ",\"bios\":true");
    puts_(&b, ",\"saved\":"); puts_(&b, saved.s); puts_(&b, "}");
    replyJSON(fd, "200 OK", b.s);
    free(b.s); free(saved.s);
}

// only games the page lists can go: a plain name with one of the console's ROM extensions.
// Battery saves stay, so a game added back keeps its progress.
static void removeGame(int fd, const char *query) {
    char name[256], system[32], path[512];
    if (!param(query, "system", system, sizeof system) || !param(query, "name", name, sizeof name)) return replyError(fd, "Bad request");
    Console *c = consoleNamed(system);
    if (!c) return replyError(fd, "Unknown console");
    if (isPSX(c) && psxPlain(name) && !strcasecmp(extOf(name), "psxset")) {
        char game[256];
        snprintf(path, sizeof path, ATVGAME_ROM_DIR "/psx/%s", name);
        if (!psxGroupGame(path, game)) return replyError(fd, "Disc set not found");
        psxRemoveFiles(path);
        if (!access(path, F_OK)) return replyError(fd, "Couldn't remove the disc set");
        return replyJSON(fd, "200 OK", "{}");
    }
    if (!safeName(name) || !takesExt(c, extOf(name)) || isNeoGeoBios(c, name))
        return replyError(fd, "Bad file name");
    snprintf(path, sizeof path, ATVGAME_ROM_DIR "/%s/%s", c->system, name);
    if (unlink(path) && errno != ENOENT) return replyError(fd, "Couldn't delete the game");
    replyJSON(fd, "200 OK", "{}");
}

#include "webpad.h"

static char localPowerKey[ATVPOWER_KEY_LENGTH + 2];

static bool powerOnLocalNetwork(int fd, const char *request) {
    struct sockaddr_in local, peer;
    socklen_t localLength = sizeof local, peerLength = sizeof peer;
    char host[24], address[INET_ADDRSTRLEN], origin[32], expected[32];
    if (getsockname(fd, (struct sockaddr *)&local, &localLength) || local.sin_family != AF_INET ||
        getpeername(fd, (struct sockaddr *)&peer, &peerLength) || peer.sin_family != AF_INET ||
        !inet_ntop(AF_INET, &local.sin_addr, address, sizeof address) ||
        !webpadHeader(request, "Host", host, sizeof host) ||
        !webpadHeader(request, "Origin", origin, sizeof origin)) return false;
    char withPort[24];
    snprintf(withPort, sizeof withPort, "%s:%d", address, PORT);
    if (strcmp(host, address) && strcmp(host, withPort)) return false;
    snprintf(expected, sizeof expected, "http://%s", host);
    if (strcmp(origin, expected)) return false;

    uint32_t localAddress = ntohl(local.sin_addr.s_addr);
    if ((localAddress >> 24) != 10 && (localAddress >> 24) != 127 &&
        (localAddress >> 20) != 0xac1 && (localAddress >> 16) != 0xc0a8) return false;
    struct ifaddrs *interfaces;
    if (getifaddrs(&interfaces)) return false;
    bool sameSubnet = false;
    for (struct ifaddrs *it = interfaces; it; it = it->ifa_next) {
        if (!it->ifa_addr || !it->ifa_netmask || it->ifa_addr->sa_family != AF_INET) continue;
        const struct sockaddr_in *address = (const struct sockaddr_in *)it->ifa_addr;
        const struct sockaddr_in *netmask = (const struct sockaddr_in *)it->ifa_netmask;
        if (address->sin_addr.s_addr == local.sin_addr.s_addr && netmask->sin_addr.s_addr &&
            !((peer.sin_addr.s_addr ^ local.sin_addr.s_addr) & netmask->sin_addr.s_addr)) {
            sameSubnet = true;
            break;
        }
    }
    freeifaddrs(interfaces);
    return sameSubnet;
}

static void powerRequest(int fd, const char *request, const char *query) {
    char action[16];
    if (!param(query, "action", action, sizeof action) || !powerActionValid(action))
        return replyError(fd, "Unknown power action");
    if (!powerOnLocalNetwork(fd, request))
        return replyJSON(fd, "403 Forbidden", "{\"error\":\"Open Remote using the Apple TV's local IP address\"}");
    if (!localPowerKey[0])
        return replyJSON(fd, "503 Service Unavailable", "{\"error\":\"Power is not enabled on this Apple TV\"}");

    int input[2];
    if (pipe(input)) return replyJSON(fd, "503 Service Unavailable", "{\"error\":\"Power helper unavailable\"}");
    signal(SIGCHLD, SIG_DFL);
    pid_t child = fork();
    if (child == 0) {
        close(input[1]);
        close(fd);
        if (input[0] != STDIN_FILENO) {
            if (dup2(input[0], STDIN_FILENO) < 0) _exit(POWER_UNAVAILABLE);
            close(input[0]);
        }
        execl(ATVPOWER_PROGRAM, ATVPOWER_PROGRAM, action, (char *)NULL);
        _exit(POWER_UNAVAILABLE);
    }
    close(input[0]);
    if (child > 0) (void)write(input[1], localPowerKey, ATVPOWER_KEY_LENGTH + 1);
    close(input[1]);
    int status;
    if (child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status)) {
        if (WEXITSTATUS(status) == POWER_ACCEPTED) return replyJSON(fd, "202 Accepted", "{}");
    }
    replyJSON(fd, "503 Service Unavailable", "{\"error\":\"Power action unavailable\"}");
}

static void serve(int fd) {
    struct timeval tv = { 60, 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    char req[8193];
    size_t n = 0;
    char *end = NULL;
    while (n < sizeof req - 1 && !end) {
        ssize_t r = read(fd, req + n, sizeof req - 1 - n);
        if (r <= 0) return;
        n += r; req[n] = 0;
        end = strstr(req, "\r\n\r\n");
    }
    if (!end) return;
    *end = 0;
    char method[8], target[2048];
    if (sscanf(req, "%7s %2047s", method, target) != 2) return;
    char *query = strchr(target, '?');
    if (query) *query++ = 0;
    char *cl = strcasestr(req, "\r\nContent-Length:");
    size_t clen = cl ? strtoul(cl + 17, NULL, 10) : 0;
    if (!strcmp(method, "POST") && !strcasestr(req, "\r\nX-ATV:")) {
        reply(fd, "403 Forbidden", "text/plain", "missing X-ATV header", 20);
    } else if (!strcmp(method, "GET") && !strcmp(target, "/")) {
        replyFile(fd, PAGE_DIR "index.html", "text/html; charset=utf-8");
    } else if (!strcmp(method, "GET") && !strcmp(target, "/remote")) {
        replyFile(fd, PAGE_DIR "remote.html", "text/html; charset=utf-8");
    } else if (!strcmp(method, "GET") && !strcmp(target, "/remote/manifest.webmanifest")) {
        replyFile(fd, PAGE_DIR "gamepad.webmanifest", "application/manifest+json");
    } else if (!strcmp(method, "GET") && !strcmp(target, "/remote/icon-192.png")) {
        replyFile(fd, PAGE_DIR "gamepad-icon-192.png", "image/png");
    } else if (!strcmp(method, "GET") && !strcmp(target, "/remote/icon-512.png")) {
        replyFile(fd, PAGE_DIR "gamepad-icon-512.png", "image/png");
    } else if (!strcmp(method, "GET") && !strcmp(target, WEBPAD_SOCKET)) {
        webpadServe(fd, req, query);
    } else if (!strcmp(method, "GET") && !strcmp(target, "/api/gamepad/slots")) {
        webpadSlots(fd);
    } else if (!strcmp(method, "POST") && !strcmp(target, "/api/press")) {
        char button[16];
        if (!param(query, "button", button, sizeof button) || atvremote_press(button)) replyError(fd, "Unknown button");
        else replyJSON(fd, "200 OK", "{}");
    } else if (!strcmp(method, "POST") && !strcmp(target, "/api/power")) {
        powerRequest(fd, req, query);
    } else if (!strcmp(method, "POST") && !strcmp(target, "/api/close")) {
        atvremote_close_active();
        replyJSON(fd, "200 OK", "{}");
    } else if (!strcmp(method, "GET") && !strcmp(target, "/api/screenshot")) {
        // libnotify won't post from a fork child that hasn't exec'd, so atvopen asks the tweak for us
        signal(SIGCHLD, SIG_DFL);  // inherited SIG_IGN would make system() lose atvopen's exit status
        if (system("/usr/bin/atvopen --screenshot >/dev/null")) reply(fd, "503 Service Unavailable", "text/plain", "no screenshot", 13);
        else replyFile(fd, ATVSHOT_FILE, "image/png");
    } else if (!strcmp(method, "GET") && !strcmp(target, "/api/consoles")) {
        loadConsoles();
        listConsoles(fd);
    } else if (!strcmp(method, "POST") && !strcmp(target, "/api/upload")) {
        loadConsoles();
        size_t have = n - (end + 4 - req);
        upload(fd, query, clen, end + 4, have > clen ? clen : have);
    } else if (!strcmp(method, "POST") && !strcmp(target, "/api/delete")) {
        loadConsoles();
        removeGame(fd, query);
    } else {
        reply(fd, "404 Not Found", "text/plain", "not found", 9);
    }
}

// ---- selftest ----

static void put16(uint8_t *p, unsigned v) { p[0] = v; p[1] = v >> 8; }
static void put32(uint8_t *p, uint32_t v) { put16(p, v); put16(p + 2, v >> 16); }

// A zip holding one uncompressed file; cdOffset 0 = the real central directory offset.
static size_t makeZip(uint8_t *z, const char *name, const char *data, uint32_t cdOffset) {
    size_t n = strlen(name), d = strlen(data), cd = 30 + n + d;
    memset(z, 0, cd + 46 + n + 22);
    put32(z, 0x04034b50); put32(z + 18, d); put32(z + 22, d); put16(z + 26, n);
    memcpy(z + 30, name, n); memcpy(z + 30 + n, data, d);
    uint8_t *c = z + cd;
    put32(c, 0x02014b50); put32(c + 20, d); put32(c + 24, d); put16(c + 28, n); memcpy(c + 46, name, n);
    uint8_t *e = c + 46 + n;
    put32(e, 0x06054b50); put16(e + 8, 1); put16(e + 10, 1); put32(e + 12, 46 + n); put32(e + 16, cdOffset ? cdOffset : cd);
    return cd + 46 + n + 22;
}

static void selftest(void) {
    assert(safeName("Game (USA).sfc") && !safeName(".hidden") && !safeName("a/b.nes") && !safeName("..") && !safeName(""));
    char v[16];
    assert(param("name=a%20b+c&x=1", "name", v, sizeof v) && !strcmp(v, "a b c") && !param("x=1", "name", v, sizeof v));
    Console c = { "selftest", "Self test", { "bin" }, 1 };
    uint8_t z[512];
    const char *err;
    Buf saved = {0};
    size_t len = makeZip(z, "dir/a.bin", "hello", 0);
    assert(saveZip(&c, z, len, &saved, &err) == &c && !strcmp(saved.s, "\"a.bin\""));
    char got[8] = "";
    FILE *f = fopen(ATVGAME_ROM_DIR "/selftest/a.bin", "r");
    assert(f && fgets(got, sizeof got, f) && !strcmp(got, "hello"));
    fclose(f);
    unlink(ATVGAME_ROM_DIR "/selftest/a.bin"); rmdir(ATVGAME_ROM_DIR "/selftest");
    len = makeZip(z, "a.txt", "hello", 0);  // not a ROM for this console
    assert(!saveZip(&c, z, len, &saved, &err) && strstr(err, "no games"));
    len = makeZip(z, "a.bin", "hello", 0xfffffff0);  // an offset that wraps around in 32 bits
    assert(!saveZip(&c, z, len, &saved, &err) && strstr(err, "damaged"));
    assert(!saveZip(&c, z, 10, &saved, &err) && strstr(err, "damaged"));
    free(saved.s);
    puts("selftest ok");
}

int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "selftest")) { selftest(); return 0; }
    signal(SIGCHLD, SIG_IGN);  // children reap themselves
    signal(SIGPIPE, SIG_IGN);
    int s = socket(AF_INET, SOCK_STREAM, 0), one = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(PORT), .sin_addr.s_addr = htonl(INADDR_ANY) };
    if (s < 0 || bind(s, (struct sockaddr *)&a, sizeof a) || listen(s, 16)) { perror("atvromsd: listen"); return 1; }
    // Load the root helper credential once. The browser never receives or provides it.
    if (powerReadKey(localPowerKey)) localPowerKey[ATVPOWER_KEY_LENGTH] = '\n';
    else localPowerKey[0] = '\0';
    if (setgid(MOBILE_UID) || setuid(MOBILE_UID)) { perror("atvromsd: setuid"); return 1; }
    fprintf(stderr, "atvromsd: listening on port %d\n", PORT);
    for (;;) {
        int fd = accept(s, NULL, NULL);
        if (fd < 0) continue;
        if (fork() == 0) { close(s); serve(fd); shutdown(fd, SHUT_WR); close(fd); _exit(0); }
        close(fd);
    }
}

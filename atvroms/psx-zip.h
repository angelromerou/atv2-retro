// Streaming importer for PlayStation disc ZIPs. Its group becomes visible in one rename.
typedef struct {
    char name[201];
    uint32_t compressed, size, offset, crc;
    uint16_t method, flags;
} PSXZipEntry;

enum { PSX_ZIP_FILES = 64, PSX_ZIP_TAIL = 65557 };

static int psxZipEntry(int input, const PSXZipEntry *entry, off_t central, const char *path) {
    uint8_t header[30];
    char name[201];
    size_t expected = strlen(entry->name);
    if (pread(input, header, sizeof header, entry->offset) != sizeof header ||
        le32(header) != 0x04034b50 || le16(header + 6) != entry->flags ||
        le16(header + 8) != entry->method || le16(header + 26) != expected ||
        pread(input, name, expected, (off_t)entry->offset + sizeof header) != (ssize_t)expected ||
        memcmp(name, entry->name, expected)) return 0;
    off_t offset = (off_t)entry->offset + sizeof header + expected + le16(header + 28);
    if (offset > central || entry->compressed > central - offset) return 0;
    if (entry->method == 0 && entry->compressed != entry->size) return 0;
    FILE *file = fopen(path, "wb");
    if (!file) return 0;

    z_stream deflate = {0};
    int streaming = entry->method == 8;
    int ok = !streaming || inflateInit2(&deflate, -MAX_WBITS) == Z_OK;
    int finished = !streaming;
    unsigned char compressed[32768], plain[32768];
    unsigned remaining = entry->compressed, written = 0;
    uLong crc = crc32(0, NULL, 0);
    while (ok && remaining) {
        size_t count = remaining < sizeof compressed ? remaining : sizeof compressed;
        if (pread(input, compressed, count, offset) != (ssize_t)count) { ok = 0; break; }
        offset += count;
        remaining -= count;
        if (!streaming) {
            crc = crc32(crc, compressed, count);
            written += count;
            ok = fwrite(compressed, 1, count, file) == count;
            continue;
        }
        deflate.avail_in = count;
        deflate.next_in = compressed;
        do {
            deflate.avail_out = sizeof plain;
            deflate.next_out = plain;
            int status = inflate(&deflate, Z_NO_FLUSH);
            size_t produced = sizeof plain - deflate.avail_out;
            if ((status != Z_OK && status != Z_STREAM_END) || produced > entry->size - written) { ok = 0; break; }
            crc = crc32(crc, plain, produced);
            written += produced;
            if (fwrite(plain, 1, produced, file) != produced) { ok = 0; break; }
            if (status == Z_STREAM_END) {
                finished = 1;
                ok = !remaining && !deflate.avail_in;
                break;
            }
        } while (deflate.avail_in || !deflate.avail_out);
    }
    if (streaming && deflate.state) inflateEnd(&deflate);
    if (fclose(file)) ok = 0;
    return ok && finished && written == entry->size && crc == entry->crc;
}

static void psxRemoveFiles(const char *dir) {
    DIR *handle = opendir(dir);
    if (!handle) return;
    struct dirent *entry;
    char path[768];
    while ((entry = readdir(handle))) {
        if (!psxPlain(entry->d_name)) continue;
        if (snprintf(path, sizeof path, "%s/%s", dir, entry->d_name) < (int)sizeof path) unlink(path);
    }
    closedir(handle);
    rmdir(dir);
}

static int psxZipIndex(int input, size_t length, PSXZipEntry entries[PSX_ZIP_FILES],
                       unsigned *count, off_t *central, int allowChd) {
    uint8_t tail[PSX_ZIP_TAIL];
    size_t window = length < sizeof tail ? length : sizeof tail;
    if (window < 22 || pread(input, tail, window, length - window) != (ssize_t)window) return 0;
    uint8_t *end = NULL;
    for (size_t i = window - 22;; --i) {
        if (le32(tail + i) == 0x06054b50 && i + 22 + le16(tail + i + 20) == window) { end = tail + i; break; }
        if (!i) break;
    }
    if (!end || le16(end + 4) || le16(end + 6) || le16(end + 8) != le16(end + 10)) return 0;
    unsigned records = le16(end + 10);
    off_t offset = le32(end + 16), size = le32(end + 12);
    off_t endOffset = length - window + (end - tail);
    if (!records || records > PSX_ZIP_FILES || offset > endOffset || size > endOffset - offset) return 0;
    *central = offset;
    off_t boundary = offset + size;
    *count = 0;
    for (unsigned i = 0; i < records; ++i) {
        uint8_t header[46];
        if (boundary - offset < (off_t)sizeof header || pread(input, header, sizeof header, offset) != sizeof header ||
            le32(header) != 0x02014b50 || le16(header + 34)) return 0;
        unsigned nameLength = le16(header + 28);
        unsigned next = sizeof header + nameLength + le16(header + 30) + le16(header + 32);
        if (!nameLength || nameLength > 200 || next > boundary - offset) return 0;
        PSXZipEntry entry;
        if (pread(input, entry.name, nameLength, offset + sizeof header) != nameLength) return 0;
        offset += next;
        entry.name[nameLength] = 0;
        unsigned mode = le32(header + 38) >> 16;
        if (strlen(entry.name) != nameLength || !psxPlain(entry.name) || (mode & 0170000) == 0120000) return 0;
        const char *extension = psxExt(entry.name);
        if (!allowChd && !strcasecmp(extension, "chd")) return 0;
        if (!psxPlayable(entry.name) && strcasecmp(extension, "sbi")) continue;
        entry.flags = le16(header + 8);
        entry.method = le16(header + 10);
        entry.crc = le32(header + 16);
        entry.compressed = le32(header + 20);
        entry.size = le32(header + 24);
        entry.offset = le32(header + 42);
        if (entry.flags & ~0x080e || (entry.method != 0 && entry.method != 8) ||
            !entry.size || entry.size > MAX_PSX_UPLOAD || entry.offset >= *central) return 0;
        for (unsigned k = 0; k < *count; ++k)
            if (!strcasecmp(entries[k].name, entry.name)) return 0;
        entries[(*count)++] = entry;
    }
    return *count > 0;
}

static int psxImportZip(int input, size_t length, const char *dir, const char *name, char group[216], int allowChd) {
    PSXZipEntry entries[PSX_ZIP_FILES];
    unsigned count;
    off_t central;
    if (!psxZipIndex(input, length, entries, &count, &central, allowChd)) return 0;
    uint64_t bytes = 0;
    for (unsigned i = 0; i < count; ++i) bytes += entries[i].size;
    struct statfs disk;
    if (bytes > MAX_PSX_UPLOAD || statfs(dir, &disk) || (uint64_t)disk.f_bavail * disk.f_bsize < bytes + 8 * 1024 * 1024)
        return 0;

    snprintf(group, 216, "%.*s.psxset", (int)(strlen(name) - 4), name);
    char stage[512], destination[768], path[768], game[256];
    snprintf(stage, sizeof stage, "%s/.psxzip-XXXXXX", dir);
    snprintf(destination, sizeof destination, "%s/%s", dir, group);
    if (!mkdtemp(stage)) return 0;
    int ok = 1;
    for (unsigned i = 0; i < count && ok; ++i) {
        snprintf(path, sizeof path, "%s/%s", stage, entries[i].name);
        ok = psxZipEntry(input, &entries[i], central, path);
    }
    for (unsigned i = 0; i < count && ok; ++i)
        ok = psxDescriptor(stage, entries[i].name, NULL, 1);
    if (ok) ok = psxGroupGame(stage, game);
    if (ok) ok = !chmod(stage, 0755) && !rename(stage, destination);
    if (!ok) psxRemoveFiles(stage);
    return ok;
}

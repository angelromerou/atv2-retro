#ifndef ATVPSX_H
#define ATVPSX_H

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#ifndef ATVPSX_BIOS_DIR
#define ATVPSX_BIOS_DIR "/var/mobile/Documents/retro/system/psx"
#endif

static const struct { const char *name, *md5; } psxBioses[] = {
    {"scph5500.bin", "8dd7d5296a650fac7319bce665a6a53c"},
    {"scph5501.bin", "490f666e1afb15b7362b406ed1cea246"},
    {"scph5502.bin", "32736f17079d0b2b7024407c39bd3050"},
    {"scph1001.bin", "924e392ed05558ffdb115408c263dccf"},
    {"PSXONPSP660.bin", "c53ca5908936d412331790f4426c6c33"}
};

static int psxBiosIndex(const char *name) {
    for (unsigned i = 0; i < sizeof psxBioses / sizeof *psxBioses; ++i)
        if (!strcasecmp(name, psxBioses[i].name)) return i;
    return -1;
}

static const char *psxExt(const char *name) {
    const char *dot = strrchr(name, '.');
    return dot ? dot + 1 : "";
}

static int psxPlain(const char *name) {
    if (!name[0] || name[0] == '.' || strlen(name) > 200) return 0;
    for (; *name; ++name)
        if ((unsigned char)*name < 32 || *name == '/' || *name == '\\' || *name == ':') return 0;
    return 1;
}

// 1 for a file reference, 0 for metadata/comment, -1 for an invalid reference.
static int psxReference(char *line, int cue, char **name) {
    while (isspace((unsigned char)*line)) ++line;
    if (!*line || *line == '#') return 0;
    if (cue) {
        if (strncasecmp(line, "FILE", 4) || !isspace((unsigned char)line[4])) return 0;
        line += 4;
        while (isspace((unsigned char)*line)) ++line;
    }
    if (*line == '"') {
        ++line;
        char *end = strchr(line, '"');
        if (!end) return -1;
        *end = 0;
    } else {
        char *end = line + strlen(line);
        if (cue) {
            end = line + strcspn(line, " \t\r\n");
        } else {
            while (end > line && isspace((unsigned char)end[-1])) --end;
        }
        *end = 0;
    }
    if (!psxPlain(line)) return -1;
    const char *extension = psxExt(line);
    if (cue && strcasecmp(extension, "bin") && strcasecmp(extension, "iso")) return -1;
    if (!cue && strcasecmp(extension, "cue") && strcasecmp(extension, "iso") &&
        strcasecmp(extension, "bin") && strcasecmp(extension, "pbp") && strcasecmp(extension, "chd")) return -1;
    *name = line;
    return 1;
}

static int psxDescriptor(const char *directory, const char *descriptor, const char *find, int validateFiles) {
    int cue = !strcasecmp(psxExt(descriptor), "cue");
    if (!cue && strcasecmp(psxExt(descriptor), "m3u")) return find ? 0 : 1;
    char path[768];
    if (snprintf(path, sizeof path, "%s/%s", directory, descriptor) >= (int)sizeof path) return 0;
    struct stat properties;
    if (lstat(path, &properties) || !S_ISREG(properties.st_mode) || properties.st_size > 65536) return 0;
    FILE *file = fopen(path, "r");
    if (!file) return 0;
    char line[512];
    int result = 0;
    while (fgets(line, sizeof line, file)) {
        char *reference;
        if (!strchr(line, '\n') && !feof(file)) { result = 0; break; }
        int state = psxReference(line, cue, &reference);
        if (state < 0) { result = 0; break; }
        if (!state) continue;
        if (find) {
            if (!strcmp(find, reference)) { result = 1; break; }
            continue;
        }
        if (validateFiles) {
            if (snprintf(path, sizeof path, "%s/%s", directory, reference) >= (int)sizeof path ||
                lstat(path, &properties) || !S_ISREG(properties.st_mode) || !properties.st_size ||
                (!cue && !psxDescriptor(directory, reference, NULL, 1))) {
                result = 0;
                break;
            }
        }
        result = 1;
    }
    fclose(file);
    return result;
}

static int psxHidden(const char *directory, const char *name) {
    if (psxBiosIndex(name) >= 0) return 1;
    const char *extension = psxExt(name);
    if (strcasecmp(extension, "bin") && strcasecmp(extension, "iso") &&
        strcasecmp(extension, "cue") && strcasecmp(extension, "pbp") && strcasecmp(extension, "chd")) return 0;
    DIR *dir = opendir(directory);
    if (!dir) return 0;
    struct dirent *entry;
    int found = 0;
    while ((entry = readdir(dir))) {
        if (entry->d_name[0] == '.' || !strcmp(entry->d_name, name)) continue;
        if (psxDescriptor(directory, entry->d_name, name, 0)) { found = 1; break; }
    }
    closedir(dir);
    return found;
}

static int psxPlayable(const char *name) {
    const char *extension = psxExt(name);
    return psxPlain(name) && psxBiosIndex(name) < 0 &&
        (!strcasecmp(extension, "cue") || !strcasecmp(extension, "bin") ||
         !strcasecmp(extension, "iso") || !strcasecmp(extension, "m3u") ||
         !strcasecmp(extension, "pbp") || !strcasecmp(extension, "exe") || !strcasecmp(extension, "chd"));
}

static int psxGroupGame(const char *directory, char name[256]) {
    struct stat s;
    if (lstat(directory, &s) || !S_ISDIR(s.st_mode)) return 0;
    DIR *dir = opendir(directory);
    if (!dir) return 0;
    int count = 0;
    struct dirent *entry;
    while ((entry = readdir(dir))) {
        char path[768];
        if (!psxPlayable(entry->d_name) || psxHidden(directory, entry->d_name) ||
            snprintf(path, sizeof path, "%s/%s", directory, entry->d_name) >= (int)sizeof path ||
            lstat(path, &s) || !S_ISREG(s.st_mode) || !s.st_size ||
            !psxDescriptor(directory, entry->d_name, NULL, 1)) continue;
        snprintf(name, 256, "%s", entry->d_name);
        ++count;
    }
    closedir(dir);
    return count == 1;
}
#endif

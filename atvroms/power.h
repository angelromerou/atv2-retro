#ifndef ATVROM_POWER_H
#define ATVROM_POWER_H

#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef ATVPOWER_PROGRAM
#define ATVPOWER_PROGRAM "/usr/bin/atvpower"
#endif
#define ATVPOWER_KEY_FILE "/var/root/.atvpower-key"
#define ATVPOWER_KEY_LENGTH 32

enum { POWER_ACCEPTED, POWER_DENIED, POWER_UNAVAILABLE };

static inline int powerKeyValid(const char *key) {
    return strlen(key) == ATVPOWER_KEY_LENGTH &&
           strspn(key, "0123456789abcdef") == ATVPOWER_KEY_LENGTH;
}

static inline int powerReadKey(char key[ATVPOWER_KEY_LENGTH + 2]) {
    struct stat status;
    int file = open(ATVPOWER_KEY_FILE, O_RDONLY | O_NOFOLLOW);
    if (file < 0) return 0;
    int private = !fstat(file, &status) && S_ISREG(status.st_mode) &&
                  status.st_uid == 0 && !(status.st_mode & 077);
    ssize_t length = private ? read(file, key, ATVPOWER_KEY_LENGTH + 2) : -1;
    close(file);
    if (length != ATVPOWER_KEY_LENGTH + 1 || key[ATVPOWER_KEY_LENGTH] != '\n') return 0;
    key[ATVPOWER_KEY_LENGTH] = '\0';
    return powerKeyValid(key);
}

static inline int powerActionValid(const char *action) {
    return !strcmp(action, "shutdown") || !strcmp(action, "reboot") ||
           !strcmp(action, "respring") || !strcmp(action, "standby");
}

#endif

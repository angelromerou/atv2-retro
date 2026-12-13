// Optional ATV2-only setuid helper. It accepts a fixed action and reads the key on stdin.
#include "power.h"
#include <fcntl.h>
#include <mach/mach.h>
#include <stdio.h>
#include <sys/stat.h>
#include <syslog.h>
#include <unistd.h>

// These IOKit entry points are exported by iPhoneOS 6.1.
mach_port_t IOPMFindPowerManagement(mach_port_t masterPort);
kern_return_t IOPMSleepSystem(mach_port_t connection);
kern_return_t IOServiceClose(mach_port_t connection);

static int authorize(void) {
    char expected[ATVPOWER_KEY_LENGTH + 2] = {0};
    char key[ATVPOWER_KEY_LENGTH + 2] = {0};
    if (!powerReadKey(expected)) return POWER_UNAVAILABLE;
    if (!fgets(key, sizeof key, stdin) || key[ATVPOWER_KEY_LENGTH] != '\n') return POWER_DENIED;
    unsigned difference = 0;
    for (unsigned i = 0; i < ATVPOWER_KEY_LENGTH; ++i) difference |= key[i] ^ expected[i];
    return difference ? POWER_DENIED : POWER_ACCEPTED;
}

int main(int argc, char **argv) {
    if (geteuid() != 0 || argc != 2) return POWER_UNAVAILABLE;
    const char *action = argv[1];
    int check = !strcmp(action, "--check");
    if (!check && !powerActionValid(action)) return POWER_DENIED;
    alarm(3);
    int authorization = authorize();
    alarm(0);
    if (authorization != POWER_ACCEPTED) return authorization;
    if (!check && setuid(0)) return POWER_UNAVAILABLE;
    int standby = !strcmp(action, "standby");
    if (check || standby) {
        mach_port_t power = IOPMFindPowerManagement(MACH_PORT_NULL);
        if (!power) return POWER_UNAVAILABLE;
        IOServiceClose(power);
        if (check) return POWER_ACCEPTED;
    }
    pid_t worker = fork();
    if (worker < 0) return POWER_UNAVAILABLE;
    if (worker != 0) return POWER_ACCEPTED;

    // Let atvromsd return 202 before the machine or the menu goes away.
    close(STDIN_FILENO);
    close(STDOUT_FILENO);
    close(STDERR_FILENO);
    sleep(1);
    if (standby) {
        mach_port_t power = IOPMFindPowerManagement(MACH_PORT_NULL);
        if (!power) _exit(1);
        kern_return_t result = IOPMSleepSystem(power);
        IOServiceClose(power);
        if (result != KERN_SUCCESS) syslog(LOG_ERR, "atvpower: standby failed (%d)", result);
        _exit(result == KERN_SUCCESS ? 0 : 1);
    }
    char *const env[] = {NULL};
    if (!strcmp(action, "respring")) {
        char *const args[] = {"killall", "-TERM", "AppleTV", NULL};
        execve("/usr/bin/killall", args, env);
    } else {
        char *path = !strcmp(action, "shutdown") ? "/sbin/halt" : "/sbin/reboot";
        char *const args[] = {path, NULL};
        execve(path, args, env);
    }
    syslog(LOG_ERR, "atvpower: could not execute %s", action);
    _exit(1);
}

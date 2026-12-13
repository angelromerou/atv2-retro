// Included by atvromsd after the HTTP response and query helpers.
#include <netinet/tcp.h>
#include <poll.h>
#include <stddef.h>
#include <stdbool.h>
#include <sys/file.h>
#include <sys/time.h>
#ifdef __APPLE__
#include <CommonCrypto/CommonDigest.h>
#include <mach/mach_time.h>
#else
#include <openssl/sha.h>
#include <time.h>
#endif

#define WEBPAD_SOCKET "/gamepad/ws"
#define WEBPAD_AXES 6
#define WEBPAD_INPUT_BYTES 19
enum { WEBPAD_NEUTRAL_MS = 400, WEBPAD_IDLE_MS = 8000, WEBPAD_RATE = 240 };

static uint64_t webpadMillis(void) {
#ifdef __APPLE__
    static mach_timebase_info_data_t scale;
    if (!scale.denom) mach_timebase_info(&scale);
    return mach_absolute_time() / scale.denom * scale.numer / 1000000;
#else
    struct timespec value;
    clock_gettime(CLOCK_MONOTONIC, &value);
    return (uint64_t)value.tv_sec * 1000 + value.tv_nsec / 1000000;
#endif
}

static bool webpadHeader(const char *request, const char *name, char *out, size_t capacity) {
    size_t length = strlen(name);
    bool found = false;
    for (const char *line = strstr(request, "\r\n"); line; ) {
        line += 2;
        const char *end = strstr(line, "\r\n");
        if (!end) end = line + strlen(line);
        if (end - line > (ptrdiff_t)length && line[length] == ':' && !strncasecmp(line, name, length)) {
            if (found) return false;
            line += length + 1;
            while (line < end && (*line == ' ' || *line == '\t')) ++line;
            const char *last = end;
            while (last > line && (last[-1] == ' ' || last[-1] == '\t')) --last;
            if (last == line || (size_t)(last - line) >= capacity) return false;
            memcpy(out, line, last - line);
            out[last - line] = '\0';
            found = true;
        }
        line = *end ? end : NULL;
    }
    return found;
}

static bool webpadUpgradeToken(char *value) {
    char *rest;
    for (char *token = strtok_r(value, ", \t", &rest); token; token = strtok_r(NULL, ", \t", &rest))
        if (!strcasecmp(token, "upgrade")) return true;
    return false;
}

static const char webpadBase64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static void webpadAcceptKey(const char *key, char output[29]) {
    char material[61];
    unsigned char digest[20];
    snprintf(material, sizeof material, "%s258EAFA5-E914-47DA-95CA-C5AB0DC85B11", key);
#ifdef __APPLE__
    CC_SHA1(material, 60, digest);
#else
    SHA1((const unsigned char *)material, 60, digest);
#endif
    for (unsigned i = 0, j = 0; i < sizeof digest; i += 3) {
        uint32_t bits = (uint32_t)digest[i] << 16;
        if (i + 1 < sizeof digest) bits |= (uint32_t)digest[i + 1] << 8;
        if (i + 2 < sizeof digest) bits |= digest[i + 2];
        output[j++] = webpadBase64[bits >> 18];
        output[j++] = webpadBase64[(bits >> 12) & 63];
        output[j++] = webpadBase64[(bits >> 6) & 63];
        output[j++] = i + 2 < sizeof digest ? webpadBase64[bits & 63] : '=';
    }
    output[28] = '\0';
}

static bool webpadHandshake(const char *request, char accept[29]) {
    char host[128], origin[136], expected[136], key[25], version[8], upgrade[24], connection[96];
    if (strncmp(request, "GET ", 4) || !strstr(request, " HTTP/1.1\r\n") ||
        !webpadHeader(request, "Host", host, sizeof host) ||
        !webpadHeader(request, "Origin", origin, sizeof origin) ||
        !webpadHeader(request, "Sec-WebSocket-Key", key, sizeof key) ||
        !webpadHeader(request, "Sec-WebSocket-Version", version, sizeof version) || strcmp(version, "13") ||
        !webpadHeader(request, "Upgrade", upgrade, sizeof upgrade) || strcasecmp(upgrade, "websocket") ||
        !webpadHeader(request, "Connection", connection, sizeof connection) || !webpadUpgradeToken(connection))
        return false;
    if (strspn(host, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-.:[ ]") != strlen(host) ||
        strchr(host, ' ')) return false;
    snprintf(expected, sizeof expected, "http://%s", host);
    if (strcasecmp(expected, origin) || strlen(key) != 24 ||
        strspn(key, webpadBase64) != 22 || strcmp(key + 22, "==") ||
        ((strchr(webpadBase64, key[21]) - webpadBase64) & 15)) return false;
    webpadAcceptKey(key, accept);
    return true;
}

static bool webpadOccupied(int player) {
    FILE *f = fopen(ATVPAD_STATUS_FILE, "r");
    if (!f) return false;
    char line[128];
    bool occupied = false;
    char address[24];
    while (fgets(line, sizeof line, f)) {
        if (!strncmp(line, player == 1 ? "player1 " : "player2 ", 8) &&
            sscanf(line + 8, "%23s", address) == 1 && strlen(address) == 17) {
            occupied = true;
            break;
        }
    }
    fclose(f);
    return occupied;
}

#ifndef WEBPAD_LOCK_DIR
#define WEBPAD_LOCK_DIR "/tmp"
#endif
static int webpadClaim(int player) {
    char name[128];
    snprintf(name, sizeof name, WEBPAD_LOCK_DIR "/atvwebpad-player%d.lock", player);
    int fd = open(name, O_CREAT | O_WRONLY | O_NOFOLLOW, 0600);
    if (fd < 0) return -1;
    if (!flock(fd, LOCK_EX | LOCK_NB)) return fd;
    close(fd);
    return -1;
}

static void webpadSlots(int fd) {
    unsigned available = 0;
    for (int player = 1; player <= 2; ++player) {
        if (webpadOccupied(player)) continue;
        int claim = webpadClaim(player);
        if (claim >= 0) { available |= 1u << (player - 1); close(claim); }
    }
    char json[32];
    snprintf(json, sizeof json, "{\"available\":%u}", available);
    replyJSON(fd, "200 OK", json);
}

typedef struct { uint32_t buttons; int16_t axes[WEBPAD_AXES]; } WebpadState;
typedef struct { pid_t pid; int flags; } WebpadTarget;

static void webpadApply(int socket_fd, int player, WebpadTarget target, const WebpadState *old, const WebpadState *next) {
    struct sockaddr_in address = { .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK),
                                   .sin_port = htons(target.pid ? ATVREMOTE_PORT : ATVREMOTE_INJECT_PORT) };
    uint32_t changed = old->buttons ^ next->buttons;
    for (unsigned button = 1; button <= ATVPAD_HOME; ++button) {
        if (!(changed & (1u << button))) continue;
        uint32_t event[3] = { ATVPAD_PAGE + player - 1, button, !!(next->buttons & (1u << button)) };
        if ((!target.pid || (button == ATVPAD_HOME && !(target.flags & ATVREMOTE_HANDLES_HOME))) &&
            !atvpad_remote_event(button, event)) continue;
        sendto(socket_fd, event, sizeof event, 0, (struct sockaddr *)&address, sizeof address);
    }
    if (target.pid && (target.flags & ATVREMOTE_WANTS_AXES)) for (unsigned i = 0; i < WEBPAD_AXES; ++i) {
        if (old->axes[i] == next->axes[i]) continue;
        uint32_t event[3] = { ATVPAD_PAGE + player - 1, ATVPAD_AXIS_LX + i, 32768 + next->axes[i] };
        sendto(socket_fd, event, sizeof event, 0, (struct sockaddr *)&address, sizeof address);
    }
}

static bool webpadSend(int fd, unsigned opcode, const void *payload, size_t length) {
    if (length > 125) return false;
    unsigned char frame[127] = {0x80 | opcode, length};
    if (length) memcpy(frame + 2, payload, length);
    return send(fd, frame, length + 2, 0) == (ssize_t)(length + 2);
}

static void webpadTarget(int udp, int player, WebpadTarget *target, WebpadState *sent, uint32_t *suppressed) {
    WebpadTarget current;
    current.pid = atvremote_active_app(&current.flags);
    if (current.pid == target->pid && current.flags == target->flags) return;
    if (!target->pid || current.pid == target->pid)
        webpadApply(udp, player, *target, sent, &(WebpadState){0});
    *suppressed |= sent->buttons;
    *sent = (WebpadState){0};
    *target = current;
}

static void webpadSession(int fd, int player, uint32_t key, int udp) {
    uint64_t now = webpadMillis(), last = now, rateSince = now, nextCheck = 0;
    unsigned count = 0;
    int closeCode = 1001;
    uint32_t sequence = 0, suppressed = 0, lastButtons = 0;
    bool seen = false;
    WebpadState sent = {0};
    WebpadTarget target = {0};
    unsigned char input[512];
    size_t used = 0;
    for (;;) {
        now = webpadMillis();
        if (now - last >= WEBPAD_IDLE_MS) break;
        if (now >= nextCheck) {
            webpadTarget(udp, player, &target, &sent, &suppressed);
            if (webpadOccupied(player)) { closeCode = 1008; break; }
            nextCheck = now + 100;
        }
        if (now - last >= WEBPAD_NEUTRAL_MS) {
            suppressed |= sent.buttons;
            webpadApply(udp, player, target, &sent, &(WebpadState){0});
            sent = (WebpadState){0};
        }
        struct pollfd readable = {fd, POLLIN, 0};
        int ready = poll(&readable, 1, 25);
        if (ready < 0 && errno == EINTR) continue;
        if (ready < 0) break;
        if (!ready) continue;
        ssize_t got = recv(fd, input + used, sizeof input - used, 0);
        if (got <= 0) break;
        used += got;
        size_t consumed = 0;
        while (used - consumed >= 2) {
            const unsigned char *frame = input + consumed;
            size_t length = frame[1] & 127;
            unsigned opcode = frame[0] & 15;
            closeCode = 1002;
            if ((frame[0] & 0xf0) != 0x80 || !(frame[1] & 128) || length > 125) goto finish;
            if (used - consumed < length + 6) break;
            unsigned char payload[125];
            for (size_t i = 0; i < length; ++i) payload[i] = frame[6 + i] ^ frame[2 + (i % 4)];
            consumed += length + 6;
            if (now - rateSince >= 1000) { rateSince = now; count = 0; }
            if (++count > WEBPAD_RATE) { closeCode = 1008; goto finish; }
            if (opcode == 8) { closeCode = length == 1 ? 1002 : 1000; goto finish; }
            if (opcode == 9) { if (!webpadSend(fd, 10, payload, length)) goto finish; continue; }
            if (opcode == 10) continue;
            if (opcode != 2 || length < 5 || le32(payload + 1) != key) goto finish;
            if (payload[0] == 2 && length == 9) {
                if (!webpadSend(fd, 2, payload, length)) goto finish;
                continue;
            }
            if (payload[0] != 1 || length != WEBPAD_INPUT_BYTES) goto finish;
            uint32_t nextSequence = le32(payload + 5);
            if (seen && (!((uint32_t)(nextSequence - sequence)) || nextSequence - sequence > UINT32_MAX / 2)) continue;
            seen = true;
            sequence = nextSequence;
            last = now;
            const uint32_t allowed = (1u << (ATVPAD_HOME + 1)) - 2;
            WebpadState next = { .buttons = le32(payload + 9) & allowed };
            if (next.buttons != lastButtons) {
                webpadTarget(udp, player, &target, &sent, &suppressed);
                lastButtons = next.buttons;
            }
            for (unsigned i = 0; i < 4; ++i) {
                int axis = (int8_t)payload[13 + i];
                next.axes[i] = (axis < -127 ? -127 : axis) * 258;
            }
            for (unsigned i = 0; i < 2; ++i) next.axes[4 + i] = payload[17 + i] * 128;
            // Existing applications only see digital directions. The PSX frontend consumes raw axes.
            if (!(target.flags & ATVREMOTE_WANTS_AXES)) {
                if (next.axes[0] < -14000) next.buttons |= 1u << ATVPAD_LEFT;
                if (next.axes[0] >  14000) next.buttons |= 1u << ATVPAD_RIGHT;
                if (next.axes[1] < -14000) next.buttons |= 1u << ATVPAD_UP;
                if (next.axes[1] >  14000) next.buttons |= 1u << ATVPAD_DOWN;
            }
            suppressed &= next.buttons;
            next.buttons &= ~suppressed;
            webpadApply(udp, player, target, &sent, &next);
            sent = next;
        }
        if (consumed) {
            used -= consumed;
            memmove(input, input + consumed, used);
        }
    }
finish:
    if (!target.pid || target.pid == atvremote_active_pid())
        webpadApply(udp, player, target, &sent, &(WebpadState){0});
    unsigned char code[2] = {closeCode >> 8, closeCode & 255};
    webpadSend(fd, 8, code, sizeof code);
}

static void webpadServe(int fd, const char *request, const char *query) {
    char selectPlayer[8], accept[29];
    if (!webpadHandshake(request, accept))
        return replyJSON(fd, "403 Forbidden", "{\"error\":\"WebSocket origin or handshake rejected\"}");
    if (!param(query, "player", selectPlayer, sizeof selectPlayer) ||
        (strcmp(selectPlayer, "1") && strcmp(selectPlayer, "2")))
        return replyError(fd, "Choose player 1 or 2");
    int player = selectPlayer[0] - '0';
    int claim = !webpadOccupied(player) ? webpadClaim(player) : -1;
    if (claim < 0) return replyJSON(fd, "409 Conflict", "{\"error\":\"Player is in use\"}");
    int udp = socket(AF_INET, SOCK_DGRAM, 0);
    if (udp < 0 || fcntl(udp, F_SETFL, O_NONBLOCK) < 0) {
        if (udp >= 0) close(udp);
        close(claim);
        return replyJSON(fd, "503 Service Unavailable", "{\"error\":\"Input unavailable\"}");
    }
    struct timeval limit = { .tv_usec = 200000 };
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &limit, sizeof limit);
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
    char response[180];
    int len = snprintf(response, sizeof response, "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: %s\r\n\r\n", accept);
    uint32_t key = arc4random();
    char hello[90];
    int helloLen = snprintf(hello, sizeof hello, "{\"version\":1,\"player\":%d,\"token\":%u}", player, key);
    if (send(fd, response, len, 0) == len && webpadSend(fd, 1, hello, helloLen))
        webpadSession(fd, player, key, udp);
    close(udp);
    close(claim);
}

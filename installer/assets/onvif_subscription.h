/* Subscription identity is independent of its reusable shared-memory slot.
 * A fresh 128-bit token also invalidates URLs across service/camera restarts.
 * This is not authentication; every request still requires WS-Security. */
#ifndef EUFY_ONVIF_SUBSCRIPTION_H
#define EUFY_ONVIF_SUBSCRIPTION_H
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <string.h>
#include <unistd.h>

static inline int eufy_subscription_parse(const char *value, size_t size,
                                         int *id, char token[33]) {
    if (!value || size < 34 || size > 38 || value[0] < '1' || value[0] > '9') return -1;
    size_t n = 0;
    unsigned number = 0;
    while (n < size && value[n] >= '0' && value[n] <= '9') {
        number = number * 10 + (unsigned)(value[n++] - '0');
        if (number > 65535) return -1;
    }
    if (n >= size || value[n++] != '-' || size - n != 32) return -1;
    for (size_t i = n; i < size; i++)
        if (!((value[i] >= '0' && value[i] <= '9') ||
              (value[i] >= 'a' && value[i] <= 'f'))) return -1;
    memcpy(token, value + n, 32); token[32] = 0; *id = (int)number;
    return 0;
}

static inline int eufy_subscription_token(char token[33]) {
    unsigned char bytes[16];
    int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    size_t done = 0;
    while (done < sizeof(bytes)) {
        ssize_t n = read(fd, bytes + done, sizeof(bytes) - done);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { close(fd); return -1; }
        done += (size_t)n;
    }
    close(fd);
    const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < sizeof(bytes); i++) {
        token[2*i] = hex[bytes[i] >> 4]; token[2*i+1] = hex[bytes[i] & 15];
    }
    token[32] = 0;
    return 0;
}
#endif

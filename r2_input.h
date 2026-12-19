#ifndef R2_INPUT_H
#define R2_INPUT_H

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stddef.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>

typedef enum {
    R2_INPUT_LINE_IO_ERROR = -3,
    R2_INPUT_LINE_EMBEDDED_NUL = -2,
    R2_INPUT_LINE_TOO_LONG = -1,
    R2_INPUT_LINE_EOF = 0,
    R2_INPUT_LINE_OK = 1
} R2InputLineStatus;

/* Leave room for the message role and framing in the 32 MiB live buffer. */
#define R2_MAX_TURN_INPUT_BYTES (32U * 1024U * 1024U - 64U)

/* Check UTF-8 scalar values without changing the caller's bytes or locale. */
static inline int r2_input_is_utf8(const char *text)
{
    const unsigned char *next = (const unsigned char *)text;
    while (*next) {
        unsigned char lead = *next++;
        if (lead < 0x80) continue;
        if (lead < 0xC2 || lead > 0xF4) return 0;

        size_t following = lead < 0xE0 ? 1 : lead < 0xF0 ? 2 : 3;
        unsigned char low = lead == 0xE0 ? 0xA0 : lead == 0xF0 ? 0x90 : 0x80;
        unsigned char high = lead == 0xED ? 0x9F : lead == 0xF4 ? 0x8F : 0xBF;
        if (*next < low || *next > high) return 0;
        ++next;
        for (size_t i = 1; i < following; ++i, ++next)
            if (*next < 0x80 || *next > 0xBF) return 0;
    }
    return 1;
}

/* Grow on demand while retaining a hard storage bound. Drain an overlong
 * line without dispatching a prefix. LF and CRLF are terminal framing. */
static inline R2InputLineStatus
r2_read_complete_line_internal(FILE *stream, char **buffer, size_t *capacity,
                               size_t max_bytes, size_t *out_length,
                               int fd, int (*cancelled)(void))
{
    if (!stream || !buffer || !capacity || !out_length ||
        (!*buffer && *capacity) || max_bytes > SIZE_MAX - 2) {
        errno = EINVAL;
        return R2_INPUT_LINE_IO_ERROR;
    }
    const size_t maximum_storage = max_bytes + 2;
    size_t used = 0;
    int too_long = 0;
    int embedded_nul = 0;
    int ch;
    for (;;) {
        if (cancelled && cancelled()) {
            errno = ECANCELED;
            return R2_INPUT_LINE_IO_ERROR;
        }
        ch = fgetc(stream);
        if (ch == EOF && ferror(stream) && cancelled &&
            (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
            clearerr(stream);
            struct pollfd waiting = {.fd = fd, .events = POLLIN};
            if (poll(&waiting, 1, 100) < 0 && errno != EINTR)
                return R2_INPUT_LINE_IO_ERROR;
            continue;
        }
        if (ch == EOF || ch == '\n') break;
        if (ch == '\0') embedded_nul = 1;
        if (used == maximum_storage - 1) {
            too_long = 1;
            continue;
        }
        if (used + 2 > *capacity) {
            size_t next = *capacity ? *capacity : 256;
            if (next <= used + 1)
                next = next <= maximum_storage / 2 ? next * 2 : maximum_storage;
            if (next > maximum_storage) next = maximum_storage;
            char *grown = realloc(*buffer, next);
            if (!grown) return R2_INPUT_LINE_IO_ERROR;
            *buffer = grown;
            *capacity = next;
        }
        (*buffer)[used++] = (char)ch;
    }
    if (ch == EOF && ferror(stream)) return R2_INPUT_LINE_IO_ERROR;
    if (ch == EOF && used == 0) return R2_INPUT_LINE_EOF;
    if (ch == '\n' && used && (*buffer)[used - 1] == '\r') --used;
    if (too_long || used > max_bytes) {
        *out_length = max_bytes;
        return R2_INPUT_LINE_TOO_LONG;
    }
    if (!*capacity) {
        *buffer = malloc(1);
        if (!*buffer) return R2_INPUT_LINE_IO_ERROR;
        *capacity = 1;
    }
    (*buffer)[used] = '\0';
    *out_length = used;
    return embedded_nul ? R2_INPUT_LINE_EMBEDDED_NUL : R2_INPUT_LINE_OK;
}

static inline R2InputLineStatus
r2_read_complete_line(FILE *stream, char **buffer, size_t *capacity,
                      size_t max_bytes, size_t *out_length)
{
    return r2_read_complete_line_internal(stream, buffer, capacity, max_bytes,
                                          out_length, -1, NULL);
}

/* The descriptor's prior flags are restored before any command dispatch. */
static inline R2InputLineStatus
r2_read_terminal_line(FILE *stream, int fd, char **buffer, size_t *capacity,
                      size_t max_bytes, size_t *out_length, int (*cancelled)(void))
{
    if (!cancelled) {
        errno = EINVAL;
        return R2_INPUT_LINE_IO_ERROR;
    }
    /* Retry interrupted descriptor operations here, not by starting a new
     * line in the caller. A restoration failure after reading bytes must
     * never cause the completed line to be silently abandoned and retried. */
    int flags, rc;
    do { flags = fcntl(fd, F_GETFL); } while (flags < 0 && errno == EINTR);
    if (flags < 0) return R2_INPUT_LINE_IO_ERROR;
    do { rc = fcntl(fd, F_SETFL, flags | O_NONBLOCK); }
    while (rc < 0 && errno == EINTR);
    if (rc < 0) return R2_INPUT_LINE_IO_ERROR;
    R2InputLineStatus status = r2_read_complete_line_internal(
        stream, buffer, capacity, max_bytes, out_length, fd, cancelled);
    int saved = errno;
    do { rc = fcntl(fd, F_SETFL, flags); } while (rc < 0 && errno == EINTR);
    if (rc < 0) return R2_INPUT_LINE_IO_ERROR;
    errno = saved;
    return status;
}

#endif

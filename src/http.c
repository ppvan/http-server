#include "http.h"
#include <errno.h> // IWYU pragma: keep
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool is_digit(char c) { return c >= '0' && c <= '9'; }

bool is_alpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

// http token char: https://www.rfc-editor.org/info/rfc9110#section-5.6.2
bool is_token(char c) {
    return c == '!' || c == '#' || c == '$' || c == '%' || c == '&' || c == '\'' || c == '*' || c == '+' || c == '-' ||
           c == '.' || c == '^' || c == '_' || c == '`' || c == '|' || c == '~' || is_digit(c) || is_alpha(c);
}

// is optional space: https://www.rfc-editor.org/info/rfc9110#section-5.6.3
static bool is_ows(char c) { return c == ' ' || c == '\t'; }

// http vchar, but I reduce to just ASCII since I don't know UTF-8
// https://www.rfc-editor.org/info/rfc9110/#section-5.5
static bool is_field_value_char(char c) { return c == ' ' || c == '\t' || (c >= 0x21 && c <= 0x7E); }

static bool consume_char(struct scanner *s, const char c) {
    if (1 > (s->end - s->cur) || *s->cur != c)
        return false;
    s->cur++;
    return true;
}

static bool consume_crlf(struct scanner *s) {
    if (2 > s->end - s->cur || s->cur[0] != '\r' || s->cur[1] != '\n')
        return false;
    s->cur += 2;
    return true;
}

bool consume_str(struct scanner *s, const char *x, size_t len) {
    if (len == 0)
        return false;

    if ((long)len > (s->end - s->cur))
        return false;

    for (size_t i = 0; i < len; i++)
        if (*(s->cur + i) != x[i])
            return false;

    s->cur += len;
    return true;
}

bool parse_method(struct scanner *s, struct slice *method) {
    char *offset = s->cur;

    if (s->cur == s->end || !is_token(*(s->cur))) {
        return false;
    }
    s->cur++;

    while (s->cur < s->end && is_token(*s->cur)) {
        s->cur++;
    }

    method->p = offset;
    method->n = (size_t)(s->cur - offset);

    bool ok = consume_char(s, SP);
    if (!ok) {
        s->cur = offset;
        return false;
    }

    return true;
}

bool parse_target(struct scanner *s, struct slice *target) {
    char *off = s->cur;

    while (s->cur < s->end && *s->cur != ' ')
        s->cur++;

    target->p = off;
    target->n = (size_t)(s->cur - off);

    if (s->cur == s->end) {
        return false;
    }

    s->cur++;

    return true;
}

bool parse_version(struct scanner *s, int *minor) {
    if (consume_str(s, "HTTP/1.0\r\n", 11)) {
        *minor = 0;
        return true;
    }

    if (consume_str(s, "HTTP/1.1\r\n", 11)) {
        *minor = 1;
        return true;
    }

    return false;
}

bool parse_header(struct scanner *s, struct http_header *h) {

    char *name_off = s->cur;
    // header-name must be token
    if (s->cur == s->end || !is_token(*(s->cur))) {
        return false;
    }
    s->cur++;
    while (s->cur < s->end && is_token(*s->cur)) {
        s->cur++;
    }

    h->name.p = name_off;
    h->name.n = (size_t)(s->cur - name_off);

    // the middle colon
    if (!consume_char(s, ':')) {
        s->cur = name_off;
        return false;
    }

    // space before values
    while (s->cur < s->end && is_ows(*s->cur)) {
        s->cur++;
    }

    char *value_off = s->cur;
    if (s->cur == s->end || !is_field_value_char(*(s->cur))) {
        s->cur = name_off;
        return false;
    }
    while (s->cur < s->end && is_field_value_char(*s->cur)) {
        s->cur++;
    }

    // trim trailing space
    while (s->cur < s->end && is_ows(*s->cur)) {
        s->cur--;
    }

    h->value.p = value_off;
    h->value.n = (size_t)(s->cur - value_off);

    // consume trailing space
    while (s->cur < s->end && is_ows(*s->cur)) {
        s->cur++;
    }

    // the final /r/n
    if (!consume_crlf(s)) {
        s->cur = name_off;
        return false;
    }

    return true;
}

bool parse_header_list(struct scanner *s, struct http_request *r) {
    size_t num_headers = 0;
    while (!consume_crlf(s)) {
        if (num_headers == MAX_HEADERS)
            return false;

        if (!parse_header(s, &r->headers[num_headers])) {
            return false;
        }

        num_headers++;
    }

    r->nheaders = num_headers;

    return true;
}


enum http_status http_request_line_parse(struct scanner *s, struct http_request *r) {
    if (!parse_method(s, &r->method)) {
        return HTTP_INCOMPLETE;
    }

    if (!parse_target(s, &r->target)) {
        return HTTP_INCOMPLETE;
    }

    if (!parse_version(s, &r->minor)) {
        return HTTP_INCOMPLETE;
    }

    return HTTP_OK;
}

enum http_status http_parse(char *buf, size_t len, struct http_request *r) {
    memset(r, 0, sizeof *r);
    struct scanner s = {
        .cur = buf,
        .end = buf + len,
    };

    bool res = parse_header_list(&s, r);
    if (!res)
        return HTTP_BAD;

    r->head_len = (size_t)(s.cur - buf);

    return HTTP_OK;
}

/* Layout of res->buffer:
 *
 *   [ strings ... ->            free            <- head | body ]
 *     0       buffer_len                       body_start    end
 *
 * Strings grow from the front, the body sits at the very end, and build()
 * writes the head into the free space directly before the body. */

static size_t free_space(const struct http_response *res) {
    return sizeof res->buffer - res->buffer_len - res->body_len;
}

/* Header names: visible ASCII, no ':'. */
static bool valid_name(const char *s, size_t n) {
    if (n == 0)
        return false;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c <= 0x20 || c >= 0x7f || c == ':')
            return false;
    }
    return true;
}

/* Values and reasons: no CR, LF or other control chars (tab is fine).
 * This is what prevents header injection / response splitting. */
static bool valid_value(const char *s, size_t n) {
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if ((c < 0x20 && c != '\t') || c == 0x7f)
            return false;
    }
    return true;
}

/* Copies s[0..n) into the arena as a NUL-terminated string. The caller has
 * already checked free_space(). */
static char *arena_put(struct http_response *res, const char *s, size_t n) {
    char *dst = res->buffer + res->buffer_len;
    memcpy(dst, s, n);
    dst[n] = '\0';
    res->buffer_len += n + 1;
    return dst;
}

static char *put(char *dst, const void *src, size_t n) {
    memcpy(dst, src, n);
    return dst + n;
}

struct http_response *http_response_new(void) {
    /* ~512 KiB: heap only. calloc of this size is mmap-backed, so the
     * zeroing is lazy and cheap. */
    return calloc(1, sizeof(struct http_response));
}

void http_response_free(struct http_response *res) { free(res); }

const char *http_code_reason(enum http_code code) {
    switch (code) {
#define X(num, name, reason)                                                                                           \
    case HTTP_##num##_##name:                                                                                          \
        return reason;
        HTTP_STATUS_LIST(X)
#undef X
    }
    return nullptr;
}

int http_response_status(struct http_response *res, enum http_code code) {
    const char *reason = http_code_reason(code);
    if (reason == NULL)
        return -EINVAL;

    res->status_code = code;
    res->reason = reason;
    return 0;
}

int http_response_header(struct http_response *res, const char *name, const char *value) {
    size_t nlen = strlen(name);
    size_t vlen = strlen(value);

    if (!valid_name(name, nlen) || !valid_value(value, vlen))
        return -EINVAL;

    /* Framing belongs to the builder. */
    if (strcasecmp(name, "Content-Length") == 0 || strcasecmp(name, "Transfer-Encoding") == 0)
        return -EINVAL;

    if (res->nheaders >= ARRAY_LEN(res->headers))
        return -ENOBUFS;
    if (nlen + vlen + 2 > free_space(res))
        return -ENOBUFS;

    const char *n = arena_put(res, name, nlen);
    const char *v = arena_put(res, value, vlen);

    res->headers[res->nheaders++] = (struct http_header){
        .name = {.p = n, .n = nlen},
        .value = {.p = v, .n = vlen},
    };
    return 0;
}

int http_response_body(struct http_response *res, const void *data, size_t len) {
    if (len > 0 && data == nullptr)
        return -EINVAL;

    /* A previous body is being replaced, so only strings count here. */
    if (len > sizeof res->buffer - res->buffer_len)
        return -ENOBUFS;

    char *dst = res->buffer + sizeof res->buffer - len;
    memmove(dst, data, len); /* memmove: data may point into the old body */

    res->body = dst;
    res->body_len = len;
    return 0;
}

int http_response_build(struct http_response *res, const char **out, size_t *out_len) {
    if (res->status_code == 0) {
        int rc = http_response_status(res, HTTP_200_OK);
        if (rc < 0)
            return rc;
    }

    char cl[24];
    int cl_digits = snprintf(cl, sizeof cl, "%zu", res->body_len);

    /* "HTTP/1.1 " + 3-digit code + " " + reason + CRLF */
    size_t reason_len = strlen(res->reason);
    size_t head_len = 9 + 3 + 1 + reason_len + 2;

    for (size_t i = 0; i < res->nheaders; i++)
        head_len += res->headers[i].name.n + 2 + res->headers[i].value.n + 2;

    head_len += (sizeof "Content-Length: " - 1) + (size_t)cl_digits + 2; /* Content-Length */
    head_len += 2;                                                       /* blank line */

    char *body_start = res->buffer + sizeof res->buffer - res->body_len;
    if (head_len > (size_t)(body_start - res->buffer) - res->buffer_len)
        return -ENOBUFS;

    char *start = body_start - head_len;
    char *d = start;

    d = put(d, "HTTP/1.1 ", 9);
    *d++ = (char)('0' + res->status_code / 100);
    *d++ = (char)('0' + res->status_code / 10 % 10);
    *d++ = (char)('0' + res->status_code % 10);
    *d++ = ' ';
    d = put(d, res->reason, reason_len);
    d = put(d, "\r\n", 2);

    for (size_t i = 0; i < res->nheaders; i++) {
        const struct http_header *h = &res->headers[i];
        d = put(d, h->name.p, h->name.n);
        d = put(d, ": ", 2);
        d = put(d, h->value.p, h->value.n);
        d = put(d, "\r\n", 2);
    }

    d = put(d, "Content-Length: ", sizeof "Content-Length: " - 1);
    d = put(d, cl, (size_t)cl_digits);
    d = put(d, "\r\n\r\n", 4);

    *out = start;
    *out_len = head_len + res->body_len;
    return 0;
}

bool http_name_is(struct slice s, const char *lit) {
    size_t n = strlen(lit);
    return s.n == n && strncasecmp(s.p, lit, n) == 0;
}

bool http_has_token(struct slice v, const char *tok) {
    size_t tl = strlen(tok);
    const char *p = v.p, *end = v.p + v.n;

    while (p < end) {
        while (p < end && (*p == ' ' || *p == '\t' || *p == ','))
            p++;
        const char *q = p;
        while (q < end && *q != ',' && *q != ' ' && *q != '\t')
            q++;
        if ((size_t)(q - p) == tl && strncasecmp(p, tok, tl) == 0)
            return true;
        p = q;
    }
    return false;
}

bool http_wants_keep_alive(const struct http_request *r) {
    bool keep = r->minor >= 1;

    for (size_t i = 0; i < r->nheaders; i++) {
        const struct http_header *h = &r->headers[i];

        /* Request bodies are never read, so leftover body bytes would be
         * parsed as the next request. Close instead. */
        if (http_name_is(h->name, "Transfer-Encoding"))
            return false;
        if (http_name_is(h->name, "Content-Length") && !(h->value.n == 1 && h->value.p[0] == '0'))
            return false;

        if (http_name_is(h->name, "Connection")) {
            if (http_has_token(h->value, "close"))
                return false;
            if (http_has_token(h->value, "keep-alive"))
                keep = true;
        }
    }
    return keep;
}

struct slice http_target_normalize(struct slice t) {
    const char *q = memchr(t.p, '?', t.n);
    if (q != NULL)
        t.n = (size_t)(q - t.p);

    if (t.n == 1 && t.p[0] == '/')
        return (struct slice){"/index.html", 11};
    return t;
}

bool http_target_is_safe(struct slice t) {
    if (t.n == 0 || t.p[0] != '/' || memchr(t.p, '\0', t.n) != NULL)
        return false;

    for (size_t i = 0; i < t.n;) {
        size_t j = i + 1; /* skip the '/' */
        while (j < t.n && t.p[j] != '/')
            j++;
        if (j - (i + 1) == 2 && t.p[i + 1] == '.' && t.p[i + 2] == '.')
            return false;
        i = j;
    }
    return true;
}

static const struct {
    const char *ext, *type;
} mime_types[] = {
    {".html", "text/html; charset=utf-8"},
    {".css", "text/css; charset=utf-8"},
    {".js", "text/javascript; charset=utf-8"},
    {".json", "application/json"},
    {".txt", "text/plain; charset=utf-8"},
    {".svg", "image/svg+xml"},
    {".png", "image/png"},
    {".jpg", "image/jpeg"},
    {".jpeg", "image/jpeg"},
    {".gif", "image/gif"},
    {".ico", "image/x-icon"},
    {".wasm", "application/wasm"},
    {".pdf", "application/pdf"},
};

const char *http_mime_for(const char *path) {
    const char *dot = strrchr(path, '.');
    if (dot != NULL) {
        for (size_t i = 0; i < ARRAY_LEN(mime_types); i++)
            if (strcasecmp(dot, mime_types[i].ext) == 0)
                return mime_types[i].type;
    }
    return "application/octet-stream";
}

int http_file_head(char *buf, size_t cap, const char *content_type, off_t size, bool keep) {
    int n = snprintf(buf, cap,
                     "HTTP/1.1 200 OK\r\n"
                     "Content-Type: %s\r\n"
                     "Content-Length: %lld\r\n"
                     "Connection: %s\r\n\r\n",
                     content_type, (long long)size, keep ? "keep-alive" : "close");
    return (n < 0 || (size_t)n >= cap) ? -1 : n;
}
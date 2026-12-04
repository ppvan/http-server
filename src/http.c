#include "http.h"
#include <errno.h> // IWYU pragma: keep
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool is_digit(char c) { return c >= '0' && c <= '9'; }

static bool is_alpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

// http token char: https://www.rfc-editor.org/info/rfc9110#section-5.6.2
static bool is_token(char c) {
    return c == '!' || c == '#' || c == '$' || c == '%' || c == '&' || c == '\'' || c == '*' || c == '+' || c == '-' ||
           c == '.' || c == '^' || c == '_' || c == '`' || c == '|' || c == '~' || is_digit(c) || is_alpha(c);
}

// is optional space: https://www.rfc-editor.org/info/rfc9110#section-5.6.3
static bool is_ows(char c) { return c == ' ' || c == '\t'; }

// http vchar, but I reduce to just ASCII since I don't know UTF-8
// https://www.rfc-editor.org/info/rfc9110/#section-5.5
static bool is_vchar(char c) { return c >= 0x21 && c <= 0x7E; }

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

static bool consume_str(struct scanner *s, const char *x, size_t len) {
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
    const char *offset = s->cur;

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
        return false;
    }

    return true;
}

bool parse_target(struct scanner *s, struct slice *target) {
    const char *off = s->cur;

    while (s->cur < s->end && is_vchar(*s->cur))
        s->cur++;

    target->p = off;
    target->n = (size_t)(s->cur - off);

    return target->n > 0 && consume_char(s, SP);
}

bool parse_version(struct scanner *s, int *minor) {
    if (consume_str(s, "HTTP/1.0", 8)) {
        *minor = 0;
        return true;
    }

    if (consume_str(s, "HTTP/1.1", 8)) {
        *minor = 1;
        return true;
    }

    return false;
}

bool parse_header(struct scanner *s, struct http_header *h) {

    const char *name_off = s->cur;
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
        return false;
    }

    // space before values
    while (s->cur < s->end && is_ows(*s->cur)) {
        s->cur++;
    }

    const char *value_off = s->cur;
    while (s->cur < s->end && (is_vchar(*s->cur) || is_ows(*s->cur))) {
        s->cur++;
    }

    // trim trailing space
    while (s->cur > value_off && is_ows(*(s->cur - 1))) {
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

static enum parser_result bad(struct http_request *r, enum http_code status) {
    r->status = status;
    r->keep_alive = false;
    return HTTP_BAD;
}

static bool slice_ieq(struct slice s, const char *lit) {
    return s.n == strlen(lit) && strncasecmp(s.p, lit, s.n) == 0;
}

static struct slice slice_trim(struct slice s) {
    while (s.n > 0 && is_ows(s.p[0])) {
        s.p++;
        s.n--;
    }
    while (s.n > 0 && is_ows(s.p[s.n - 1]))
        s.n--;
    return s;
}

    static bool parse_content_length(struct slice s, size_t *out) {
    size_t v = 0;
    for (size_t i = 0; i < s.n; i++) {
        if (s.p[i] < '0' || s.p[i] > '9')
            return false;
        v = v * 10 + (size_t)(s.p[i] - '0');
        if (v > MAX_BODY_SIZE)
            v = MAX_BODY_SIZE + 1;
    }
    *out = v;
    return s.n > 0;
}

static void scan_connection(struct slice v, bool *close, bool *keep) {
    while (v.n > 0) {
        const char *comma = memchr(v.p, ',', v.n);
        size_t n = comma ? (size_t)(comma - v.p) : v.n;
        struct slice tok = slice_trim((struct slice){v.p, n});

        if (slice_ieq(tok, "close"))
            *close = true;
        else if (slice_ieq(tok, "keep-alive"))
            *keep = true;

        size_t step = comma ? n + 1 : n;
        v.p += step;
        v.n -= step;
    }
}

static enum parser_result check_headers(struct http_request *r, size_t *body_len) {
    size_t hosts = 0, lengths = 0;
    bool has_te = false, close = false, keep = false;
    *body_len = 0;

    for (size_t i = 0; i < r->nheaders; i++) {
        struct http_header *h = &r->headers[i];
        h->value = slice_trim(h->value);

        if (slice_ieq(h->name, "host")) {
            hosts++;
        } else if (slice_ieq(h->name, "content-length")) {
            if (++lengths > 1 || !parse_content_length(h->value, body_len))
                return bad(r, HTTP_400_BAD_REQUEST);
        } else if (slice_ieq(h->name, "transfer-encoding")) {
            has_te = true;
        } else if (slice_ieq(h->name, "connection")) {
            scan_connection(h->value, &close, &keep);
        }
    }

    if (hosts > 1 || (r->minor == 1 && hosts == 0))
        return bad(r, HTTP_400_BAD_REQUEST);
    if (has_te)
        return bad(r, HTTP_501_NOT_IMPLEMENTED);
    if (*body_len > MAX_BODY_SIZE)
        return bad(r, HTTP_413_CONTENT_TOO_LARGE);

    r->keep_alive = !close && (r->minor == 1 || keep);
    return HTTP_OK;
}

static enum parser_result find_head_end(const char *buf, size_t len, size_t *head_len, struct http_request *r) {
    size_t window = len < MAX_HEADER_SIZE ? len : MAX_HEADER_SIZE;
    const char *blank = memmem(buf, window, "\r\n\r\n", 4);

    if (blank == nullptr)
        return len >= MAX_HEADER_SIZE ? bad(r, HTTP_431_HEADER_FIELDS_TOO_LARGE) : HTTP_INCOMPLETE;

    *head_len = (size_t)(blank - buf) + 4;
    return HTTP_OK;
}

enum parser_result http_parse(const char *buf, size_t len, struct http_request *r) {
    memset(r, 0, sizeof *r);

    size_t head_len;
    enum parser_result res = find_head_end(buf, len, &head_len, r);
    if (res != HTTP_OK)
        return res;

    struct scanner s = {.cur = buf, .end = buf + head_len};
    if (!parse_method(&s, &r->method) || !parse_target(&s, &r->target) ||
        !parse_version(&s, &r->minor) || !consume_crlf(&s) ||
        !parse_header_list(&s, r))
        return bad(r, HTTP_400_BAD_REQUEST);

    r->head_len = head_len;

    size_t body_len;
    if (check_headers(r, &body_len) != HTTP_OK)
        return HTTP_BAD;

    if (len - head_len < body_len)
        return HTTP_INCOMPLETE;

    r->body = (struct slice){buf + head_len, body_len};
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
#include "http.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

static int tests_passed = 0;

/* ANSI terminal colors */
#define GREEN "\033[32m"
#define RED "\033[31m"
#define BOLD "\033[1m"
#define RESET "\033[0m"

#define RUN_TEST(fn)                                                                                                   \
    do {                                                                                                               \
        printf("  %-36s", #fn);                                                                                        \
        fflush(stdout);                                                                                                \
        fn();                                                                                                          \
        printf(GREEN "PASS" RESET "\n");                                                                               \
        tests_passed++;                                                                                                \
    } while (0)

static void test_parse_method(void) {
    struct slice method;

    // Valid methods
    {
        char *buf = "GET ";
        struct scanner s = {.cur = buf, .end = buf + 4};

        assert(parse_method(&s, &method));
        assert(method.n == 3);
        assert(memcmp(method.p, "GET", 3) == 0);
        assert(s.cur == buf + 4);
    }

    {
        char *buf = "POST ";
        struct scanner s = {.cur = buf, .end = buf + 5};

        assert(parse_method(&s, &method));
        assert(method.n == 4);
        assert(memcmp(method.p, "POST", 4) == 0);
    }

    {
        char *buf = "CUSTOM_METHOD ";
        struct scanner s = {.cur = buf, .end = buf + 14};

        assert(parse_method(&s, &method));
        assert(method.n == 13);
    }

    // Empty input
    {
        char *buf = "";
        struct scanner s = {.cur = buf, .end = buf};

        assert(!parse_method(&s, &method));
    }

    // Invalid first character
    {
        char *buf = "@GET ";
        struct scanner s = {.cur = buf, .end = buf + 5};

        assert(!parse_method(&s, &method));
    }

    // Invalid character inside method
    {
        char *buf = "GE@T ";
        struct scanner s = {.cur = buf, .end = buf + 5};

        assert(!parse_method(&s, &method));
    }

    // Missing trailing SP
    {
        char *buf = "GET";
        struct scanner s = {.cur = buf, .end = buf + 3};

        assert(!parse_method(&s, &method));
    }

    // Method followed by a non-SP delimiter
    {
        char *buf = "GET\t";
        struct scanner s = {.cur = buf, .end = buf + 4};

        assert(!parse_method(&s, &method));
    }

    // Only the available scanner range should be parsed
    {
        char *buf = "GET EXTRA";
        struct scanner s = {.cur = buf, .end = buf + 3};

        assert(!parse_method(&s, &method));
    }
}

#include <assert.h>
#include <string.h>

static struct scanner scanner_from(const char *buf) {
    return (struct scanner){
        .cur = buf,
        .end = buf + strlen(buf),
    };
}

static void assert_slice(struct slice s, const char *expected) {
    assert(s.n == strlen(expected));
    assert(memcmp(s.p, expected, s.n) == 0);
}

static void test_parse_version(void) {
    int minor;

    // Valid versions
    {
        struct scanner s = scanner_from("HTTP/1.0");
        assert(parse_version(&s, &minor));
        assert(minor == 0);
    }
    {
        struct scanner s = scanner_from("HTTP/1.1");
        assert(parse_version(&s, &minor));
        assert(minor == 1);
    }

    // Invalid versions
    {
        struct scanner s = scanner_from("");
        assert(!parse_version(&s, &minor));
    }
    {
        struct scanner s = scanner_from("HTTP/2.0");
        assert(!parse_version(&s, &minor));
    }
    {
        struct scanner s = scanner_from("HTTP/1.2");
        assert(!parse_version(&s, &minor));
    }
    {
        struct scanner s = scanner_from("http/1.1");
        assert(!parse_version(&s, &minor));
    }
    {
        struct scanner s = scanner_from("HTTP/1.");
        assert(!parse_version(&s, &minor));
    }
    {
        struct scanner s = scanner_from("HTTP/x.1");
        assert(!parse_version(&s, &minor));
    }
    {
        struct scanner s = scanner_from("HTTPS/1.1");
        assert(!parse_version(&s, &minor));
    }
}

static void test_parse_target(void) {
    struct slice target;

    // Valid request targets
    {
        struct scanner s = scanner_from("/index.html ");
        assert(parse_target(&s, &target));
        assert_slice(target, "/index.html");
    }
    {
        struct scanner s = scanner_from("/path/to/resource?foo=bar ");
        assert(parse_target(&s, &target));
        assert_slice(target, "/path/to/resource?foo=bar");
    }
    {
        struct scanner s = scanner_from("http://example.com/path ");
        assert(parse_target(&s, &target));
        assert_slice(target, "http://example.com/path");
    }
    {
        struct scanner s = scanner_from("* ");
        assert(parse_target(&s, &target));
        assert_slice(target, "*");
    }
    {
        struct scanner s = scanner_from("example.com:443 ");
        assert(parse_target(&s, &target));
        assert_slice(target, "example.com:443");
    }

    // Invalid / incomplete targets
    {
        struct scanner s = scanner_from("");
        assert(!parse_target(&s, &target));
    }
    {
        struct scanner s = scanner_from(" ");
        assert(!parse_target(&s, &target));
    }
    {
        struct scanner s = scanner_from("/path");
        assert(!parse_target(&s, &target));
    }
}

static void test_parse_header(void) {
    struct http_header h;

    // Valid headers
    {
        struct scanner s = scanner_from("Host: example.com\r\n");
        assert(parse_header(&s, &h));
        assert_slice(h.name, "Host");
        assert_slice(h.value, "example.com");
    }
    {
        struct scanner s = scanner_from("Content-Length: 123\r\n");
        assert(parse_header(&s, &h));
        assert_slice(h.name, "Content-Length");
        assert_slice(h.value, "123");
    }
    {
        struct scanner s = scanner_from("X-Custom_Header: value\r\n");
        assert(parse_header(&s, &h));
        assert_slice(h.name, "X-Custom_Header");
        assert_slice(h.value, "value");
    }

    // Optional whitespace around value
    {
        struct scanner s = scanner_from("Host:  example.com  \r\n");
        assert(parse_header(&s, &h));
        assert_slice(h.name, "Host");
        assert_slice(h.value, "example.com");
    }
    {
        struct scanner s = scanner_from("X-Empty:\r\n");
        assert(parse_header(&s, &h));
        assert_slice(h.name, "X-Empty");
        assert(h.value.n == 0);
    }
    {
        struct scanner s = scanner_from("X-Tabs:\tvalue\t\r\n");
        assert(parse_header(&s, &h));
        assert_slice(h.name, "X-Tabs");
        assert_slice(h.value, "value");
    }

    // Invalid header names
    {
        struct scanner s = scanner_from(": value\r\n");
        assert(!parse_header(&s, &h));
    }
    {
        struct scanner s = scanner_from("Bad Name: value\r\n");
        assert(!parse_header(&s, &h));
    }
    {
        struct scanner s = scanner_from("Bad@Name: value\r\n");
        assert(!parse_header(&s, &h));
    }

    // Invalid header values
    {
        struct scanner s = scanner_from("Host: value\n");
        assert(!parse_header(&s, &h));
    }
    {
        struct scanner s = scanner_from("Host: value\r");
        assert(!parse_header(&s, &h));
    }
    {
        struct scanner s = scanner_from("Host: value\001\r\n");
        assert(!parse_header(&s, &h));
    }

    // Missing colon / incomplete input
    {
        struct scanner s = scanner_from("Host example.com\r\n");
        assert(!parse_header(&s, &h));
    }
    {
        struct scanner s = scanner_from("Host:");
        assert(!parse_header(&s, &h));
    }
    {
        struct scanner s = scanner_from("");
        assert(!parse_header(&s, &h));
    }
}

static void test_parse_header_list(void) {
    struct http_request r = {0};

    // Empty header list
    {
        struct scanner s = scanner_from("\r\n");
        r = (struct http_request){0};

        assert(parse_header_list(&s, &r));
        assert(r.nheaders == 0);
    }

    // Single header
    {
        struct scanner s = scanner_from("Host: example.com\r\n\r\n");
        r = (struct http_request){0};

        assert(parse_header_list(&s, &r));
        assert(r.nheaders == 1);
        assert_slice(r.headers[0].name, "Host");
        assert_slice(r.headers[0].value, "example.com");
    }

    // Multiple headers
    {
        struct scanner s = scanner_from("Host: example.com\r\n"
                                        "Content-Length: 123\r\n"
                                        "Connection: keep-alive\r\n"
                                        "\r\n");
        r = (struct http_request){0};

        assert(parse_header_list(&s, &r));
        assert(r.nheaders == 3);

        assert_slice(r.headers[0].name, "Host");
        assert_slice(r.headers[0].value, "example.com");

        assert_slice(r.headers[1].name, "Content-Length");
        assert_slice(r.headers[1].value, "123");

        assert_slice(r.headers[2].name, "Connection");
        assert_slice(r.headers[2].value, "keep-alive");
    }

    // Duplicate headers are allowed
    {
        struct scanner s = scanner_from("Accept: text/html\r\n"
                                        "Accept: application/json\r\n"
                                        "\r\n");
        r = (struct http_request){0};

        assert(parse_header_list(&s, &r));
        assert(r.nheaders == 2);
        assert_slice(r.headers[0].value, "text/html");
        assert_slice(r.headers[1].value, "application/json");
    }

    // Missing terminating blank line
    {
        struct scanner s = scanner_from("Host: example.com\r\n");
        r = (struct http_request){0};

        assert(!parse_header_list(&s, &r));
    }

    // Malformed header
    {
        struct scanner s = scanner_from("Host: example.com\r\n"
                                        "Invalid Header\r\n"
                                        "\r\n");
        r = (struct http_request){0};

        assert(!parse_header_list(&s, &r));
    }

    // Too many headers
    {
        char buf[MAX_HEADERS * 16 + 3];
        size_t pos = 0;

        for (size_t i = 0; i < MAX_HEADERS + 1; i++) {
            memcpy(buf + pos, "X: y\r\n", 6);
            pos += 6;
        }

        memcpy(buf + pos, "\r\n", 2);
        pos += 2;

        struct scanner s = {
            .cur = buf,
            .end = buf + pos,
        };
        r = (struct http_request){0};

        assert(!parse_header_list(&s, &r));
    }
}

static enum parser_result parse_str(const char *req, struct http_request *r) { return http_parse(req, strlen(req), r); }

static void test_request_without_body(void) {
    const char *req = "GET /a HTTP/1.1\r\nHost: x\r\n\r\n";
    struct http_request r;

    assert(parse_str(req, &r) == HTTP_OK);
    assert_slice(r.method, "GET");
    assert_slice(r.target, "/a");
    assert(r.minor == 1);
    assert(r.nheaders == 1);
    assert(r.head_len == strlen(req));
    assert(r.body.n == 0);
    assert(r.keep_alive);
}

static void test_every_prefix_incomplete(void) {
    const char *req = "POST /a HTTP/1.1\r\nHost: x\r\nContent-Length: 5\r\n\r\nhello";
    struct http_request r;

    for (size_t n = 0; n < strlen(req); n++)
        assert(http_parse(req, n, &r) == HTTP_INCOMPLETE);

    assert(parse_str(req, &r) == HTTP_OK);
    assert_slice(r.body, "hello");
}

static void test_extra_bytes_not_in_body(void) {
    const char *req = "POST / HTTP/1.1\r\nHost: x\r\nContent-Length: 2\r\n\r\nhiGET /";
    struct http_request r;

    assert(parse_str(req, &r) == HTTP_OK);
    assert_slice(r.body, "hi");
    assert(r.head_len + r.body.n == strlen(req) - 5);
}

static void test_keep_alive(void) {
    const struct {
        const char *req;
        bool expected;
    } cases[] = {
        {"GET / HTTP/1.1\r\nHost: x\r\n\r\n", true},
        {"GET / HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n", false},
        {"GET / HTTP/1.1\r\nHost: x\r\ncOnNeCtIoN: CLOSE\r\n\r\n", false},
        {"GET / HTTP/1.1\r\nHost: x\r\nConnection: foo , close\r\n\r\n", false},
        {"GET / HTTP/1.0\r\n\r\n", false},
        {"GET / HTTP/1.0\r\nConnection: keep-alive\r\n\r\n", true},
        {"GET / HTTP/1.0\r\nConnection: keep-alive, close\r\n\r\n", false},
    };

    for (size_t i = 0; i < ARRAY_LEN(cases); i++) {
        struct http_request r;
        assert(parse_str(cases[i].req, &r) == HTTP_OK);
        assert(r.keep_alive == cases[i].expected);
    }
}

static void test_bad_requests(void) {
    const struct {
        const char *req;
        int status;
    } cases[] = {
        {"GET / HTTP/1.1\r\n\r\n", 400},
        {"GET / HTTP/1.1\r\nHost: a\r\nHost: b\r\n\r\n", 400},
        {"GET / HTTP/2.0\r\nHost: x\r\n\r\n", 400},
        {"GET  HTTP/1.1\r\nHost: x\r\n\r\n", 400},
        {"GET /a\tb HTTP/1.1\r\nHost: x\r\n\r\n", 400},
        {"GET /a\r\nX HTTP/1.1\r\nHost: x\r\n\r\n", 400},
        {"GET / HTTP/1.1\r\nHost : x\r\n\r\n", 400},
        {"GET / HTTP/1.1\r\nHost: x\r\n folded\r\n\r\n", 400},
        {"POST / HTTP/1.1\r\nHost: x\r\nContent-Length:\r\n\r\n", 400},
        {"POST / HTTP/1.1\r\nHost: x\r\nContent-Length: -1\r\n\r\n", 400},
        {"POST / HTTP/1.1\r\nHost: x\r\nContent-Length: 1, 1\r\n\r\n", 400},
        {"POST / HTTP/1.1\r\nHost: x\r\nContent-Length: 1\r\nContent-Length: 1\r\n\r\n", 400},
        {"POST / HTTP/1.1\r\nHost: x\r\nContent-Length: 524289\r\n\r\n", 413},
        {"POST / HTTP/1.1\r\nHost: x\r\nContent-Length: 99999999999999999999999\r\n\r\n", 413},
        {"POST / HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: chunked\r\n\r\n", 501},
    };

    for (size_t i = 0; i < ARRAY_LEN(cases); i++) {
        struct http_request r;
        assert(parse_str(cases[i].req, &r) == HTTP_BAD);
        printf("actual: %d, expect: %d\n", r.status, cases[i].status);
        assert((int)r.status == cases[i].status);
        assert(!r.keep_alive);
    }
}

static void test_nul_in_target(void) {
    static const char req[] = "GET /a\0b HTTP/1.1\r\nHost: x\r\n\r\n";
    struct http_request r;

    assert(http_parse(req, sizeof(req) - 1, &r) == HTTP_BAD);
}

static void test_max_body(void) {
    const size_t body = MAX_BODY_SIZE;
    char *buf = malloc(body + 128);
    assert(buf != NULL);

    int n = snprintf(buf, 128, "POST / HTTP/1.1\r\nHost: x\r\nContent-Length: %zu\r\n\r\n", body);
    assert(n > 0 && n < 128);
    size_t head = (size_t)n;
    memset(buf + head, 'a', body);

    struct http_request r;
    assert(http_parse(buf, head + body - 1, &r) == HTTP_INCOMPLETE);
    assert(http_parse(buf, head + body, &r) == HTTP_OK);
    assert(r.body.n == body);

    free(buf);
}

/* Builds a valid request whose head is exactly `size` bytes. */
static void fill_head(char *buf, size_t size) {
    const char *start = "GET / HTTP/1.1\r\nHost: x\r\nX: ";
    size_t n = strlen(start);

    memcpy(buf, start, n);
    memset(buf + n, 'a', size - n - 4);
    memcpy(buf + size - 4, "\r\n\r\n", 4);
}

static void test_head_limit(void) {
    char buf[MAX_HEADER_SIZE + 1];
    struct http_request r;

    fill_head(buf, MAX_HEADER_SIZE);
    assert(http_parse(buf, MAX_HEADER_SIZE, &r) == HTTP_OK);

    fill_head(buf, MAX_HEADER_SIZE + 1);
    assert(http_parse(buf, MAX_HEADER_SIZE - 1, &r) == HTTP_INCOMPLETE);
    assert(http_parse(buf, MAX_HEADER_SIZE + 1, &r) == HTTP_BAD);
    assert(r.status == HTTP_431_HEADER_FIELDS_TOO_LARGE);
}

int main(void) {

    printf("\n" BOLD "Http parser test suite" RESET "\n");
    printf("------------------------------------------------\n");

    RUN_TEST(test_parse_method);
    RUN_TEST(test_parse_header);
    RUN_TEST(test_parse_header_list);
    RUN_TEST(test_parse_version);
    RUN_TEST(test_parse_target);
    RUN_TEST(test_request_without_body);
    RUN_TEST(test_every_prefix_incomplete);
    RUN_TEST(test_extra_bytes_not_in_body);
    RUN_TEST(test_keep_alive);
    RUN_TEST(test_bad_requests);
    RUN_TEST(test_nul_in_target);
    RUN_TEST(test_max_body);
    RUN_TEST(test_head_limit);

    printf("------------------------------------------------\n");
    printf(GREEN BOLD "All %d tests passed!" RESET "\n\n", tests_passed);

    return 0;
}
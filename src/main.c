#include "http.h"
#include <assert.h>
#include <stdio.h>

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
        assert(s.cur == buf);
    }

    // Invalid first character
    {
        char *buf = "@GET ";
        struct scanner s = {.cur = buf, .end = buf + 5};

        assert(!parse_method(&s, &method));
        assert(s.cur == buf);
    }

    // Invalid character inside method
    {
        char *buf = "GE@T ";
        struct scanner s = {.cur = buf, .end = buf + 5};

        assert(!parse_method(&s, &method));
        assert(s.cur == buf);
    }

    // Missing trailing SP
    {
        char *buf = "GET";
        struct scanner s = {.cur = buf, .end = buf + 3};

        assert(!parse_method(&s, &method));
        assert(s.cur == buf);
    }

    // Method followed by a non-SP delimiter
    {
        char *buf = "GET\t";
        struct scanner s = {.cur = buf, .end = buf + 4};

        assert(!parse_method(&s, &method));
        assert(s.cur == buf);
    }

    // Only the available scanner range should be parsed
    {
        char *buf = "GET EXTRA";
        struct scanner s = {.cur = buf, .end = buf + 3};

        assert(!parse_method(&s, &method));
        assert(s.cur == buf);
    }
}

int main(void) {

    printf("\n" BOLD "Http parser test suite" RESET "\n");
    printf("------------------------------------------------\n");

    RUN_TEST(test_parse_method);

    printf("------------------------------------------------\n");
    printf(GREEN BOLD "All %d tests passed!" RESET "\n\n", tests_passed);

    return 0;
}
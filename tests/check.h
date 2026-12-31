/* What the C tests share: CHECK, and the last line of each test. */
#ifndef FLOWBOT_TEST_CHECK_H
#define FLOWBOT_TEST_CHECK_H

#include <stdio.h>

static int checks, failures;

#define CHECK(condition, message) do { \
    checks++; \
    if (!(condition)) { \
        failures++; \
        printf("FAIL %s:%d %s\n", __FILE__, __LINE__, message); \
    } \
} while (0)

static inline int finish(const char *name) {
    printf("%s: %d checks, %d failures\n", name, checks, failures);
    return failures ? 1 : 0;
}

#endif

/* Minimal check macros. A test returns nm_test_done(); NM_SKIP means "skipped" (real game files absent). */
#ifndef NM_TEST_H
#define NM_TEST_H
#include <math.h>
#include <stdio.h>
static int nm_fails, nm_checks;
#define CHECK(c) do { nm_checks++; \
    if (!(c)) { nm_fails++; printf("%s:%d: FAILED %s\n", __FILE__, __LINE__, #c); } } while (0)
#define CHECK_NEAR(a, b, eps) do { double a_ = (a), b_ = (b); nm_checks++; \
    if (!(fabs(a_ - b_) <= (eps))) { nm_fails++; \
        printf("%s:%d: FAILED %s = %g, expected %g\n", __FILE__, __LINE__, #a, a_, b_); } } while (0)
#define NM_SKIP 77
static inline int nm_test_done(void) { printf("%d checks, %d failed\n", nm_checks, nm_fails); return nm_fails != 0; }
#endif

// RUN: %clang -emit-llvm -g %O0opt -c -o %t.bc %s
// RUN: rm -rf %t.klee-out
// RUN: %klee --output-dir=%t.klee-out --exit-on-error %t.bc 2>&1 | FileCheck %s
// RUN: rm -rf %t.klee-out
// RUN: %klee --output-dir=%t.klee-out --exit-on-error --max-assume-forks=2 %t.bc 2>&1 | FileCheck --check-prefix=CHECK-LIMIT %s

// A condition that gives up takes the conditions around it along.
// RUN: %clang -DNESTED -emit-llvm -g %O0opt -c -o %t.bc %s
// RUN: rm -rf %t.klee-out
// RUN: %klee --output-dir=%t.klee-out --exit-on-error --max-assume-forks=2 %t.bc 2>&1 | FileCheck --check-prefix=CHECK-NESTED %s
#include "klee/klee.h"

#define klee_assume(e) (klee_open_assume(), klee_close_assume(!!(e)))

static unsigned ones(const char *s, unsigned n) {
  unsigned count = 0;
  for (unsigned i = 0; i < n; i++)
    if (s[i] == 1)
      count++;
  return count;
}

static int some(const char *s) {
  klee_assume(ones(s, 4) > 0);
  return 1;
}

int main(void) {
  char s[4];
  klee_make_symbolic(s, sizeof s, "s");
  // Sixteen states reach the close. A condition that forks more than it may
  // leaves them to the searcher, and the one it cannot hold in still ends
  // without an error.
#ifdef NESTED
  klee_assume(some(s) && s[0] != 7);
#else
  // CHECK-LIMIT: Limit.c:[[@LINE+1]]: klee_assume: condition forked more than 2 times
  klee_assume(ones(s, sizeof s) > 0);
#endif
  return 0;
}

// CHECK: KLEE: done: completed paths = 1
// CHECK: KLEE: done: partially completed paths = 0
// CHECK: KLEE: done: generated tests = 1

// CHECK-LIMIT-NOT: KLEE: ERROR
// CHECK-LIMIT: KLEE: done: completed paths = 15
// CHECK-LIMIT: KLEE: done: partially completed paths = 1
// CHECK-LIMIT: KLEE: done: generated tests = 15

// CHECK-NESTED-NOT: KLEE: ERROR
// CHECK-NESTED: KLEE: done: completed paths = 15
// CHECK-NESTED: KLEE: done: generated tests = 15

// REQUIRES: geq-llvm-17.0
// RUN: %clang -emit-llvm -g %O0opt -c -o %t.bc %s
// RUN: rm -rf %t.klee-out
// RUN: %klee --output-dir=%t.klee-out --exit-on-error %t.bc 2>&1 | FileCheck %s
// RUN: rm -rf %t.klee-out
// RUN: %klee --output-dir=%t.klee-out --exit-on-error --flatten-assume=false %t.bc 2>&1 | FileCheck %s
#include "klee/klee.h"
#include <assert.h>

#define klee_assume(e) (klee_open_assume(), klee_close_assume(!!(e)))

static int positive(int v) {
  klee_assume(v == 1 || v == 2 || v > 5);
  return 1;
}

static int descends(unsigned depth) {
  klee_assume(depth == 0 || descends(depth - 1));
  return 1;
}

static int digits(const char *s, unsigned n) {
  for (unsigned i = 0; i < n; i++)
    if (s[i] < '0' || s[i] > '9')
      return 0;
  return 1;
}

int main(void) {
  int x = klee_int("x");
  char s[3];
  klee_make_symbolic(s, sizeof s, "s");

  // A condition may call a function that assumes a condition of its own, and
  // one that loops.
  klee_assume((positive(x) && x != 2) || x == 2);
  klee_assume(digits(s, sizeof s) || s[0] == '-');
  klee_assume(descends(100));

  assert((x == 1) | (x == 2) | (x > 5));
  assert((s[0] == '-') | ((s[1] >= '0') & (s[1] <= '9')));
  return 0;
}

// CHECK: KLEE: done: completed paths = 1
// CHECK: KLEE: done: partially completed paths = 0

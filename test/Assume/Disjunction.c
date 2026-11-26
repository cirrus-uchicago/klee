// REQUIRES: geq-llvm-17.0
// RUN: %clang -emit-llvm -g %O0opt -c -o %t.bc %s
// RUN: rm -rf %t.klee-out
// RUN: %klee --output-dir=%t.klee-out --exit-on-error %t.bc 2>&1 | FileCheck %s
// RUN: rm -rf %t.klee-out
// RUN: %klee --output-dir=%t.klee-out --exit-on-error --flatten-assume=false %t.bc 2>&1 | FileCheck %s
#include "klee/klee.h"
#include <assert.h>

#define klee_assume(e) (klee_open_assume(), klee_close_assume(!!(e)))

int main(void) {
  char c[4];
  klee_make_symbolic(c, sizeof c, "c");
  // Each condition would leave two states where it forks without a join:
  // sixteen paths here, and then twice as many.
  for (unsigned i = 0; i < sizeof c; i++)
    klee_assume((c[i] >= 'a' && c[i] <= 'z') || (c[i] >= '0' && c[i] <= '9'));

  if (c[0] < 'a')
    assert(c[0] >= '0' && c[0] <= '9');
  else
    assert(c[0] <= 'z');
  return 0;
}

// CHECK: KLEE: done: completed paths = 2
// CHECK: KLEE: done: partially completed paths = 0
// CHECK: KLEE: done: generated tests = 2

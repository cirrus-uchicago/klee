// REQUIRES: geq-llvm-17.0
// RUN: %clang -emit-llvm -g %O0opt -c -o %t.bc %s
// RUN: rm -rf %t.klee-out
// RUN: %klee --output-dir=%t.klee-out --exit-on-error --search=cbc %t.bc 2>&1 | FileCheck %s
// RUN: rm -rf %t.klee-out
// RUN: %klee --output-dir=%t.klee-out --exit-on-error --search=cbc --flatten-assume=false %t.bc 2>&1 | FileCheck %s
#include "klee/klee.h"
#include <assert.h>

#define klee_assume(e) (klee_open_assume(), klee_close_assume(!!(e)))

int main(void) {
  char c[2];
  klee_make_symbolic(c, sizeof c, "c");
  // A searcher that leaves the constraint of a fork pending still gets one
  // state out of a condition, with all that the condition constrains.
  klee_assume((c[0] >= 'a' && c[0] <= 'z') || (c[0] >= '0' && c[0] <= '9'));
  assert((c[0] >= 'a') | (c[0] <= '9'));
  if (c[1] == 'x')
    return 1;
  return 0;
}

// CHECK: KLEE: done: completed paths = 2
// CHECK: KLEE: done: partially completed paths = 0

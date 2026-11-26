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
  int x = klee_int("x");
  klee_assume(x > 10 && x < 20);
  assert(x > 10 && x < 20);
  return 0;
}

// CHECK-NOT: invalid klee_assume call
// CHECK: KLEE: done: completed paths = 1
// CHECK: KLEE: done: partially completed paths = 0
// CHECK: KLEE: done: generated tests = 1

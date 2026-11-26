// REQUIRES: geq-llvm-17.0
// RUN: %clang -emit-llvm -g %O0opt -c -o %t.bc %s
// RUN: rm -rf %t.klee-out
// RUN: %klee --output-dir=%t.klee-out --exit-on-error --function-alias=small:large %t.bc 2>&1 | FileCheck %s
// RUN: rm -rf %t.klee-out
// RUN: %klee --output-dir=%t.klee-out --exit-on-error --function-alias=sm.*:large %t.bc 2>&1 | FileCheck %s
#include "klee/klee.h"
#include <assert.h>

#define klee_assume(e) (klee_open_assume(), klee_close_assume(!!(e)))

int small(int x) { return x < 10; }
int large(int x) { return x > 100; }

int main(void) {
  int x = klee_int("x");
  // A condition calls the function that stands in for the one it names.
  klee_assume(small(x) && x != 200);
  assert(x > 100);
  return 0;
}

// CHECK: KLEE: done: completed paths = 1
// CHECK: KLEE: done: partially completed paths = 0

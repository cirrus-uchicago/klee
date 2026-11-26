// REQUIRES: geq-llvm-17.0
// RUN: %clang -emit-llvm -g %O0opt -c -o %t.bc %s
// RUN: rm -rf %t.klee-out
// RUN: %klee --output-dir=%t.klee-out %t.bc 2>&1 | FileCheck %s
// RUN: rm -rf %t.klee-out
// RUN: %klee --output-dir=%t.klee-out --flatten-assume=false %t.bc 2>&1 | FileCheck %s
// RUN: rm -rf %t.klee-out
// RUN: %klee --output-dir=%t.klee-out --silent-klee-assume %t.bc 2>&1 | FileCheck --check-prefix=CHECK-SILENT %s
// RUN: rm -rf %t.klee-out
// RUN: %klee --output-dir=%t.klee-out --silent-klee-assume --flatten-assume=false %t.bc 2>&1 | FileCheck --check-prefix=CHECK-SILENT %s
#include "klee/klee.h"

#define klee_assume(e) (klee_open_assume(), klee_close_assume(!!(e)))

int main(void) {
  int x = klee_int("x");
  int y = klee_int("y");
  if (y) {
    // No state can satisfy the condition, however many evaluate it, and one
    // of them reports that.
    // CHECK: Infeasible.c:[[@LINE+1]]: invalid klee_assume call (provably false)
    klee_assume((x > 10 && x < 5) || (x > 30 && x < 20));
  }
  return 0;
}

// CHECK-NOT: invalid klee_assume call
// CHECK: KLEE: done: completed paths = 1
// CHECK: KLEE: done: partially completed paths = 1
// CHECK: KLEE: done: generated tests = 2

// CHECK-SILENT-NOT: invalid klee_assume call
// CHECK-SILENT: KLEE: done: completed paths = 1
// CHECK-SILENT: KLEE: done: partially completed paths = 1
// CHECK-SILENT: KLEE: done: generated tests = 1

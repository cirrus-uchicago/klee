// RUN: %clang -emit-llvm -g %O0opt -c -o %t.bc %s
// RUN: rm -rf %t.klee-out
// RUN: %klee --output-dir=%t.klee-out %t.bc 2>&1 | FileCheck %s
// RUN: %clang -DOPEN -emit-llvm -g %O0opt -c -o %t.bc %s
// RUN: rm -rf %t.klee-out
// RUN: %klee --output-dir=%t.klee-out --exit-on-error %t.bc 2>&1 | FileCheck --check-prefix=CHECK-OPEN %s
// RUN: %clang -DDEEP -emit-llvm -g %O0opt -c -o %t.bc %s
// RUN: rm -rf %t.klee-out
// RUN: %klee --output-dir=%t.klee-out --exit-on-error %t.bc 2>&1 | FileCheck --check-prefix=CHECK-DEEP %s
#include "klee/klee.h"

int main(void) {
  int x = klee_int("x");
#if defined(DEEP)
  // Conditions nest as deep as the program opens them, which is deeper here
  // than the stack KLEE runs on could follow.
  for (unsigned i = 0; i < 200000; i++)
    klee_open_assume();
  return x > 10;
#elif defined(OPEN)
  // The states that never reach a close go on as they are.
  klee_open_assume();
  if (x > 10)
    return 1;
  return 0;
#else
  // A close that no open precedes is a klee_assume.
  klee_close_assume(x > 10);
  // CHECK: Unpaired.c:[[@LINE+1]]: invalid klee_assume call (provably false)
  klee_close_assume(x < 10);
  return 0;
#endif
}

// CHECK: KLEE: done: completed paths = 0
// CHECK: KLEE: done: partially completed paths = 1

// CHECK-OPEN: KLEE: done: completed paths = 2
// CHECK-OPEN: KLEE: done: partially completed paths = 0

// CHECK-DEEP: KLEE: done: completed paths = 1
// CHECK-DEEP: KLEE: done: partially completed paths = 0

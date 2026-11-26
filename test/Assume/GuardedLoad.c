// REQUIRES: geq-llvm-17.0
// RUN: %clang -emit-llvm -g %O0opt -c -o %t.bc %s
// RUN: rm -rf %t.klee-out
// RUN: %klee --output-dir=%t.klee-out --exit-on-error %t.bc 2>&1 | FileCheck %s
// RUN: rm -rf %t.klee-out
// RUN: %klee --output-dir=%t.klee-out --exit-on-error --flatten-assume=false %t.bc 2>&1 | FileCheck %s
// RUN: %clang -DUNGUARDED -emit-llvm -g %O0opt -c -o %t.bc %s
// RUN: rm -rf %t.klee-out
// RUN: %klee --output-dir=%t.klee-out %t.bc 2>&1 | FileCheck --check-prefix=CHECK-UNGUARDED %s
#include "klee/klee.h"
#include <assert.h>
#include <stdlib.h>

#define klee_assume(e) (klee_open_assume(), klee_close_assume(!!(e)))

int main(void) {
  char *a = malloc(4);
  unsigned i;
  klee_make_symbolic(a, 4, "a");
  klee_make_symbolic(&i, sizeof i, "i");
#ifdef UNGUARDED
  // CHECK-UNGUARDED: GuardedLoad.c:[[@LINE+1]]: memory error: out of bound pointer
  klee_assume(a[i] == 'x' && i < 4);
#else
  // The load runs only where the comparison before it holds.
  klee_assume(i < 4 && a[i] == 'x');
#endif
  assert(a[i] == 'x');
  return 0;
}

// CHECK-NOT: memory error
// CHECK: KLEE: done: completed paths = 1
// CHECK: KLEE: done: partially completed paths = 0

// CHECK-UNGUARDED: KLEE: done: completed paths = 1
// CHECK-UNGUARDED: KLEE: done: partially completed paths = 1

// REQUIRES: geq-llvm-17.0
// RUN: %clang -emit-llvm -g %O0opt -c -o %t.bc %s
// RUN: rm -rf %t.klee-out
// RUN: %klee --output-dir=%t.klee-out --exit-on-error --flatten-assume=false %t.bc
// RUN: test -f %t.klee-out/test000002.ktest
// RUN: rm -rf %t.seeded
// RUN: %klee --output-dir=%t.seeded --exit-on-error --flatten-assume=false --seed-dir=%t.klee-out --only-replay-seeds %t.bc 2>&1 | FileCheck %s
#include "klee/klee.h"

#define klee_assume(e) (klee_open_assume(), klee_close_assume(!!(e)))

int main(void) {
  char c;
  klee_make_symbolic(&c, sizeof c, "c");
  // The seed of a letter and the seed of a digit part ways in the condition.
  // Both go on with the state their states join into, so each still leads to
  // its own path after it.
  klee_assume((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'));
  if (c >= 'a')
    return 1;
  return 0;
}

// CHECK: KLEE: done: completed paths = 2
// CHECK: KLEE: done: partially completed paths = 0

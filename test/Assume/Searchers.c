// REQUIRES: geq-llvm-17.0
// RUN: %clang -emit-llvm -g %O0opt -c -o %t.bc %s
// RUN: rm -rf %t.klee-out
// RUN: %klee --output-dir=%t.klee-out --exit-on-error --flatten-assume=false --search=dfs %t.bc 2>&1 | FileCheck %s
// RUN: rm -rf %t.klee-out
// RUN: %klee --output-dir=%t.klee-out --exit-on-error --flatten-assume=false --search=bfs %t.bc 2>&1 | FileCheck %s
// RUN: rm -rf %t.klee-out
// RUN: %klee --output-dir=%t.klee-out --exit-on-error --flatten-assume=false --search=random-state %t.bc 2>&1 | FileCheck %s
// RUN: rm -rf %t.klee-out
// RUN: %klee --output-dir=%t.klee-out --exit-on-error --flatten-assume=false --search=random-path --search=nurs:covnew %t.bc 2>&1 | FileCheck %s
// RUN: rm -rf %t.klee-out
// RUN: %klee --output-dir=%t.klee-out --exit-on-error --flatten-assume=false --search=nurs:md2u --use-batching-search %t.bc 2>&1 | FileCheck %s
// RUN: rm -rf %t.klee-out
// RUN: %klee --output-dir=%t.klee-out --exit-on-error --flatten-assume=false --use-merge %t.bc 2>&1 | FileCheck %s
// RUN: rm -rf %t.klee-out
// RUN: %klee --output-dir=%t.klee-out --exit-on-error --flatten-assume=false --search=sgs %t.bc 2>&1 | FileCheck %s
// RUN: rm -rf %t.klee-out
// RUN: %klee --output-dir=%t.klee-out --exit-on-error --flatten-assume=false --search=cgs %t.bc 2>&1 | FileCheck %s
// RUN: rm -rf %t.klee-out
// RUN: %klee --output-dir=%t.klee-out --exit-on-error --flatten-assume=false --search=empc %t.bc 2>&1 | FileCheck %s
#include "klee/klee.h"
#include <assert.h>

#define klee_assume(e) (klee_open_assume(), klee_close_assume(!!(e)))

int main(void) {
  char c[3];
  klee_make_symbolic(c, sizeof c, "c");

  // The state that opens the condition is refuted here, joined into there,
  // and each time other states wait for the searcher to pick them.
  if (c[2] == 'x') {
    klee_assume(c[0] > 'm' ? c[1] == 'a' || c[1] == 'b' : c[1] == 'c');
    assert(c[1] >= 'a' && c[1] <= 'c');
  } else if (c[2] == 'y') {
    klee_assume(c[0] != c[0] || c[1] == 'z' || c[1] == 'q');
    assert((c[1] == 'z') | (c[1] == 'q'));
  }
  return 0;
}

// CHECK: KLEE: done: completed paths = 3
// CHECK: KLEE: done: partially completed paths = 0

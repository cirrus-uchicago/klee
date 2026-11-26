// RUN: %clang -emit-llvm -g %O0opt -c -o %t.bc %s
// RUN: rm -rf %t.klee-out
// RUN: %klee --output-dir=%t.klee-out --exit-on-error %t.bc
// RUN: test -f %t.klee-out/test000001.ktest
// RUN: test ! -f %t.klee-out/test000002.ktest

// A test replays on the program as it was explored, whose condition holds, and
// one of a program with another condition is reported.
// RUN: %cc %s %libkleeruntest -Wl,-rpath %libkleeruntestdir -o %t_runner
// RUN: env KTEST_FILE=%t.klee-out/test000001.ktest %t_runner 2>&1 | FileCheck %s
// RUN: %cc -DUPPER %s %libkleeruntest -Wl,-rpath %libkleeruntestdir -o %t_runner
// RUN: not env KTEST_FILE=%t.klee-out/test000001.ktest %t_runner 2>&1 | FileCheck --check-prefix=CHECK-UPPER %s
#include "klee/klee.h"
#include <stdio.h>

#define klee_assume(e) (klee_open_assume(), klee_close_assume(!!(e)))

int main(void) {
  char c;
  klee_make_symbolic(&c, sizeof c, "c");
#ifdef UPPER
  klee_assume(c >= 'A' && c <= 'Z');
#else
  klee_assume((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'));
#endif
  // CHECK-NOT: KLEE_RUN_TEST_ERROR
  // CHECK: replayed
  // CHECK-UPPER: KLEE_RUN_TEST_ERROR: invalid klee_assume
  puts("replayed");
  return 0;
}

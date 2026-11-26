// REQUIRES: geq-llvm-17.0
// RUN: %clang -emit-llvm -g %O0opt -c -o %t.bc %s
// RUN: rm -rf %t.klee-out
// RUN: %klee --output-dir=%t.klee-out --exit-on-error %t.bc 2>&1 | FileCheck --check-prefix=CHECK-KLEE %s
// RUN: FileCheck --input-file=%t.klee-out/assembly.ll %s

// Where every branch has become a value or an assumption, nothing forks, with
// a sanitizer's checks in the condition as without them.
// RUN: %clang -DFLAT -emit-llvm -g %O0opt -c -o %t.bc %s
// RUN: rm -rf %t.klee-out
// RUN: %klee --output-dir=%t.klee-out --exit-on-error --max-forks=0 %t.bc 2>&1 | FileCheck --check-prefix=CHECK-KLEE %s
// RUN: %clang -DFLAT -fsanitize=undefined -fno-sanitize=function -emit-llvm -g %O0opt -c -o %t.bc %s
// RUN: rm -rf %t.klee-out
// RUN: %klee --output-dir=%t.klee-out --exit-on-error --max-forks=0 --ubsan-runtime %t.bc 2>&1 | FileCheck --check-prefix=CHECK-KLEE %s
#include "klee/klee.h"
#include <assert.h>
#include <stdlib.h>

#define klee_assume(e) (klee_open_assume(), klee_close_assume(!!(e)))

#define ALNUM(c) ((((c) >= 'a') & ((c) <= 'z')) | (((c) >= '0') & ((c) <= '9')))

static int alnum(char c) {
  if (c >= 'a' && c <= 'z')
    return 1;
  return c >= '0' && c <= '9';
}

int main(void) {
  char buf[4];
  unsigned n;
  char *heap = malloc(4);
  klee_make_symbolic(buf, sizeof buf, "buf");
  klee_make_symbolic(&n, sizeof n, "n");
  klee_make_symbolic(heap, 4, "heap");

  // CHECK-LABEL: define internal void @main.assume(
  // CHECK-NOT: br i1
  // CHECK: call void @klee_close_assume(
  klee_assume(buf[0] == 'a' || buf[1] == 'b' || (buf[2] != 'c' && buf[3] != 'd'));
  assert((buf[0] == 'a') | (buf[1] == 'b') | ((buf[2] != 'c') & (buf[3] != 'd')));

  // CHECK-LABEL: define internal void @main.assume.1(
  // CHECK-NOT: br i1
  // CHECK-NOT: @alnum(
  // CHECK: call void @klee_close_assume(
  klee_assume(alnum(buf[n % 4]) && !alnum(buf[0]) ? buf[1] > 'm' : buf[2] < 'm');
  int both = ALNUM(buf[n % 4]) & !ALNUM(buf[0]);
  assert((both & (buf[1] > 'm')) | (!both & (buf[2] < 'm')));

  // What the rest of a condition needs to hold is an assumption of its own,
  // which makes the load after it safe.
  // CHECK-LABEL: define internal void @main.assume.2(
  // CHECK-NOT: br i1
  // CHECK: call void @klee_assume(
  // CHECK-NOT: br i1
  // CHECK: call void @klee_close_assume(
  klee_assume(n > 0 && n < 4 && (heap[n] == 'x' || heap[n] == 'y'));
  assert((n > 0) & (n < 4));
  assert((heap[n] == 'x') | (heap[n] == 'y'));

#ifndef FLAT
  // A load that only some paths may run stays behind its branch.
  // CHECK-LABEL: define internal void @main.assume.3(
  // CHECK: br i1
  // CHECK: call void @klee_close_assume(
  klee_assume(n >= 4 || heap[n] != 'z');
  assert(heap[n] != 'z');
#endif
  return 0;
}

// CHECK-KLEE-NOT: KLEE: ERROR
// CHECK-KLEE-NOT: skipping fork
// CHECK-KLEE: KLEE: done: completed paths = 1
// CHECK-KLEE: KLEE: done: partially completed paths = 0

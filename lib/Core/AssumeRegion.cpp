//===-- AssumeRegion.cpp --------------------------------------------------===//
//
//                     The KLEE Symbolic Virtual Machine
//
// This file is distributed under the University of Illinois Open Source
// License. See LICENSE.TXT for details.
//
//===----------------------------------------------------------------------===//

#include "AssumeRegion.h"

#include "ExecutionState.h"

#include <algorithm>

using namespace klee;

AssumeRegion::AssumeRegion(ExecutionState &opener)
    : parent(opener.assumeRegion), site(opener.prevPC),
      call(opener.stack.back().callPathNode) {
  if (parent)
    parent->leave(opener);
  opener.assumeRegion = this;
  evaluating.push_back(&opener);
}

void AssumeRegion::fork(ExecutionState &child) {
  evaluating.push_back(&child);
  ++forked;
}

void AssumeRegion::hold(ExecutionState &state) {
  leave(state);
  holding.push_back(&state);
}

void AssumeRegion::refute(ExecutionState &state) {
  leave(state);
  refuted.push_back(&state);
}

void AssumeRegion::end(ExecutionState &state) {
  leave(state);
  ended.push_back(&state);
}

void AssumeRegion::leave(ExecutionState &state) {
  for (auto *members : {&evaluating, &holding, &refuted}) {
    auto it = std::find(members->rbegin(), members->rend(), &state);
    if (it != members->rend()) {
      members->erase(std::next(it).base());
      return;
    }
  }
}

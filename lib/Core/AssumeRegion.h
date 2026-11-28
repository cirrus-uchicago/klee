//===-- AssumeRegion.h ------------------------------------------*- C++ -*-===//
//
//                     The KLEE Symbolic Virtual Machine
//
// This file is distributed under the University of Illinois Open Source
// License. See LICENSE.TXT for details.
//
//===----------------------------------------------------------------------===//

#ifndef KLEE_ASSUMEREGION_H
#define KLEE_ASSUMEREGION_H

#include <vector>

namespace klee {
class CallPathNode;
class ExecutionState;
struct KInstruction;

/// The states that evaluate the condition of one klee_assume, from its
/// klee_open_assume to its klee_close_assume.
///
/// The executor runs them until each has reached the close or ended, and then
/// joins those the condition can hold in. The searcher takes no part: it
/// knows none of them but the one that opened the outermost region, so the
/// rest are in none of the executor's lists. A step may still use the state
/// it ran after the state has left the region, so none is destroyed before
/// the region is joined.
class AssumeRegion {
public:
  explicit AssumeRegion(ExecutionState &opener);

  /// The region whose condition was being evaluated when this one opened.
  AssumeRegion *const parent;
  /// The klee_open_assume call.
  const KInstruction *const site;
  /// The calls that led to it.
  const CallPathNode *const call;

  /// The states that have yet to reach the close. The last runs next.
  std::vector<ExecutionState *> evaluating;
  /// The states that reached the close with a condition that can hold.
  std::vector<ExecutionState *> holding;
  /// The states that an assumption cannot hold in. Where the condition holds
  /// in no state at all, the first of them is the one to report it.
  std::vector<ExecutionState *> refuted;
  /// The states that ended otherwise, none of which the searcher knows.
  std::vector<ExecutionState *> ended;

  /// The states that this region and those inside it made, and how many of
  /// them left without having been a path of the program.
  unsigned forked = 0;
  unsigned discarded = 0;

  void fork(ExecutionState &child);
  void hold(ExecutionState &state);
  void refute(ExecutionState &state);
  void end(ExecutionState &state);
  void leave(ExecutionState &state);
};
} // namespace klee

#endif /* KLEE_ASSUMEREGION_H */

//===-- TraceWriter.h -------------------------------------------*- C++ -*-===//
//
//                     The KLEE Symbolic Virtual Machine
//
// This file is distributed under the University of Illinois Open Source
// License. See LICENSE.TXT for details.
//
//===----------------------------------------------------------------------===//

#ifndef KLEE_TRACEWRITER_H
#define KLEE_TRACEWRITER_H

#include "klee/Core/BranchTypes.h"
#include "klee/Core/Interpreter.h"
#include "klee/Core/TerminationTypes.h"
#include "klee/Expr/Constraints.h"
#include "klee/Expr/Expr.h"
#include "klee/Solver/Solver.h"
#include "klee/System/Time.h"

#include "llvm/ADT/StringRef.h"
#include "llvm/Support/CommandLine.h"

#include <sqlite3.h>

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace klee {
class CallPathNode;
class ExecutionState;
class InstructionInfoTable;
class KModule;
struct KInstruction;

extern llvm::cl::opt<bool> OutputTrace;

/// A branch a state took of those it could have taken another way, after the
/// one its parent is. States share the branches they took before they forked.
struct PathBranch {
  std::shared_ptr<PathBranch> parent;
  const unsigned site;
  const BranchType kind;
  const unsigned taken;
  /// Its row in trace.db, 0 until a slow query on its path writes it.
  std::int64_t row = 0;

  PathBranch(std::shared_ptr<PathBranch> parent, unsigned site, BranchType kind,
             unsigned taken)
      : parent(std::move(parent)), site(site), kind(kind), taken(taken) {}
  ~PathBranch();
};

/// Counts stay in memory until the next flush, which the executor runs every
/// second, while each test is committed as it is written, so a killed run
/// loses at most a second of counts and no test.
class TraceWriter {
public:
  TraceWriter(const KModule &module, const std::string &path);
  ~TraceWriter();

  TraceWriter(const TraceWriter &) = delete;
  TraceWriter &operator=(const TraceWriter &) = delete;

  /// The query is attributed to the statistics index, which StatsTracker
  /// points at the executing instruction only under --output-istats.
  void query(const char *kind, time::Span duration, bool success,
             const ConstraintSet &constraints, const ref<Expr> &expr,
             const SolverQueryMetaData &metaData);
  /// The state went one of the ways its executing instruction could go: taken
  /// is 1 for the true side of a condition and 0 for the false side, and for
  /// an instruction of several targets the index of the one among them.
  void branch(ExecutionState &state, BranchType kind, unsigned taken);
  void fork(const ExecutionState &state, BranchType kind, unsigned count);
  void fork(const KInstruction &site, const CallPathNode *node, BranchType kind,
            unsigned count);
  void externalCall(const ExecutionState &state, llvm::StringRef callee);
  void concretization(const ExecutionState &state, const std::string &reason);
  void termination(const ExecutionState &state, StateTerminationType reason,
                   const std::string &message);
  void test(unsigned id, const ExecutionState &state,
            StateTerminationType reason);
  void halt(HaltReason reason);
  void flush();

private:
  struct QueryCount {
    std::uint64_t count = 0;
    std::uint64_t microseconds = 0;
    std::uint64_t failures = 0;
  };

  ::sqlite3 *db = nullptr;
  ::sqlite3_stmt *begin = nullptr;
  ::sqlite3_stmt *commit = nullptr;
  ::sqlite3_stmt *upsertRun = nullptr;
  ::sqlite3_stmt *insertFile = nullptr;
  ::sqlite3_stmt *insertSite = nullptr;
  ::sqlite3_stmt *upsertQuery = nullptr;
  ::sqlite3_stmt *insertBranch = nullptr;
  ::sqlite3_stmt *insertCall = nullptr;
  ::sqlite3_stmt *insertSlowQuery = nullptr;
  ::sqlite3_stmt *upsertFork = nullptr;
  ::sqlite3_stmt *upsertExternalCall = nullptr;
  ::sqlite3_stmt *upsertConcretization = nullptr;
  ::sqlite3_stmt *upsertTermination = nullptr;
  ::sqlite3_stmt *insertTest = nullptr;
  ::sqlite3_stmt *insertTestLine = nullptr;

  const time::Point start;
  const time::Span slowQuery;
  const InstructionInfoTable &infos;
  std::vector<const KInstruction *> instructions;
  std::vector<bool> written;
  std::map<std::string, std::int64_t> files;
  std::map<const CallPathNode *, std::int64_t> calls;

  std::map<std::pair<unsigned, std::string>, QueryCount> queries;
  std::map<std::tuple<unsigned, BranchType, std::int64_t>, std::uint64_t> forks;
  std::map<std::pair<unsigned, std::string>, std::uint64_t> externalCalls;
  std::map<std::pair<unsigned, std::string>, std::uint64_t> concretizations;
  std::map<std::tuple<unsigned, StateTerminationType, std::string>,
           std::uint64_t>
      terminations;

  double seconds() const;
  std::int64_t file(const std::string &path);
  void site(unsigned id);
  /// The row of a path's last branch, 0 for a path of none, once the branches
  /// no slow query wrote before are written.
  std::int64_t path(PathBranch *last);
  /// The row of a call path's last call, 0 for no call path, once the calls
  /// not written before are written. The stats tracker frees the nodes before
  /// the last flush, so the forks are counted by the row.
  std::int64_t call(const CallPathNode *last);
  void run(const char *key, const std::string &value);
  void writeCounts();
  void transaction();
  void step(::sqlite3_stmt *statement);
};
} // namespace klee

#endif /* KLEE_TRACEWRITER_H */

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
#include "klee/System/Time.h"

#include "llvm/ADT/StringRef.h"
#include "llvm/Support/CommandLine.h"

#include <sqlite3.h>

#include <cstdint>
#include <map>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace klee {
class ExecutionState;
class KModule;
struct KInstruction;

extern llvm::cl::opt<bool> OutputTrace;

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
             const ConstraintSet &constraints, const ref<Expr> &expr);
  void fork(const ExecutionState &state, BranchType kind, unsigned count);
  void fork(const KInstruction &site, BranchType kind, unsigned count);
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
  ::sqlite3_stmt *insertSlowQuery = nullptr;
  ::sqlite3_stmt *upsertFork = nullptr;
  ::sqlite3_stmt *upsertExternalCall = nullptr;
  ::sqlite3_stmt *upsertConcretization = nullptr;
  ::sqlite3_stmt *upsertTermination = nullptr;
  ::sqlite3_stmt *insertTest = nullptr;
  ::sqlite3_stmt *insertTestLine = nullptr;

  const time::Point start;
  const time::Span slowQuery;
  std::vector<const KInstruction *> instructions;
  std::vector<bool> written;
  std::map<std::string, std::int64_t> files;

  std::map<std::pair<unsigned, std::string>, QueryCount> queries;
  std::map<std::pair<unsigned, BranchType>, std::uint64_t> forks;
  std::map<std::pair<unsigned, std::string>, std::uint64_t> externalCalls;
  std::map<std::pair<unsigned, std::string>, std::uint64_t> concretizations;
  std::map<std::tuple<unsigned, StateTerminationType, std::string>,
           std::uint64_t>
      terminations;

  double seconds() const;
  std::int64_t file(const std::string &path);
  void site(unsigned id);
  void run(const char *key, const std::string &value);
  void writeCounts();
  void transaction();
  void step(::sqlite3_stmt *statement);
};
} // namespace klee

#endif /* KLEE_TRACEWRITER_H */

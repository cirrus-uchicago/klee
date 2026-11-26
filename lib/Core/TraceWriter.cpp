//===-- TraceWriter.cpp ---------------------------------------------------===//
//
//                     The KLEE Symbolic Virtual Machine
//
// This file is distributed under the University of Illinois Open Source
// License. See LICENSE.TXT for details.
//
//===----------------------------------------------------------------------===//

#include "TraceWriter.h"

#include "CoreStats.h"
#include "ExecutionState.h"

#include "klee/Expr/ExprPPrinter.h"
#include "klee/Expr/ExprUtil.h"
#include "klee/Module/InstructionInfoTable.h"
#include "klee/Module/KInstruction.h"
#include "klee/Module/KModule.h"
#include "klee/Statistics/Statistics.h"
#include "klee/Support/ErrorHandling.h"
#include "klee/Support/OptionCategories.h"

#include "llvm/IR/Function.h"
#include "llvm/IR/Instruction.h"
#include "llvm/Support/raw_ostream.h"

#include <unordered_set>

using namespace klee;
using namespace llvm;

cl::opt<bool> klee::OutputTrace(
    "output-trace", cl::init(false),
    cl::desc("Write trace.db, which records per instruction the forks, solver "
             "queries, external calls, concretizations and terminations of "
             "the run, its slow queries, and the lines each test newly "
             "covered (default=false)"),
    cl::cat(StatsCat));

namespace {
cl::opt<std::string> TraceSlowQuery(
    "trace-slow-query", cl::init("1s"),
    cl::desc("Record each solver query taking at least this long, and each "
             "failed one, in trace.db (default=1s)"),
    cl::cat(StatsCat));

cl::opt<bool> TraceQueryText(
    "trace-query-text", cl::init(false),
    cl::desc("Store each recorded slow query as KQuery text (default=false)"),
    cl::cat(StatsCat));

const char *Schema = R"(
CREATE TABLE run (key TEXT PRIMARY KEY, value TEXT NOT NULL);
CREATE TABLE file (id INTEGER PRIMARY KEY, path TEXT NOT NULL UNIQUE);
CREATE TABLE site (
  id INTEGER PRIMARY KEY,
  function TEXT NOT NULL,
  file INTEGER NOT NULL REFERENCES file,
  line INTEGER NOT NULL,
  assembly_line INTEGER NOT NULL
);
CREATE TABLE query (
  site INTEGER NOT NULL REFERENCES site,
  kind TEXT NOT NULL,
  count INTEGER NOT NULL,
  microseconds INTEGER NOT NULL,
  failures INTEGER NOT NULL,
  PRIMARY KEY (site, kind)
);
CREATE TABLE slow_query (
  seconds REAL NOT NULL,
  site INTEGER NOT NULL REFERENCES site,
  kind TEXT NOT NULL,
  microseconds INTEGER NOT NULL,
  success INTEGER NOT NULL,
  constraints INTEGER NOT NULL,
  nodes INTEGER NOT NULL,
  arrays INTEGER NOT NULL,
  text TEXT
);
CREATE TABLE fork (
  site INTEGER NOT NULL REFERENCES site,
  kind TEXT NOT NULL,
  count INTEGER NOT NULL,
  PRIMARY KEY (site, kind)
);
CREATE TABLE external_call (
  site INTEGER NOT NULL REFERENCES site,
  callee TEXT NOT NULL,
  count INTEGER NOT NULL,
  PRIMARY KEY (site, callee)
);
CREATE TABLE concretization (
  site INTEGER NOT NULL REFERENCES site,
  reason TEXT NOT NULL,
  count INTEGER NOT NULL,
  PRIMARY KEY (site, reason)
);
CREATE TABLE termination (
  site INTEGER NOT NULL REFERENCES site,
  reason TEXT NOT NULL,
  message TEXT NOT NULL,
  count INTEGER NOT NULL,
  PRIMARY KEY (site, reason, message)
);
CREATE TABLE test (
  id INTEGER PRIMARY KEY,
  seconds REAL NOT NULL,
  termination TEXT NOT NULL
);
CREATE TABLE test_line (
  test INTEGER NOT NULL REFERENCES test,
  file INTEGER NOT NULL REFERENCES file,
  line INTEGER NOT NULL
);
)";

const char *terminationName(StateTerminationType type) {
  switch (type) {
#undef TTYPE
#undef TTMARK
#define TTYPE(N, I, S)                                                         \
  case StateTerminationType::N:                                                \
    return #N;
#define TTMARK(N, I)
    TERMINATION_TYPES
  }
  klee_error("unknown termination type %u", static_cast<unsigned>(type));
}

const char *branchName(BranchType type) {
  switch (type) {
#undef BTYPEDEFAULT
#undef BTYPE
#undef BMARK
#define BTYPEDEFAULT(N, I)                                                     \
  case BranchType::N:                                                          \
    return #N;
#define BTYPE(N, I)                                                            \
  case BranchType::N:                                                          \
    return #N;
#define BMARK(N, I)
    BRANCH_TYPES
  }
  klee_error("unknown branch type %u", static_cast<unsigned>(type));
}

const char *haltName(HaltReason reason) {
  switch (reason) {
  case HaltReason::MaxTime:
    return "MaxTime";
  case HaltReason::MaxInstructions:
    return "MaxInstructions";
  case HaltReason::MaxTests:
    return "MaxTests";
  case HaltReason::ExitOnError:
    return "ExitOnError";
  case HaltReason::Interrupt:
    return "Interrupt";
  }
  klee_error("unknown halt reason %u", static_cast<unsigned>(reason));
}

unsigned siteOf(const ExecutionState &state) { return state.prevPC->info->id; }

std::uint64_t countNodes(const std::vector<ref<Expr>> &roots) {
  std::unordered_set<const Expr *> seen;
  std::vector<const Expr *> pending;
  for (const auto &root : roots)
    pending.push_back(root.get());
  while (!pending.empty()) {
    const Expr *e = pending.back();
    pending.pop_back();
    if (!seen.insert(e).second)
      continue;
    for (unsigned i = 0; i < e->getNumKids(); ++i)
      pending.push_back(e->getKid(i).get());
  }
  return seen.size();
}

void prepare(::sqlite3 *db, const char *sql, ::sqlite3_stmt **statement) {
  if (sqlite3_prepare_v3(db, sql, -1, SQLITE_PREPARE_PERSISTENT, statement,
                         nullptr) != SQLITE_OK)
    klee_error("Cannot prepare \"%s\" for trace.db: %s", sql,
               sqlite3_errmsg(db));
}

void bindText(::sqlite3_stmt *statement, int index, llvm::StringRef text) {
  sqlite3_bind_text(statement, index, text.data(),
                    static_cast<int>(text.size()), SQLITE_TRANSIENT);
}
} // namespace

TraceWriter::TraceWriter(const KModule &module, const std::string &path)
    : start(time::getWallTime()), slowQuery(TraceSlowQuery),
      instructions(module.infos->getMaxID()), written(instructions.size()) {
  for (const auto &kf : module.functions)
    for (unsigned i = 0; i < kf->numInstructions; ++i)
      instructions[kf->instructions[i]->info->id] = kf->instructions[i];

  if (sqlite3_open(path.c_str(), &db) != SQLITE_OK)
    klee_error("Cannot open %s: %s", path.c_str(), sqlite3_errmsg(db));
  // A committed WAL frame survives the process being killed, which is all a
  // run cut short by the watchdog or the memory limit needs.
  char *error = nullptr;
  if (sqlite3_exec(db, "PRAGMA synchronous = OFF; PRAGMA journal_mode = WAL;",
                   nullptr, nullptr, &error) != SQLITE_OK ||
      sqlite3_exec(db, Schema, nullptr, nullptr, &error) != SQLITE_OK)
    klee_error("Cannot create %s: %s", path.c_str(), error);

  prepare(db, "BEGIN", &begin);
  prepare(db, "COMMIT", &commit);
  prepare(db,
          "INSERT INTO run VALUES (?, ?) ON CONFLICT (key) DO UPDATE SET "
          "value = excluded.value",
          &upsertRun);
  prepare(db, "INSERT INTO file VALUES (?, ?)", &insertFile);
  prepare(db, "INSERT INTO site VALUES (?, ?, ?, ?, ?)", &insertSite);
  prepare(db,
          "INSERT INTO query VALUES (?, ?, ?, ?, ?) ON CONFLICT (site, kind) "
          "DO UPDATE SET count = count + excluded.count, microseconds = "
          "microseconds + excluded.microseconds, failures = failures + "
          "excluded.failures",
          &upsertQuery);
  prepare(db, "INSERT INTO slow_query VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)",
          &insertSlowQuery);
  prepare(db,
          "INSERT INTO fork VALUES (?, ?, ?) ON CONFLICT (site, kind) DO "
          "UPDATE SET count = count + excluded.count",
          &upsertFork);
  prepare(db,
          "INSERT INTO external_call VALUES (?, ?, ?) ON CONFLICT (site, "
          "callee) DO UPDATE SET count = count + excluded.count",
          &upsertExternalCall);
  prepare(db,
          "INSERT INTO concretization VALUES (?, ?, ?) ON CONFLICT (site, "
          "reason) DO UPDATE SET count = count + excluded.count",
          &upsertConcretization);
  prepare(db,
          "INSERT INTO termination VALUES (?, ?, ?, ?) ON CONFLICT (site, "
          "reason, message) DO UPDATE SET count = count + excluded.count",
          &upsertTermination);
  prepare(db, "INSERT INTO test VALUES (?, ?, ?)", &insertTest);
  prepare(db, "INSERT INTO test_line VALUES (?, ?, ?)", &insertTestLine);

  step(begin);
}

TraceWriter::~TraceWriter() {
  flush();
  step(commit);
  for (auto *statement :
       {begin, commit, upsertRun, insertFile, insertSite, upsertQuery,
        insertSlowQuery, upsertFork, upsertExternalCall, upsertConcretization,
        upsertTermination, insertTest, insertTestLine})
    sqlite3_finalize(statement);
  // A reader cannot open a WAL database where it cannot create the shared
  // memory file, such as on a read-only mount, so a finished trace leaves WAL.
  char *error = nullptr;
  if (sqlite3_exec(db, "PRAGMA journal_mode = DELETE;", nullptr, nullptr,
                   &error) != SQLITE_OK)
    klee_warning("Cannot close the trace: %s", error);
  sqlite3_close(db);
}

void TraceWriter::query(const char *kind, time::Span duration, bool success,
                        const ConstraintSet &constraints,
                        const ref<Expr> &expr) {
  const unsigned id = theStatisticManager->getIndex();
  auto &count = queries[{id, kind}];
  ++count.count;
  count.microseconds += duration.toMicroseconds();
  count.failures += !success;
  if (success && duration < slowQuery)
    return;

  std::vector<ref<Expr>> roots(constraints.begin(), constraints.end());
  roots.push_back(expr);
  std::vector<const Array *> arrays;
  findSymbolicObjects(roots.begin(), roots.end(), arrays);

  site(id);
  sqlite3_bind_double(insertSlowQuery, 1, seconds());
  sqlite3_bind_int64(insertSlowQuery, 2, id);
  bindText(insertSlowQuery, 3, kind);
  sqlite3_bind_int64(insertSlowQuery, 4, duration.toMicroseconds());
  sqlite3_bind_int(insertSlowQuery, 5, success);
  sqlite3_bind_int64(insertSlowQuery, 6, constraints.size());
  sqlite3_bind_int64(insertSlowQuery, 7, countNodes(roots));
  sqlite3_bind_int64(insertSlowQuery, 8, arrays.size());
  if (TraceQueryText) {
    std::string text;
    llvm::raw_string_ostream os(text);
    ExprPPrinter::printQuery(os, constraints, expr);
    bindText(insertSlowQuery, 9, os.str());
  } else {
    sqlite3_bind_null(insertSlowQuery, 9);
  }
  step(insertSlowQuery);
}

void TraceWriter::fork(const ExecutionState &state, BranchType kind,
                       unsigned count) {
  fork(*state.prevPC, kind, count);
}

void TraceWriter::fork(const KInstruction &site, BranchType kind,
                       unsigned count) {
  forks[{site.info->id, kind}] += count;
}

void TraceWriter::externalCall(const ExecutionState &state,
                               llvm::StringRef callee) {
  ++externalCalls[{siteOf(state), callee.str()}];
}

void TraceWriter::concretization(const ExecutionState &state,
                                 const std::string &reason) {
  ++concretizations[{siteOf(state), reason}];
}

void TraceWriter::termination(const ExecutionState &state,
                              StateTerminationType reason,
                              const std::string &message) {
  ++terminations[{siteOf(state), reason, message}];
}

void TraceWriter::test(unsigned id, const ExecutionState &state,
                       StateTerminationType reason) {
  sqlite3_bind_int64(insertTest, 1, id);
  sqlite3_bind_double(insertTest, 2, seconds());
  bindText(insertTest, 3, terminationName(reason));
  step(insertTest);
  for (const auto &[path, lines] : state.coveredLines) {
    const auto fileID = file(*path);
    for (const auto line : lines) {
      sqlite3_bind_int64(insertTestLine, 1, id);
      sqlite3_bind_int64(insertTestLine, 2, fileID);
      sqlite3_bind_int64(insertTestLine, 3, line);
      step(insertTestLine);
    }
  }
  transaction();
}

void TraceWriter::halt(HaltReason reason) {
  run("halt", haltName(reason));
  transaction();
}

void TraceWriter::flush() {
  writeCounts();
  run("seconds", std::to_string(seconds()));
  transaction();
}

double TraceWriter::seconds() const {
  return (time::getWallTime() - start).toSeconds();
}

std::int64_t TraceWriter::file(const std::string &path) {
  const auto [entry, added] =
      files.try_emplace(path, static_cast<std::int64_t>(files.size()) + 1);
  if (added) {
    sqlite3_bind_int64(insertFile, 1, entry->second);
    bindText(insertFile, 2, path);
    step(insertFile);
  }
  return entry->second;
}

void TraceWriter::site(unsigned id) {
  if (written[id])
    return;
  written[id] = true;
  const KInstruction *ki = instructions[id];
  sqlite3_bind_int64(insertSite, 1, id);
  bindText(insertSite, 2, ki->inst->getFunction()->getName());
  sqlite3_bind_int64(insertSite, 3, file(ki->info->file));
  sqlite3_bind_int64(insertSite, 4, ki->info->line);
  sqlite3_bind_int64(insertSite, 5, ki->info->assemblyLine);
  step(insertSite);
}

void TraceWriter::run(const char *key, const std::string &value) {
  bindText(upsertRun, 1, key);
  bindText(upsertRun, 2, value);
  step(upsertRun);
}

void TraceWriter::writeCounts() {
  for (const auto &[key, count] : queries) {
    const auto &[id, kind] = key;
    site(id);
    sqlite3_bind_int64(upsertQuery, 1, id);
    bindText(upsertQuery, 2, kind);
    sqlite3_bind_int64(upsertQuery, 3, count.count);
    sqlite3_bind_int64(upsertQuery, 4, count.microseconds);
    sqlite3_bind_int64(upsertQuery, 5, count.failures);
    step(upsertQuery);
  }
  queries.clear();

  for (const auto &[key, count] : forks) {
    const auto &[id, kind] = key;
    site(id);
    sqlite3_bind_int64(upsertFork, 1, id);
    bindText(upsertFork, 2, branchName(kind));
    sqlite3_bind_int64(upsertFork, 3, count);
    step(upsertFork);
  }
  forks.clear();

  for (const auto &[key, count] : externalCalls) {
    const auto &[id, callee] = key;
    site(id);
    sqlite3_bind_int64(upsertExternalCall, 1, id);
    bindText(upsertExternalCall, 2, callee);
    sqlite3_bind_int64(upsertExternalCall, 3, count);
    step(upsertExternalCall);
  }
  externalCalls.clear();

  for (const auto &[key, count] : concretizations) {
    const auto &[id, reason] = key;
    site(id);
    sqlite3_bind_int64(upsertConcretization, 1, id);
    bindText(upsertConcretization, 2, reason);
    sqlite3_bind_int64(upsertConcretization, 3, count);
    step(upsertConcretization);
  }
  concretizations.clear();

  for (const auto &[key, count] : terminations) {
    const auto &[id, reason, message] = key;
    site(id);
    sqlite3_bind_int64(upsertTermination, 1, id);
    bindText(upsertTermination, 2, terminationName(reason));
    bindText(upsertTermination, 3, message);
    sqlite3_bind_int64(upsertTermination, 4, count);
    step(upsertTermination);
  }
  terminations.clear();
}

void TraceWriter::transaction() {
  step(commit);
  step(begin);
}

void TraceWriter::step(::sqlite3_stmt *statement) {
  if (sqlite3_step(statement) != SQLITE_DONE)
    klee_error("Cannot write trace.db: %s", sqlite3_errmsg(db));
  sqlite3_reset(statement);
}

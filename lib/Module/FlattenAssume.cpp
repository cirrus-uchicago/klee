//===-- FlattenAssume.cpp -------------------------------------------------===//
//
//                     The KLEE Symbolic Virtual Machine
//
// This file is distributed under the University of Illinois Open Source
// License. See LICENSE.TXT for details.
//
//===----------------------------------------------------------------------===//

#include "Passes.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Analysis/CFG.h"
#include "llvm/Analysis/InlineCost.h"
#include "llvm/Analysis/ValueTracking.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/InstIterator.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/PatternMatch.h"
#include "llvm/Transforms/Scalar/EarlyCSE.h"
#include "llvm/Transforms/Scalar/SROA.h"
#include "llvm/Transforms/Utils/BasicBlockUtils.h"
#include "llvm/Transforms/Utils/Cloning.h"
#include "llvm/Transforms/Utils/CodeExtractor.h"
#include "llvm/Transforms/Utils/Local.h"

#include <optional>

using namespace llvm;
using namespace llvm::PatternMatch;
using namespace klee;

namespace {

CallInst *callTo(Instruction &I, const Function &Callee) {
  auto *Call = dyn_cast<CallInst>(&I);
  return Call && Call->getCalledFunction() == &Callee ? Call : nullptr;
}

BranchInst *conditional(BasicBlock &BB) {
  auto *Br = dyn_cast<BranchInst>(BB.getTerminator());
  return Br && Br->isConditional() ? Br : nullptr;
}

/// A value that is true where the branch goes to that successor.
Value *taking(IRBuilder<> &Builder, BranchInst &Br, unsigned Side) {
  Value *Condition = Br.getCondition();
  return Side == 0 ? Condition : Builder.CreateNot(Condition);
}

/// Whether the instruction could run on a path that does not reach it. A phi
/// of a block that is moved or passed over stands for one value by then.
bool isSpeculatable(const Instruction &I) {
  return isa<PHINode>(I) || isSafeToSpeculativelyExecute(&I);
}

/// The successor on that side of the branch, if only the branch enters it and
/// its code could run whichever way the branch goes.
BasicBlock *speculatableSide(const BranchInst &Br, unsigned Side) {
  BasicBlock *Succ = Br.getSuccessor(Side);
  if (Succ->getSinglePredecessor() != Br.getParent())
    return nullptr;
  return all_of(*Succ,
                [](const Instruction &I) {
                  return I.isTerminator() || isSpeculatable(I);
                })
             ? Succ
             : nullptr;
}

/// The block that the successor on that side goes on to, if the successor
/// does nothing else that the branch could not do for it.
BasicBlock *beyond(const BranchInst &Br, unsigned Side) {
  BasicBlock *Succ = speculatableSide(Br, Side);
  auto *Next = Succ ? dyn_cast<BranchInst>(Succ->getTerminator()) : nullptr;
  return Next && Next->isUnconditional() ? Next->getSuccessor(0) : nullptr;
}

/// Has the branch run the code of a successor that speculatableSide gave.
void hoist(BasicBlock &From, BranchInst &To) {
  while (auto *Phi = dyn_cast<PHINode>(&From.front())) {
    Phi->replaceAllUsesWith(Phi->getIncomingValue(0));
    Phi->eraseFromParent();
  }
  for (Instruction &I : From)
    I.dropUBImplyingAttrsAndMetadata();
  To.getParent()->splice(To.getIterator(), &From, From.begin(),
                         From.getTerminator()->getIterator());
}

/// What a value is along one path, where it is known: the path gives each
/// phi it passes the value of the edge it took.
using Bindings = SmallDenseMap<const Value *, Value *, 8>;

Value *lookup(Value *V, const Bindings &Known) {
  auto It = Known.find(V);
  return It == Known.end() ? V : It->second;
}

std::optional<bool> truth(Value *V, const Bindings &Known) {
  V = lookup(V, Known);
  if (auto *C = dyn_cast<ConstantInt>(V))
    return !C->isZero();

  auto negated = [&](Value *X) -> std::optional<bool> {
    if (std::optional<bool> T = truth(X, Known))
      return !*T;
    return std::nullopt;
  };
  Value *X;
  ICmpInst::Predicate Pred;
  if (match(V, m_ZExtOrSExt(m_Value(X))))
    return truth(X, Known);
  if (V->getType()->isIntegerTy(1) && match(V, m_Not(m_Value(X))))
    return negated(X);
  if (match(V, m_ICmp(Pred, m_Value(X), m_Zero())) &&
      ICmpInst::isEquality(Pred))
    return Pred == ICmpInst::ICMP_NE ? truth(X, Known) : negated(X);
  return std::nullopt;
}

/// One klee_assume, whose condition is the code from its klee_open_assume to
/// its klee_close_assume, in a function of its own.
class Condition {
  Function &F;
  const Function &CloseFn;
  FunctionCallee Assume;
  /// Null once no path comes to the close any more.
  CallInst *Close = nullptr;

public:
  Condition(Function &F, Function &CloseFn)
      : F(F), CloseFn(CloseFn),
        Assume(F.getParent()->getOrInsertFunction("klee_assume",
                                                  CloseFn.getFunctionType())) {}

  void flatten() {
    do {
      tidy();
    } while (rewrite());
  }

private:
  void tidy() {
    for (BasicBlock &BB : F)
      ConstantFoldTerminator(&BB, true);
    removeUnreachableBlocks(F);
    for (BasicBlock &BB : make_early_inc_range(F))
      MergeBlockIntoPredecessor(&BB);

    Close = nullptr;
    for (Instruction &I : instructions(F))
      if (CallInst *Call = callTo(I, CloseFn))
        Close = Call;
  }

  /// A branch that becomes a value forks nowhere, and one that becomes an
  /// assumption still ends the states it is false in one by one, so no
  /// branch is refuted while another can be speculated.
  bool rewrite() {
    for (BasicBlock &BB : F)
      if (BranchInst *Br = conditional(BB);
          Br && (select(*Br) || conjoin(*Br) || hoistCheck(*Br)))
        return true;
    for (BasicBlock &BB : F)
      if (BranchInst *Br = conditional(BB); Br && refute(*Br))
        return true;
    return false;
  }

  /// Both ways of the branch come to one block, each at once or through code
  /// that can run either way, so the block's phis become selects.
  bool select(BranchInst &Br) {
    BasicBlock *BB = Br.getParent();
    BasicBlock *Then = Br.getSuccessor(0), *Else = Br.getSuccessor(1);
    BasicBlock *PastThen = beyond(Br, 0), *PastElse = beyond(Br, 1);

    BasicBlock *Join = nullptr;
    if (PastThen && (PastThen == Else || PastThen == PastElse))
      Join = PastThen;
    else if (PastElse && PastElse == Then)
      Join = PastElse;
    if (!Join || Join == BB)
      return false;

    for (BasicBlock *Side : {Then, Else})
      if (Side != Join)
        hoist(*Side, Br);

    IRBuilder<> Builder(&Br);
    SmallVector<Value *, 4> Merged;
    for (PHINode &Phi : Join->phis()) {
      Value *IfTrue = Phi.getIncomingValueForBlock(Then == Join ? BB : Then);
      Value *IfFalse = Phi.getIncomingValueForBlock(Else == Join ? BB : Else);
      Merged.push_back(
          IfTrue == IfFalse
              ? IfTrue
              : Builder.CreateSelect(Br.getCondition(), IfTrue, IfFalse));
    }
    Builder.CreateBr(Join);
    Br.eraseFromParent();

    for (BasicBlock *Side : {Then, Else}) {
      if (Side == Join)
        continue;
      Join->removePredecessor(Side, true);
      Side->eraseFromParent();
    }

    auto Value = Merged.begin();
    for (PHINode &Phi : Join->phis()) {
      if (Phi.getBasicBlockIndex(BB) < 0)
        Phi.addIncoming(*Value++, BB);
      else
        Phi.setIncomingValueForBlock(BB, *Value++);
    }
    return true;
  }

  /// One way of the branch runs code that can run either way and then
  /// branches again, with a block in common with this branch, so the two
  /// branches become one on both conditions.
  bool conjoin(BranchInst &Br) {
    BasicBlock *BB = Br.getParent();
    for (unsigned Side : {0u, 1u}) {
      BasicBlock *Inner = speculatableSide(Br, Side);
      BranchInst *InnerBr = Inner ? conditional(*Inner) : nullptr;
      if (!InnerBr)
        continue;
      BasicBlock *Shared = Br.getSuccessor(!Side);

      for (unsigned InnerSide : {0u, 1u}) {
        BasicBlock *Other = InnerBr->getSuccessor(!InnerSide);
        if (InnerBr->getSuccessor(InnerSide) != Shared || Other == Shared ||
            Other == Inner || Other == BB)
          continue;

        hoist(*Inner, Br);
        IRBuilder<> Builder(&Br);
        Value *Enters = taking(Builder, Br, Side);
        Value *Leaves = taking(Builder, *InnerBr, !InnerSide);

        for (PHINode &Phi : Shared->phis()) {
          Value *Direct = Phi.getIncomingValueForBlock(BB);
          Value *Through = Phi.getIncomingValueForBlock(Inner);
          if (Direct != Through)
            Phi.setIncomingValueForBlock(
                BB, Builder.CreateSelect(Enters, Through, Direct));
        }
        Shared->removePredecessor(Inner, true);
        Other->replacePhiUsesWith(Inner, BB);

        Br.setCondition(Builder.CreateLogicalAnd(Enters, Leaves));
        Br.setSuccessor(0, Other);
        Br.setSuccessor(1, Shared);
        Inner->eraseFromParent();
        return true;
      }
    }
    return false;
  }

  /// One way of the branch runs code that can run either way and then checks
  /// it, with no way on where the check fails, as a sanitizer's checks have.
  /// The check moves ahead of the branch, to fail where the branch would have
  /// come to it, so that it no longer keeps the branch from becoming a value.
  /// A branch that is such a check itself stays where it is, or two checks
  /// would move ahead of each other for ever.
  bool hoistCheck(BranchInst &Br) {
    BasicBlock *BB = Br.getParent();
    for (unsigned Side : {0u, 1u}) {
      BasicBlock *Inner = speculatableSide(Br, Side);
      BranchInst *Check = Inner ? conditional(*Inner) : nullptr;
      BasicBlock *Other = Br.getSuccessor(!Side);
      if (!Check || isa<UnreachableInst>(Other->getTerminator()))
        continue;

      for (unsigned Failing : {0u, 1u}) {
        BasicBlock *Trap = Check->getSuccessor(Failing);
        BasicBlock *Passed = Check->getSuccessor(!Failing);
        if (!isa<UnreachableInst>(Trap->getTerminator()) || Passed == Trap ||
            Passed == Inner || Passed == BB || Passed == Other)
          continue;

        hoist(*Inner, Br);
        IRBuilder<> Builder(&Br);
        Value *Traps = Builder.CreateLogicalAnd(
            taking(Builder, Br, Side), taking(Builder, *Check, Failing));

        BasicBlock *After = BB->splitBasicBlock(&Br);
        BB->getTerminator()->eraseFromParent();
        BranchInst::Create(Trap, After, Traps, BB);
        Trap->replacePhiUsesWith(Inner, BB);
        Br.setSuccessor(Side, Passed);
        Passed->replacePhiUsesWith(Inner, After);
        Inner->eraseFromParent();
        return true;
      }
    }
    return false;
  }

  /// Whether every path over the edge comes to the close with a condition
  /// that is false, having run nothing that it could be seen to run.
  bool refutes(BasicBlock *From, BasicBlock *To) const {
    Bindings Known;
    SmallPtrSet<BasicBlock *, 8> Seen;
    while (Seen.insert(To).second) {
      SmallVector<std::pair<PHINode *, Value *>, 4> Taken;
      for (PHINode &Phi : To->phis())
        Taken.push_back(
            {&Phi, lookup(Phi.getIncomingValueForBlock(From), Known)});
      for (auto &[Phi, V] : Taken)
        Known[Phi] = V;

      for (Instruction &I : *To) {
        if (&I == Close)
          return truth(Close->getArgOperand(0), Known) == false;
        if (!I.isTerminator() && !isSpeculatable(I))
          return false;
      }

      auto *Br = dyn_cast<BranchInst>(To->getTerminator());
      if (!Br)
        return false;
      unsigned Side = 0;
      if (Br->isConditional()) {
        std::optional<bool> Taken = truth(Br->getCondition(), Known);
        if (!Taken)
          return false;
        Side = *Taken ? 0 : 1;
      }
      From = To;
      To = Br->getSuccessor(Side);
    }
    return false;
  }

  /// One way of the branch can only end in a condition that is false. The
  /// executor drops a state of a condition that an assumption is false in
  /// without an error, as it would at the close, so the branch becomes the
  /// assumption that it goes the other way.
  bool refute(BranchInst &Br) {
    if (!Close)
      return false;
    BasicBlock *BB = Br.getParent();
    for (unsigned Side : {0u, 1u}) {
      BasicBlock *Doomed = Br.getSuccessor(Side);
      BasicBlock *Live = Br.getSuccessor(!Side);
      if (Doomed == Live || !refutes(BB, Doomed))
        continue;

      IRBuilder<> Builder(&Br);
      Builder.CreateCall(
          Assume,
          Builder.CreateZExt(taking(Builder, Br, !Side),
                             Assume.getFunctionType()->getParamType(0)));
      Doomed->removePredecessor(BB);
      Builder.CreateBr(Live);
      Br.eraseFromParent();
      return true;
    }
    return false;
  }
};

class Flattener {
  Module &M;
  FunctionAnalysisManager &FAM;
  Function &Open, &Close;
  DenseMap<const Function *, bool> Returning;

public:
  Flattener(Module &M, FunctionAnalysisManager &FAM, Function &Open,
            Function &Close)
      : M(M), FAM(FAM), Open(Open), Close(Close) {}

  bool run() {
    SmallVector<CallInst *, 16> Opens;
    for (Function &F : M)
      for (Instruction &I : instructions(F))
        if (CallInst *Call = callTo(I, Open))
          Opens.push_back(Call);

    for (CallInst *Call : Opens)
      if (Function *F = outline(*Call))
        flatten(*F);
    return !Opens.empty();
  }

private:
  /// The condition as a function of its own, to rewrite while the code around
  /// it stays as it is. An open that another follows before the close stays
  /// where it is, as does one whose code CodeExtractor cannot move.
  Function *outline(CallInst &OpenCall) {
    Function &Parent = *OpenCall.getFunction();
    SmallVector<BasicBlock *, 8> Blocks{
        OpenCall.getParent()->splitBasicBlock(&OpenCall, "assume")};
    SmallPtrSet<BasicBlock *, 8> Seen{Blocks.front()};
    bool Closed = false;
    for (unsigned I = 0; I != Blocks.size(); ++I) {
      BasicBlock *BB = Blocks[I];
      CallInst *End = nullptr;
      for (Instruction &Inst : *BB) {
        if (&Inst != &OpenCall && callTo(Inst, Open))
          return nullptr;
        if ((End = callTo(Inst, Close)))
          break;
      }
      if (End) {
        if (Closed)
          return nullptr;
        Closed = true;
        BB->splitBasicBlock(End->getNextNode());
        continue;
      }
      for (BasicBlock *Succ : successors(BB))
        if (Seen.insert(Succ).second)
          Blocks.push_back(Succ);
    }
    if (!Closed)
      return nullptr;

    CodeExtractorAnalysisCache Cache(Parent);
    CodeExtractor Extractor(Blocks, nullptr, false, nullptr, nullptr, nullptr,
                            false, false, nullptr, "assume");
    if (!Extractor.isEligible())
      return nullptr;
    Function *F = Extractor.extractCodeRegion(Cache);
    if (!F)
      return nullptr;

    // A variable of the parent reaches the condition as a pointer, which is
    // as safe to load from on every path as the variable was.
    auto *Call = cast<CallInst>(F->user_back());
    for (Argument &Arg : F->args()) {
      auto *Slot = dyn_cast<AllocaInst>(Call->getArgOperand(Arg.getArgNo()));
      if (!Slot)
        continue;
      std::optional<TypeSize> Size = Slot->getAllocationSize(M.getDataLayout());
      if (Size && !Size->isScalable())
        Arg.addAttrs(AttrBuilder(M.getContext())
                         .addDereferenceableAttr(Size->getFixedValue())
                         .addAlignmentAttr(Slot->getAlign())
                         .addAttribute(Attribute::NonNull));
    }
    return F;
  }

  void flatten(Function &F) {
    inlineExpressions(F);
    endAfterCallsThatNeverReturn(F);

    FunctionPassManager FPM;
    FPM.addPass(SROAPass(SROAOptions::PreserveCFG));
    FPM.addPass(EarlyCSEPass(true));
    FPM.run(F, FAM);

    Condition(F, Close).flatten();
    FAM.invalidate(F, PreservedAnalyses::none());
  }

  /// Whether a call of the function is part of the expression that calls it:
  /// its code is what runs, never loops, and holds no condition of its own.
  bool isExpression(Function &F) const {
    if (F.isDeclaration() || FunctionAliasPass::replaces(F) ||
        !isInlineViable(F).isSuccess())
      return false;
    SmallVector<std::pair<const BasicBlock *, const BasicBlock *>, 4> Backedges;
    FindFunctionBackedges(F, Backedges);
    return Backedges.empty() && none_of(instructions(F), [&](Instruction &I) {
             return callTo(I, Open) || callTo(I, Close);
           });
  }

  void inlineExpressions(Function &F) {
    using Chain = SmallVector<Function *, 4>;
    SmallVector<std::pair<CallBase *, Chain>, 8> Calls;
    for (Instruction &I : instructions(F))
      if (auto *Call = dyn_cast<CallBase>(&I))
        Calls.push_back({Call, {}});

    while (!Calls.empty()) {
      auto [Call, Callers] = Calls.pop_back_val();
      Function *Callee = Call->getCalledFunction();
      // The inliner needs the call's location to place a callee's own.
      if (!Callee || is_contained(Callers, Callee) || neverReturns(Callee) ||
          !isExpression(*Callee) ||
          (Callee->getSubprogram() && !Call->getDebugLoc()))
        continue;
      InlineFunctionInfo Info;
      if (!InlineFunction(*Call, Info, false, nullptr, false).isSuccess())
        continue;
      Callers.push_back(Callee);
      for (CallBase *Inlined : Info.InlinedCallSites)
        Calls.push_back({Inlined, Callers});
    }
  }

  bool neverReturns(const Function *F) {
    if (!F || FunctionAliasPass::replaces(*F))
      return false;
    if (F->doesNotReturn())
      return true;
    if (F->isDeclaration())
      return false;
    // A function that calls itself is taken to return while it is looked at.
    if (auto [It, New] = Returning.try_emplace(F, true); !New)
      return !It->second;

    SmallVector<const BasicBlock *, 8> Pending{&F->getEntryBlock()};
    SmallPtrSet<const BasicBlock *, 8> Seen;
    while (!Pending.empty()) {
      const BasicBlock *BB = Pending.pop_back_val();
      if (!Seen.insert(BB).second || any_of(*BB, [&](const Instruction &I) {
            auto *Call = dyn_cast<CallBase>(&I);
            return Call && neverReturns(Call->getCalledFunction());
          }))
        continue;
      if (isa<ReturnInst>(BB->getTerminator()))
        return false;
      append_range(Pending, successors(BB));
    }
    Returning[F] = false;
    return true;
  }

  /// A sanitizer's check goes on after it reports, as far as its code says,
  /// which keeps the code after it from being hoisted over the check. Under
  /// KLEE the report ends the path.
  void endAfterCallsThatNeverReturn(Function &F) {
    for (BasicBlock &BB : F)
      for (Instruction &I : BB) {
        auto *Call = dyn_cast<CallInst>(&I);
        if (!Call || !neverReturns(Call->getCalledFunction()))
          continue;
        if (!isa<UnreachableInst>(Call->getNextNode()))
          changeToUnreachable(Call->getNextNode());
        break;
      }
  }
};

} // namespace

PreservedAnalyses FlattenAssumePass::run(Module &M,
                                         ModuleAnalysisManager &MAM) {
  Function *Open = M.getFunction("klee_open_assume");
  Function *Close = M.getFunction("klee_close_assume");
  if (!Open || !Close || Open->use_empty() || Close->arg_size() != 1 ||
      !Close->getArg(0)->getType()->isIntegerTy())
    return PreservedAnalyses::all();

  auto &FAM = MAM.getResult<FunctionAnalysisManagerModuleProxy>(M).getManager();
  return Flattener(M, FAM, *Open, *Close).run() ? PreservedAnalyses::none()
                                                : PreservedAnalyses::all();
}

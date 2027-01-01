/* air2nir_passes.cpp - the LLVM clean-up pipeline air2nir runs on AIR before
 * translating it, built from the individual passes instead of PassBuilder.
 *
 * LLVMRunPasses() goes through PassBuilder, whose pass-name registry links
 * every LLVM transform (vectorisers, instrumentation, coroutines, ...): about
 * 50 MB of code per architecture. The Metal plug-in needs this pipeline at
 * pipeline-creation time, so it is spelled out here with only the passes it
 * uses, plus the analyses those passes query. Equivalent pipeline string:
 *
 *   globalopt,always-inline,cgscc(inline),
 *   function(sroa,early-cse,instcombine<no-verify-fixpoint>,dse,lower-switch,simplifycfg,lower-switch)
 *
 * lower-switch, twice: simplifycfg makes a switch again from a chain of comparisons
 * of one value, and the translator has no switches.
 *
 * dse: a store that nothing reads, e.g. of a texture into a struct whose other
 * fields are written in a loop (so SROA keeps it in private memory), would
 * otherwise reach the translator, which has no texture values in memory.
 */
#include "llvm-c/Core.h"
#include "llvm/ADT/PostOrderIterator.h"
#include "llvm/Analysis/AliasAnalysis.h"
#include "llvm/Analysis/AssumptionCache.h"
#include "llvm/Analysis/BasicAliasAnalysis.h"
#include "llvm/Analysis/BlockFrequencyInfo.h"
#include "llvm/Analysis/BranchProbabilityInfo.h"
#include "llvm/Analysis/CGSCCPassManager.h"
#include "llvm/Analysis/CallGraph.h"
#include "llvm/Analysis/ConstantFolding.h"
#include "llvm/Analysis/CycleAnalysis.h"
#include "llvm/Analysis/DemandedBits.h"
#include "llvm/Analysis/GlobalsModRef.h"
#include "llvm/Analysis/InlineAdvisor.h"
#include "llvm/Analysis/LastRunTrackingAnalysis.h"
#include "llvm/Analysis/LazyCallGraph.h"
#include "llvm/Analysis/LazyValueInfo.h"
#include "llvm/Analysis/LoopAnalysisManager.h"
#include "llvm/Analysis/LoopInfo.h"
#include "llvm/Analysis/MemoryDependenceAnalysis.h"
#include "llvm/Analysis/MemorySSA.h"
#include "llvm/Analysis/OptimizationRemarkEmitter.h"
#include "llvm/Analysis/PhiValues.h"
#include "llvm/Analysis/PostDominators.h"
#include "llvm/Analysis/ProfileSummaryInfo.h"
#include "llvm/Analysis/ScalarEvolution.h"
#include "llvm/Analysis/ScalarEvolutionExpressions.h"
#include "llvm/Analysis/ScopedNoAliasAA.h"
#include "llvm/Analysis/TargetLibraryInfo.h"
#include "llvm/Analysis/TargetTransformInfo.h"
#include "llvm/Analysis/TypeBasedAliasAnalysis.h"
#include "llvm/IR/Dominators.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/PassInstrumentation.h"
#include "llvm/IR/PassManager.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/InstIterator.h"
#include "llvm/IR/Operator.h"
#include "llvm/Transforms/IPO/AlwaysInliner.h"
#include "llvm/Transforms/IPO/GlobalOpt.h"
#include "llvm/Transforms/IPO/Inliner.h"
#include "llvm/Transforms/InstCombine/InstCombine.h"
#include "llvm/Transforms/Scalar/DeadStoreElimination.h"
#include "llvm/Transforms/Scalar/EarlyCSE.h"
#include "llvm/Transforms/Scalar/SROA.h"
#include "llvm/Transforms/Scalar/SimplifyCFG.h"
#include "llvm/Transforms/Utils/Local.h"
#include "llvm/Transforms/Utils/LowerSwitch.h"
#include "llvm/Transforms/Utils/ScalarEvolutionExpander.h"

using namespace llvm;

/* Metal compiles with fast math, and AIR carries it as LLVM's "fast" flags (ninf and nnan
 * among them) plus "no-infs-fp-math"/"no-nans-fp-math" function attributes. To LLVM those
 * promise that no value is ever an infinity or a NaN, and InstCombine relies on it:
 * QuartzCore's infinity guard on a half sum, (as_type<ushort>(t) & 0x7c00) == 0x7c00 ? -1 : ...,
 * becomes llvm.is.fpclass(t, inf|nan), which folds to false, so the guard disappears and V3D
 * writes the infinity (qcrp BcolXhfcu: inf, TimgBdfu: 1e30). Apple's GPU compiler does not
 * read fast math that way: it keeps such tests, and Apple's GPU draws -1 there
 * (tests/mfcs/hfb_capture.m, channel G). So the no-inf and no-NaN parts of fast math are
 * dropped before the passes run; the others (reassociation, contraction, reciprocals,
 * approximate functions, signed zeros) stay. (LLVMSetFastMathFlags can only add flags.) */
static void
keep_inf_nan_semantics(Module &m)
{
   for (Function &f : m) {
      f.removeFnAttr("no-infs-fp-math");
      f.removeFnAttr("no-nans-fp-math");
      for (Instruction &i : instructions(f)) {
         if (!isa<FPMathOperator>(i))
            continue;
         i.setHasNoInfs(false);
         i.setHasNoNaNs(false);
      }
   }
}

/* Whether threads of one dispatch may have different values of v */
static bool
differs_between_threads(const Value *v, unsigned depth = 0)
{
   if (isa<Constant>(v))
      return false;
   if (isa<Argument>(v))
      return !v->getType()->isPointerTy();      /* positions and indices; buffers are the same for all */
   const Instruction *i = dyn_cast<Instruction>(v);
   if (!i || isa<PHINode>(i) || isa<AllocaInst>(i) || depth > 16 || (i->mayReadOrWriteMemory() && !isa<LoadInst>(i)))
      return true;
   if (const CallInst *call = dyn_cast<CallInst>(i)) {
      for (const Use &u : call->args())
         if (differs_between_threads(u.get(), depth + 1))
            return true;
      return false;
   }
   for (const Use &u : i->operands())
      if (differs_between_threads(u.get(), depth + 1))
         return true;
   return false;
}

static bool
differs_between_threads(const SCEV *e)
{
   return SCEVExprContains(e, [](const SCEV *part) {
      const SCEVUnknown *u = dyn_cast<SCEVUnknown>(part);
      return u && differs_between_threads(u->getValue());
   });
}

/* A filter's loop runs from x - radius to x + radius: each thread has its own first and last value, but all take the same
 * number of turns. Compared with the counter, threads seem to leave the loop at different times, and V3D's compiler
 * then keeps a mask of the threads that are still in it, which costs more than a small loop's work. So such a loop
 * gets a second counter, from 0 to the number of turns, and ends by that. */
struct CountTurnsPass : PassInfoMixin<CountTurnsPass> {
   PreservedAnalyses run(Function &f, FunctionAnalysisManager &fam)
   {
      LoopInfo &loops = fam.getResult<LoopAnalysis>(f);
      ScalarEvolution &se = fam.getResult<ScalarEvolutionAnalysis>(f);
      bool changed = false;
      for (Loop *l : loops.getLoopsInPreorder()) {
         BasicBlock *before = l->getLoopPreheader(), *latch = l->getLoopLatch(), *head = l->getHeader();
         if (!before || !latch || l->getExitingBlock() != latch)
            continue;
         BranchInst *branch = dyn_cast<BranchInst>(latch->getTerminator());
         ICmpInst *test = branch && branch->isConditional() ? dyn_cast<ICmpInst>(branch->getCondition()) : nullptr;
         if (!test || !test->getOperand(0)->getType()->isIntegerTy(32) ||
             (!differs_between_threads(se.getSCEV(test->getOperand(0))) && !differs_between_threads(se.getSCEV(test->getOperand(1)))))
            continue;
         const SCEV *turns = se.getBackedgeTakenCount(l);      /* without the first */
         if (isa<SCEVCouldNotCompute>(turns) || !turns->getType()->isIntegerTy(32) || differs_between_threads(turns))
            continue;
         SCEVExpander expander(se, "turns");
         if (!expander.isSafeToExpandAt(turns, before->getTerminator()))
            continue;
         Value *last = expander.expandCodeFor(turns, turns->getType(), before->getTerminator());
         IRBuilder<> b(head, head->begin());
         PHINode *turn = b.CreatePHI(last->getType(), 2, "turn");
         b.SetInsertPoint(branch);
         Value *next = b.CreateAdd(turn, b.getInt32(1), "turn.next");
         turn->addIncoming(b.getInt32(0), before);
         turn->addIncoming(next, latch);
         branch->setCondition(branch->getSuccessor(0) == head ? b.CreateICmpNE(turn, last) : b.CreateICmpEQ(turn, last));
         RecursivelyDeleteTriviallyDeadInstructions(test);
         se.forgetLoop(l);
         changed = true;
      }
      return changed ? PreservedAnalyses::none() : PreservedAnalyses::all();
   }
};

/* LLVM turns "for (i = 0; i < n; i++) t += i * s" into a product of 33 bits, and there are no such registers. Integers of
 * 33 to 63 bits become 64 bits wide here. Their upper bits are kept zero, so that comparisons, shifts to the right and
 * divisions see the same number as before. */
struct WidenIntegersPass : PassInfoMixin<WidenIntegersPass> {
   static bool odd(const Type *t)
   {
      const unsigned bits = t->getScalarSizeInBits();
      return t->isIntOrIntVectorTy() && bits > 32 && bits < 64;
   }
   static Type *wide(Type *t) { return odd(t) ? t->getWithNewBitWidth(64) : t; }

   static bool can(const Instruction &i)
   {
      if (isa<PHINode>(i) || isa<SelectInst>(i) || isa<ICmpInst>(i) || isa<FreezeInst>(i) || isa<ZExtInst>(i) ||
          isa<SExtInst>(i) || isa<TruncInst>(i))
         return true;
      return isa<BinaryOperator>(i) && i.getType()->isIntOrIntVectorTy();
   }

   PreservedAnalyses run(Function &f, FunctionAnalysisManager &)
   {
      SmallVector<Instruction *, 16> work;
      for (BasicBlock *block : ReversePostOrderTraversal<Function *>(&f)) for (Instruction &i : *block) {
         const bool here = odd(i.getType()) || any_of(i.operands(), [](const Use &u) { return odd(u->getType()); });
         if (!here)
            continue;
         const bool unknown = any_of(i.operands(), [](const Use &u) {
            return odd(u->getType()) && (isa<Argument>(u) || isa<ConstantExpr>(u));
         });
         if (unknown || !can(i))
            return PreservedAnalyses::all();
         work.push_back(&i);
      }
      if (work.empty())
         return PreservedAnalyses::all();

      DenseMap<Value *, Value *> now;
      /* first a place for every value, because a phi can name one that comes later */
      for (Instruction *i : work)
         if (odd(i->getType()))
            now[i] = new FreezeInst(PoisonValue::get(wide(i->getType())), "", i->getIterator());
      const DataLayout &layout = f.getDataLayout();
      const auto get = [&](Value *v) -> Value * {
         if (!odd(v->getType()))
            return v;
         if (Constant *k = dyn_cast<Constant>(v))
            return ConstantFoldCastOperand(Instruction::ZExt, k, wide(k->getType()), layout);
         return now.lookup(v);
      };
      for (Instruction *i : work) {
         IRBuilder<> b(i);
         const unsigned bits = i->getType()->getScalarSizeInBits();
         Type *const to = wide(i->getType());
         const auto keep = [&](Value *v) { return b.CreateAnd(v, ConstantInt::get(v->getType(), maskTrailingOnes<uint64_t>(bits))); };
         /* the number that an operand stands for with a sign */
         const auto with_sign = [&](Value *v) {
            const unsigned up = 64 - v->getType()->getScalarSizeInBits();
            return b.CreateAShr(b.CreateShl(get(v), up), up);
         };
         Value *v;
         if (PHINode *phi = dyn_cast<PHINode>(i)) {
            PHINode *p = b.CreatePHI(to, phi->getNumIncomingValues());
            for (unsigned n = 0; n < phi->getNumIncomingValues(); n++)
               p->addIncoming(get(phi->getIncomingValue(n)), phi->getIncomingBlock(n));
            v = p;
         } else if (SelectInst *s = dyn_cast<SelectInst>(i)) {
            v = b.CreateSelect(s->getCondition(), get(s->getTrueValue()), get(s->getFalseValue()));
         } else if (ICmpInst *c = dyn_cast<ICmpInst>(i)) {
            Value *x = c->getOperand(0), *y = c->getOperand(1);
            v = b.CreateICmp(c->getPredicate(), c->isSigned() ? with_sign(x) : get(x), c->isSigned() ? with_sign(y) : get(y));
         } else if (isa<FreezeInst>(i)) {
            v = keep(b.CreateFreeze(get(i->getOperand(0))));
         } else if (isa<ZExtInst>(i)) {
            v = b.CreateZExtOrTrunc(get(i->getOperand(0)), to);
         } else if (isa<SExtInst>(i)) {
            Value *x = i->getOperand(0);
            v = b.CreateSExtOrTrunc(odd(x->getType()) ? with_sign(x) : x, to);
            if (odd(i->getType()))
               v = keep(v);
         } else if (isa<TruncInst>(i)) {
            v = b.CreateTrunc(get(i->getOperand(0)), to);
            if (odd(i->getType()))
               v = keep(v);
         } else {
            const auto op = cast<BinaryOperator>(i)->getOpcode();
            const bool divides = op == Instruction::SDiv || op == Instruction::SRem;
            Value *x = i->getOperand(0), *y = i->getOperand(1);
            v = b.CreateBinOp(op, divides || op == Instruction::AShr ? with_sign(x) : get(x), divides ? with_sign(y) : get(y));
            if (op != Instruction::And && op != Instruction::Or && op != Instruction::Xor && op != Instruction::LShr)
               v = keep(v);
         }
         if (odd(i->getType())) {
            now[i]->replaceAllUsesWith(v);
            cast<Instruction>(now[i])->eraseFromParent();
            now[i] = v;
         } else {
            i->replaceAllUsesWith(v);
         }
      }
      for (Instruction *i : work) {
         i->replaceAllUsesWith(PoisonValue::get(i->getType()));
         i->eraseFromParent();
      }
      return PreservedAnalyses::none();
   }
};

extern "C" int
mf_air_run_cleanup_passes(LLVMModuleRef mod)
{
   Module *m = unwrap(mod);
   if (!m)
      return 0;
   keep_inf_nan_semantics(*m);

   LoopAnalysisManager lam;
   FunctionAnalysisManager fam;
   CGSCCAnalysisManager cgam;
   ModuleAnalysisManager mam;

   /* Analyses the passes below query (what PassBuilder::register*Analyses
    * would register, restricted to the Analysis library). */
   fam.registerPass([] {
      AAManager aa;
      aa.registerFunctionAnalysis<BasicAA>();
      aa.registerFunctionAnalysis<ScopedNoAliasAA>();
      aa.registerFunctionAnalysis<TypeBasedAA>();
      return aa;
   });
   fam.registerPass([] { return BasicAA(); });
   fam.registerPass([] { return ScopedNoAliasAA(); });
   fam.registerPass([] { return TypeBasedAA(); });
   fam.registerPass([] { return AssumptionAnalysis(); });
   fam.registerPass([] { return BlockFrequencyAnalysis(); });
   fam.registerPass([] { return BranchProbabilityAnalysis(); });
   fam.registerPass([] { return CycleAnalysis(); });
   fam.registerPass([] { return DemandedBitsAnalysis(); });
   fam.registerPass([] { return DominatorTreeAnalysis(); });
   fam.registerPass([] { return LastRunTrackingAnalysis(); });
   fam.registerPass([] { return LazyValueAnalysis(); });
   fam.registerPass([] { return LoopAnalysis(); });
   fam.registerPass([] { return MemoryDependenceAnalysis(); });
   fam.registerPass([] { return MemorySSAAnalysis(); });
   fam.registerPass([] { return OptimizationRemarkEmitterAnalysis(); });
   fam.registerPass([] { return PhiValuesAnalysis(); });
   fam.registerPass([] { return PostDominatorTreeAnalysis(); });
   fam.registerPass([] { return ScalarEvolutionAnalysis(); });
   fam.registerPass([] { return ShouldNotRunFunctionPassesAnalysis(); });
   fam.registerPass([] { return TargetIRAnalysis(); });
   fam.registerPass([] { return TargetLibraryAnalysis(); });
   fam.registerPass([] { return PassInstrumentationAnalysis(); });

   mam.registerPass([] { return CallGraphAnalysis(); });
   mam.registerPass([] { return GlobalsAA(); });
   mam.registerPass([] { return InlineAdvisorAnalysis(); });
   mam.registerPass([] { return LazyCallGraphAnalysis(); });
   mam.registerPass([] { return ProfileSummaryAnalysis(); });
   mam.registerPass([] { return PassInstrumentationAnalysis(); });

   cgam.registerPass([] { return PassInstrumentationAnalysis(); });
   lam.registerPass([] { return PassInstrumentationAnalysis(); });

   /* the cross-manager proxies (PassBuilder::crossRegisterProxies) */
   mam.registerPass([&] { return FunctionAnalysisManagerModuleProxy(fam); });
   mam.registerPass([&] { return CGSCCAnalysisManagerModuleProxy(cgam); });
   cgam.registerPass([&] { return ModuleAnalysisManagerCGSCCProxy(mam); });
   fam.registerPass([&] { return CGSCCAnalysisManagerFunctionProxy(cgam); });
   fam.registerPass([&] { return ModuleAnalysisManagerFunctionProxy(mam); });
   fam.registerPass([&] { return LoopAnalysisManagerFunctionProxy(lam); });
   lam.registerPass([&] { return FunctionAnalysisManagerLoopProxy(fam); });
   cgam.registerPass([&] { return FunctionAnalysisManagerCGSCCProxy(); });

   FunctionPassManager fpm;
   fpm.addPass(SROAPass(SROAOptions::PreserveCFG));
   fpm.addPass(EarlyCSEPass(/*UseMemorySSA=*/false));
   fpm.addPass(InstCombinePass());   /* VerifyFixpoint is off by default */
   fpm.addPass(DSEPass());
   fpm.addPass(CountTurnsPass());
   fpm.addPass(LowerSwitchPass());
   fpm.addPass(SimplifyCFGPass());
   fpm.addPass(LowerSwitchPass());
   fpm.addPass(WidenIntegersPass());

   ModulePassManager mpm;
   mpm.addPass(GlobalOptPass());
   mpm.addPass(AlwaysInlinerPass());
   mpm.addPass(createModuleToPostOrderCGSCCPassAdaptor(InlinerPass()));
   mpm.addPass(createModuleToFunctionPassAdaptor(std::move(fpm)));
   mpm.run(*m, mam);
   return 1;
}

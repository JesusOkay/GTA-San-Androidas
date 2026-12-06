#include "compile.hpp"

#include "ir_fixups.hpp"
#include "layout_check.hpp"

#include <llvm/Bitcode/BitcodeReader.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/LegacyPassManager.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Verifier.h>
#include <llvm/IRReader/IRReader.h>
#include <llvm/Linker/Linker.h>
#include <llvm/MC/TargetRegistry.h>
#include <llvm/IR/IntrinsicInst.h>
#include <llvm/Passes/PassBuilder.h>
#include <llvm/Passes/StandardInstrumentations.h>
#include <llvm/Support/CodeGen.h>
#include <llvm/Support/CommandLine.h>
#include <llvm/Support/SourceMgr.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/Support/TargetSelect.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/Target/TargetMachine.h>
#include <llvm/Target/TargetOptions.h>
#include <llvm/TargetParser/Triple.h>

#include <cstdio>
#include <format>
#include <memory>
#include <mutex>

namespace ma::recomp {

namespace {

void configure_llvm_options() {
    static std::once_flag once;
    std::call_once(once, [] {
        const char* argv[] = {"sa-recomp", "-capture-tracking-max-uses-to-explore=100000"};
        llvm::cl::ParseCommandLineOptions(2, argv);
    });
}

std::expected<std::unique_ptr<llvm::Module>, std::string> read_module(const std::filesystem::path& path,
                                                                      llvm::LLVMContext& ctx) {
    llvm::SMDiagnostic diag;
    auto module = llvm::parseIRFile(path.string(), diag, ctx);
    if (!module) {
        std::string text;
        llvm::raw_string_ostream os(text);
        diag.print("sa-recomp", os);
        return std::unexpected(text);
    }
    return module;
}

std::expected<std::unique_ptr<llvm::TargetMachine>, std::string> make_target_machine(Target target, unsigned android_api) {
    static bool initialized = [] {
        llvm::InitializeAllTargets();
        llvm::InitializeAllTargetMCs();
        llvm::InitializeAllAsmPrinters();
        llvm::InitializeAllAsmParsers();
        return true;
    }();
    (void)initialized;
    const TargetInfo& info = target_info(target);
    llvm::Triple triple(target_triple(target, android_api));
    std::string error;
    const llvm::Target* llvm_target = llvm::TargetRegistry::lookupTarget(triple, error);
    if (!llvm_target) {
        return std::unexpected(error);
    }
    llvm::TargetOptions options;
    std::unique_ptr<llvm::TargetMachine> tm(llvm_target->createTargetMachine(
        triple, info.cpu, "", options, llvm::Reloc::PIC_, std::nullopt, llvm::CodeGenOptLevel::Default));
    if (!tm) {
        return std::unexpected(std::format("cannot create {} target machine", target_triple(target, android_api)));
    }
    return tm;
}

std::string join_errors(const std::vector<std::string>& errors) {
    std::string out;
    for (const auto& e : errors) {
        out += "\n  " + e;
    }
    return out;
}

bool uses_constrained_fp(const llvm::Function& fn) {
    for (const auto& bb : fn) {
        for (const auto& inst : bb) {
            if (llvm::isa<llvm::ConstrainedFPIntrinsic>(inst)) {
                return true;
            }
        }
    }
    return false;
}

void internalize_runtime(llvm::Module& module) {
    for (auto& fn : module) {
        if (fn.isDeclaration()) {
            continue;
        }
        llvm::StringRef name = fn.getName();
        if (name.starts_with("__remill_") || name.starts_with("ma_")) {
            fn.setLinkage(llvm::GlobalValue::InternalLinkage);
            fn.removeFnAttr(llvm::Attribute::NoInline);
            fn.removeFnAttr(llvm::Attribute::OptimizeNone);
            fn.addFnAttr(llvm::Attribute::AlwaysInline);
            // guest_intrinsics.c is built with -ffp-model=strict and the
            // runtime's own -target-cpu/-features. LLVM never inlines a
            // strictfp callee into a non-strictfp caller, nor a callee whose
            // features are not a subset of the caller's, alwaysinline or not:
            // every guest load/store stayed an out-of-line call (2.1M call
            // sites, ~17% of the game thread on an Adreno 619 phone). Helpers
            // without constrained FP operations do not need strictfp, and the
            // lifted traces use the target machine's defaults.
            fn.removeFnAttr("target-cpu");
            fn.removeFnAttr("target-features");
            fn.removeFnAttr("tune-cpu");
            if (fn.hasFnAttribute(llvm::Attribute::StrictFP) && !uses_constrained_fp(fn)) {
                fn.removeFnAttr(llvm::Attribute::StrictFP);
                for (auto& bb : fn) {
                    for (auto& inst : bb) {
                        if (auto* call = llvm::dyn_cast<llvm::CallBase>(&inst)) {
                            call->removeFnAttr(llvm::Attribute::StrictFP);
                        }
                    }
                }
            }
        }
    }
    // ma_guest_base is written once by the host before any guest code runs.
    // Without this, every guest access reloads it through the GOT because a
    // guest store (an i8 store) may alias the pointer variable.
    if (auto* base = module.getGlobalVariable("ma_guest_base")) {
        llvm::MDNode* invariant = llvm::MDNode::get(module.getContext(), {});
        for (llvm::User* user : base->users()) {
            if (auto* load = llvm::dyn_cast<llvm::LoadInst>(user)) {
                load->setMetadata(llvm::LLVMContext::MD_invariant_load, invariant);
            }
        }
    }
}

// sub_012cc7d0, the runaway trace of the 1.0 US protection region
// (ROADMAP.md), lifts to 6.9M instructions; even optnone codegen spends hours
// on it. Above `limit` the body is replaced by a hand-off to the interpreter
// (host/src/dispatch.cpp __remill_missing_block), which is correct for calls
// through the dispatcher and for direct tail jumps from other traces alike.
size_t delegate_oversized_traces(llvm::Module& module, size_t limit) {
    if (limit == 0) {
        return 0;
    }
    size_t delegated = 0;
    for (auto& fn : module) {
        if (fn.isDeclaration() || !fn.getName().starts_with("sub_") || fn.arg_size() != 3 ||
            fn.getInstructionCount() <= limit) {
            continue;
        }
        uint32_t pc = 0;
        auto hex = fn.getName().substr(4);
        if (hex.getAsInteger(16, pc)) {
            continue;
        }
        size_t count = fn.getInstructionCount();
        llvm::FunctionType* type = fn.getFunctionType();
        llvm::FunctionCallee missing = module.getOrInsertFunction("__remill_missing_block", type);
        fn.deleteBody();
        fn.setLinkage(llvm::GlobalValue::ExternalLinkage);
        auto* entry = llvm::BasicBlock::Create(module.getContext(), "interpret", &fn);
        llvm::IRBuilder<> b(entry);
        auto* call = b.CreateCall(missing, {fn.getArg(0), llvm::ConstantInt::get(type->getParamType(1), pc), fn.getArg(2)});
        b.CreateRet(call);
        std::fprintf(stderr, "sa-recomp: %s has %zu instructions, delegated to the interpreter\n",
                     fn.getName().str().c_str(), count);
        ++delegated;
    }
    return delegated;
}

size_t skip_optimizing_oversized_traces(llvm::Module& module, size_t max_instructions) {
    size_t skipped = 0;
    for (auto& fn : module) {
        if (fn.isDeclaration() || !fn.getName().starts_with("sub_") || fn.getInstructionCount() <= max_instructions) {
            continue;
        }
        fn.addFnAttr(llvm::Attribute::NoInline);
        fn.addFnAttr(llvm::Attribute::OptimizeNone);
        std::fprintf(stderr, "sa-recomp: %s has %u instructions, compiling without optimization\n",
                     fn.getName().str().c_str(), fn.getInstructionCount());
        ++skipped;
    }
    return skipped;
}

}

std::expected<void, std::string> compile_module(const CompileOptions& options) {
    configure_llvm_options();
    llvm::LLVMContext ctx;
    auto module = read_module(options.input, ctx);
    if (!module) {
        return std::unexpected(module.error());
    }
    auto tm = make_target_machine(options.target, options.android_api);
    if (!tm) {
        return std::unexpected(tm.error());
    }
    llvm::Module& m = **module;
    llvm::DataLayout host_layout = (*tm)->createDataLayout();

    if (auto* state = llvm::StructType::getTypeByName(ctx, "struct.State")) {
        auto report = compare_struct_layout(state, m.getDataLayout(), host_layout);
        if (!report.ok()) {
            return std::unexpected(std::format("{}: State layout differs between i386 and {}:{}",
                                               options.input.string(), target_triple(options.target, options.android_api),
                                               join_errors(report.mismatches)));
        }
    }

    delegate_oversized_traces(m, options.interpret_over);

    std::vector<std::string> errors;
    lower_x86_fp80(m, errors);
    rewrite_x86_inline_asm(m, errors);
    if (!errors.empty()) {
        return std::unexpected(std::format("{}: IR fixups failed:{}", options.input.string(), join_errors(errors)));
    }
    strip_x86_function_attributes(m);
    relax_intrinsic_memory_attributes(m);
    route_mid_hook_bodies(m);
    route_calls_through_dispatch(m);
    allow_trace_inlining(m);
    insert_tso_fences(m, options.tso);

    m.setTargetTriple(llvm::Triple(target_triple(options.target, options.android_api)));
    m.setDataLayout(host_layout);

    if (!options.runtime_bc.empty()) {
        auto runtime = read_module(options.runtime_bc, ctx);
        if (!runtime) {
            return std::unexpected(runtime.error());
        }
        if (llvm::Linker::linkModules(m, std::move(*runtime), llvm::Linker::Flags::LinkOnlyNeeded)) {
            return std::unexpected(std::format("{}: linking guest intrinsics failed", options.input.string()));
        }
        internalize_runtime(m);
    }
    enable_guest_unwinding(m);
    if (auto* state = llvm::StructType::getTypeByName(ctx, "struct.State")) {
        mark_state_noalias(m, host_layout.getTypeAllocSize(state));
    }

    std::string verify_text;
    llvm::raw_string_ostream verify_os(verify_text);
    if (llvm::verifyModule(m, &verify_os)) {
        return std::unexpected(std::format("{}: invalid IR before optimization:\n{}", options.input.string(),
                                           verify_text.substr(0, 4000)));
    }

    skip_optimizing_oversized_traces(m, options.max_optimized_instructions);

    llvm::LoopAnalysisManager lam;
    llvm::FunctionAnalysisManager fam;
    llvm::CGSCCAnalysisManager cam;
    llvm::ModuleAnalysisManager mam;
    llvm::PassInstrumentationCallbacks pic;
    llvm::StandardInstrumentations si(ctx, false);
    si.registerCallbacks(pic, &mam);
    llvm::PassBuilder pb(tm->get(), llvm::PipelineTuningOptions(), std::nullopt, &pic);
    pb.registerModuleAnalyses(mam);
    pb.registerCGSCCAnalyses(cam);
    pb.registerFunctionAnalyses(fam);
    pb.registerLoopAnalyses(lam);
    pb.crossRegisterProxies(lam, fam, cam, mam);
    llvm::OptimizationLevel level = options.opt_level >= 2 ? llvm::OptimizationLevel::O2
                                    : options.opt_level == 1 ? llvm::OptimizationLevel::O1
                                                             : llvm::OptimizationLevel::O0;
    llvm::ModulePassManager mpm = level == llvm::OptimizationLevel::O0
                                      ? pb.buildO0DefaultPipeline(level)
                                      : pb.buildPerModuleDefaultPipeline(level);
    mpm.run(m, mam);
    if (level != llvm::OptimizationLevel::O0) {
        if (auto* state = llvm::StructType::getTypeByName(ctx, "struct.State")) {
            if (promote_state_fields(m, host_layout.getTypeAllocSize(state)) != 0) {
                llvm::ModulePassManager cleanup;
                cleanup.addPass(llvm::createModuleToFunctionPassAdaptor(
                    pb.buildFunctionSimplificationPipeline(level, llvm::ThinOrFullLTOPhase::None)));
                cleanup.run(m, mam);
            }
        }
    }

    std::error_code ec;
    llvm::raw_fd_ostream out(options.output.string(), ec);
    if (ec) {
        return std::unexpected(std::format("cannot write {}: {}", options.output.string(), ec.message()));
    }
    if (options.emit_ir) {
        m.print(out, nullptr);
        return {};
    }
    llvm::legacy::PassManager codegen;
    if ((*tm)->addPassesToEmitFile(codegen, out, nullptr, llvm::CodeGenFileType::ObjectFile)) {
        return std::unexpected(std::format("{} target cannot emit object files",
                                           target_triple(options.target, options.android_api)));
    }
    codegen.run(m);
    return {};
}

}

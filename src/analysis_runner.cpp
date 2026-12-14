#include "check.h"

namespace {

std::string frontendErrors(CXTranslationUnit tu, bool showAll) {
    std::string errors;
    const unsigned count = clang_getNumDiagnostics(tu);
    for (unsigned i = 0; i < count; ++i) {
        CXDiagnostic diagnostic = clang_getDiagnostic(tu, i);
        if (clang_getDiagnosticSeverity(diagnostic) >= CXDiagnostic_Error) {
            errors += cxToString(clang_formatDiagnostic(diagnostic, clang_defaultDiagnosticDisplayOptions()));
            errors += "\n";
        }
        clang_disposeDiagnostic(diagnostic);
        if (!showAll && !errors.empty()) break;
    }
    return errors;
}

} // namespace

AnalysisRunner::AnalysisRunner(const AnalyzerOptions& options)
    : options_(options),
      checks_(CheckRegistry::instance().createEnabledChecks(options.checksFilter)),
      index_(clang_createIndex(0, 0), clang_disposeIndex) {}

bool AnalysisRunner::analyzeFile(const std::string& filePath,
                                 const std::vector<std::string>& clangArgs,
                                 std::vector<Diagnostic>& outDiagnostics,
                                 std::string& errorOut) {
    if (!index_) {
        errorOut = "libclang failed to create CXIndex.";
        return false;
    }

    std::vector<const char*> args;
    args.reserve(clangArgs.size());
    for (const auto& arg : clangArgs) args.push_back(arg.c_str());

    // The index is shared, but each file gets its own AST and check context.
    CXTranslationUnit raw = nullptr;
    CXErrorCode status = clang_parseTranslationUnit2(
        index_.get(), filePath.c_str(), args.data(), static_cast<int>(args.size()),
        nullptr, 0, CXTranslationUnit_KeepGoing, &raw);
    std::unique_ptr<CXTranslationUnitImpl, decltype(&clang_disposeTranslationUnit)>
        tu(raw, clang_disposeTranslationUnit);
    if (status != CXError_Success || !tu) {
        errorOut = "libclang failed to parse '" + filePath + "' (CXErrorCode=" +
                   std::to_string(static_cast<int>(status)) + ").";
        return false;
    }

    // KeepGoing may produce a partial AST even when an include could not be resolved.
    errorOut = frontendErrors(tu.get(), options_.showClangErrors);
    if (options_.failOnClangErrors && !errorOut.empty()) return false;

    CheckContext ctx(tu.get(), options_, outDiagnostics);
    for (const auto& check : checks_) check->run(ctx);
    return true;
}

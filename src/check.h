#pragma once

#include "libclang_api.h"

#include <functional>
#include <memory>
#include <set>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

struct Diagnostic {
    std::string file;
    unsigned line = 0;
    unsigned column = 0;
    std::string code;      // e.g. "CCR001"
    std::string checkName; // e.g. "global-null-check"
    std::string message;
};

struct AnalyzerOptions {
    bool charOnly = false;
    bool checkHeaders = false;
    bool showClangErrors = false;
    bool failOnClangErrors = false;
    std::string checksFilter; // clang-tidy style: e.g. "-*,global-null-check" or "*"
    std::unordered_map<std::string, std::vector<int>> nonNullFunctions;

    static AnalyzerOptions createDefault();
};

// Shared AST helpers and diagnostic sink passed to every Check.
// Each translation unit is parsed ONCE by libclang and shared across all enabled checks.
class CheckContext {
public:
    CheckContext(CXTranslationUnit tu, const AnalyzerOptions& options,
                 std::vector<Diagnostic>& diags);

    CXTranslationUnit tu() const { return tu_; }
    const AnalyzerOptions& options() const { return options_; }

    // Emit a diagnostic (automatically handles --check-headers, NOLINT suppression, and deduplication).
    void emit(CXCursor locCursor, const std::string& code,
              const std::string& checkName, const std::string& message);

    // AST traversal helpers
    std::vector<CXCursor> getChildren(CXCursor parent) const;
    void forEachFunction(const std::function<void(CXCursor funcDecl, CXCursor body)>& fn) const;
    void visitAllCursors(const std::function<void(CXCursor)>& fn) const;

    // Cursor & type inspection helpers
    std::string getSpelling(CXCursor c) const;
    std::string getUSR(CXCursor c) const;
    std::vector<std::string> getTokenSpellings(CXCursor c) const;
    std::vector<unsigned> headerSeparators(CXCursor stmt) const;
    std::string getBinaryOpSpelling(CXCursor binOp) const;
    std::string getUnaryOpSpelling(CXCursor unOp) const;

    bool isExpressionKind(CXCursorKind k) const;
    CXCursor unwrapExpr(CXCursor expr) const;
    bool isPointerType(CXType t) const;
    bool isCharType(CXType t) const;
    bool isNullLiteral(CXCursor expr) const;
    bool isDefinitelyNonNullExpr(CXCursor expr) const;
    bool isFromMainFile(CXCursor c) const;

private:
    CXTranslationUnit tu_;
    const AnalyzerOptions& options_;
    std::vector<Diagnostic>& diags_;
    std::unordered_map<CXFile, std::unordered_map<unsigned, std::string>> comments_;
    std::set<std::tuple<std::string, unsigned, unsigned, std::string>> emittedKeys_;

    bool isLineSuppressed(CXFile file, unsigned line,
                          const std::string& checkName, const std::string& code);
    void walkFunctions(CXCursor cursor,
                       const std::function<void(CXCursor, CXCursor)>& fn) const;
};

// Base class for all static analysis checks.
// To add a new check:
//   1. Create src/checks/my_check.cpp inheriting from Check
//   2. Put REGISTER_CHECK(MyCheck) at the bottom of the file
//   3. Add src/checks/my_check.cpp to CHECK_SOURCES in CMakeLists.txt
class Check {
public:
    virtual ~Check() = default;

    // Unique kebab-case name used in --checks and // NOLINT(name)
    virtual std::string name() const = 0;

    // Diagnostic code shown in Visual Studio Error List (e.g. "CCR001")
    virtual std::string code() const = 0;

    // One-line summary shown by --list-checks
    virtual std::string description() const = 0;

    // Whether the check runs when --checks is not explicitly specified
    virtual bool enabledByDefault() const { return true; }

    // Execute the check against the parsed translation unit
    virtual void run(CheckContext& ctx) = 0;
};

struct CheckDescriptor {
    std::string name;
    std::string code;
    std::string description;
    bool enabledByDefault = true;
    std::function<std::unique_ptr<Check>()> factory;
};

class CheckRegistry {
public:
    static CheckRegistry& instance();

    void registerCheck(CheckDescriptor desc);
    const std::vector<CheckDescriptor>& allChecks() const { return checks_; }

    // Selects checks matching clang-tidy-style comma-separated filter (e.g. "*,-unsafe-*").
    // Empty filter selects all checks with enabledByDefault() == true.
    std::vector<std::unique_ptr<Check>> createEnabledChecks(const std::string& filter) const;

    static bool matchesGlob(const std::string& pattern, const std::string& text);

private:
    std::vector<CheckDescriptor> checks_;
};

template <typename CheckT>
struct CheckRegistrar {
    CheckRegistrar() {
        auto sample = std::make_unique<CheckT>();
        CheckDescriptor desc;
        desc.name = sample->name();
        desc.code = sample->code();
        desc.description = sample->description();
        desc.enabledByDefault = sample->enabledByDefault();
        desc.factory = []() { return std::make_unique<CheckT>(); };
        CheckRegistry::instance().registerCheck(std::move(desc));
    }
};

#define REGISTER_CHECK(CheckClass) \
    namespace { static CheckRegistrar<CheckClass> g_register_##CheckClass; }

// Parses a translation unit once and runs all enabled checks against it.
class AnalysisRunner {
public:
    explicit AnalysisRunner(const AnalyzerOptions& options);

    bool analyzeFile(const std::string& filePath,
                     const std::vector<std::string>& clangArgs,
                     std::vector<Diagnostic>& outDiagnostics,
                     std::string& errorOut);

private:
    AnalyzerOptions options_;
    std::vector<std::unique_ptr<Check>> checks_;
    std::unique_ptr<void, decltype(&clang_disposeIndex)> index_;
};

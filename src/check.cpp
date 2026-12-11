#include "check.h"

#include <algorithm>
#include <fstream>
#include <sstream>

namespace {

std::string trim(const std::string& s) {
    const size_t first = s.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    const size_t last = s.find_last_not_of(" \t\r\n");
    return s.substr(first, last - first + 1);
}

} // namespace

AnalyzerOptions AnalyzerOptions::createDefault() {
    AnalyzerOptions opts;
    auto& fn = opts.nonNullFunctions;

    for (const char* name : {
             "strlen", "strnlen", "wcslen", "wcsnlen", "_mbslen",
             "strdup", "_strdup", "wcsdup", "_wcsdup",
             "atoi", "atol", "atoll", "atof", "_wtoi", "_wtol", "_wtof",
             "strtol", "strtoul", "strtoll", "strtoull", "strtod", "strtof",
             "wcstol", "wcstoul", "wcstod",
             "strchr", "strrchr", "wcschr", "wcsrchr",
             "fopen", "_wfopen", "remove", "puts", "printf", "vprintf",
             "memset", "memchr", "wmemset", "wmemchr",
             "lstrlenA", "lstrlenW", "lstrlen",
         }) {
        fn[name] = {0};
    }

    for (const char* name : {
             "strcmp", "strncmp", "stricmp", "_stricmp", "strnicmp", "_strnicmp",
             "wcscmp", "wcsncmp", "_wcsicmp", "_wcsnicmp",
             "strcpy", "strncpy", "strcat", "strncat",
             "wcscpy", "wcsncpy", "wcscat", "wcsncat",
             "strstr", "wcsstr", "strpbrk", "wcspbrk", "strspn", "strcspn",
             "memcpy", "memmove", "memcmp", "wmemcpy", "wmemmove", "wmemcmp",
             "sscanf", "sprintf", "vsprintf", "fputs", "fputws",
             "fprintf", "vfprintf", "fscanf",
             "lstrcmpA", "lstrcmpW", "lstrcmpiA", "lstrcmpiW",
             "lstrcpyA", "lstrcpyW", "lstrcatA", "lstrcatW",
         }) {
        fn[name] = {0, 1};
    }

    fn["snprintf"] = {2};
    fn["_snprintf"] = {2};
    fn["vsnprintf"] = {2};
    fn["swprintf"] = {2};
    fn["strcpy_s"] = {0};
    fn["memcpy_s"] = {0, 2};

    return opts;
}

// ============================================================================
// CheckContext
// ============================================================================

CheckContext::CheckContext(CXTranslationUnit tu, const AnalyzerOptions& options,
                           std::vector<Diagnostic>& diags)
    : tu_(tu), options_(options), diags_(diags) {}

std::vector<CXCursor> CheckContext::getChildren(CXCursor parent) const {
    std::vector<CXCursor> children;
    clang_visitChildren(
        parent,
        [](CXCursor c, CXCursor, CXClientData data) -> CXChildVisitResult {
            auto* vec = static_cast<std::vector<CXCursor>*>(data);
            vec->push_back(c);
            return CXChildVisit_Continue;
        },
        &children);
    return children;
}

void CheckContext::walkFunctions(CXCursor cursor,
                                 const std::function<void(CXCursor, CXCursor)>& fn) const {
    for (const auto& child : getChildren(cursor)) {
        CXCursorKind k = clang_getCursorKind(child);
        if (k == CXCursor_FunctionDecl || k == CXCursor_CXXMethod ||
            k == CXCursor_Constructor || k == CXCursor_Destructor ||
            k == CXCursor_FunctionTemplate) {
            if (options_.checkHeaders || isFromMainFile(child)) {
                for (const auto& sub : getChildren(child)) {
                    if (clang_getCursorKind(sub) == CXCursor_CompoundStmt) {
                        fn(child, sub);
                    }
                }
            }
        } else {
            walkFunctions(child, fn);
        }
    }
}

void CheckContext::forEachFunction(const std::function<void(CXCursor, CXCursor)>& fn) const {
    walkFunctions(clang_getTranslationUnitCursor(tu_), fn);
}

void CheckContext::visitAllCursors(const std::function<void(CXCursor)>& fn) const {
    struct VisitorState {
        const CheckContext* ctx;
        const std::function<void(CXCursor)>* fn;
    } vs{this, &fn};

    clang_visitChildren(
        clang_getTranslationUnitCursor(tu_),
        [](CXCursor c, CXCursor, CXClientData data) -> CXChildVisitResult {
            auto* s = static_cast<VisitorState*>(data);
            if (!s->ctx->options_.checkHeaders && !s->ctx->isFromMainFile(c)) {
                return CXChildVisit_Continue;
            }
            (*s->fn)(c);
            return CXChildVisit_Recurse;
        },
        &vs);
}

std::string CheckContext::getSpelling(CXCursor c) const {
    return cxToString(clang_getCursorSpelling(c));
}

std::string CheckContext::getUSR(CXCursor c) const {
    return cxToString(clang_getCursorUSR(c));
}

std::vector<std::string> CheckContext::getTokenSpellings(CXCursor c) const {
    std::vector<std::string> out;
    CXSourceRange range = clang_getCursorExtent(c);
    CXToken* tokens = nullptr;
    unsigned count = 0;
    clang_tokenize(tu_, range, &tokens, &count);
    if (tokens && count > 0) {
        out.reserve(count);
        for (unsigned i = 0; i < count; ++i) {
            out.push_back(cxToString(clang_getTokenSpelling(tu_, tokens[i])));
        }
        clang_disposeTokens(tu_, tokens, count);
    }
    return out;
}

std::string CheckContext::getBinaryOpSpelling(CXCursor binOp) const {
    int kind = clang_getCursorBinaryOperatorKind(binOp);
    if (kind > 0) {
        return cxToString(clang_getBinaryOperatorKindSpelling(kind));
    }
    return {};
}

std::string CheckContext::getUnaryOpSpelling(CXCursor unOp) const {
    int kind = clang_getCursorUnaryOperatorKind(unOp);
    if (kind > 0) {
        return cxToString(clang_getUnaryOperatorKindSpelling(kind));
    }
    return {};
}

bool CheckContext::isExpressionKind(CXCursorKind k) const {
    return static_cast<int>(k) >= 100 && static_cast<int>(k) < 200;
}

CXCursor CheckContext::unwrapExpr(CXCursor expr) const {
    for (int depth = 0; depth < 16; ++depth) {
        CXCursorKind k = clang_getCursorKind(expr);
        if (k == CXCursor_ParenExpr || k == CXCursor_UnexposedExpr) {
            auto ch = getChildren(expr);
            if (ch.size() == 1 && isExpressionKind(clang_getCursorKind(ch[0]))) {
                expr = ch[0];
                continue;
            }
        } else if (k == CXCursor_CStyleCastExpr || k == CXCursor_CXXStaticCastExpr ||
                   k == CXCursor_CXXReinterpretCastExpr || k == CXCursor_CXXConstCastExpr ||
                   k == CXCursor_CXXFunctionalCastExpr) {
            auto ch = getChildren(expr);
            if (!ch.empty() && isExpressionKind(clang_getCursorKind(ch.back()))) {
                expr = ch.back();
                continue;
            }
        }
        break;
    }
    return expr;
}

bool CheckContext::isPointerType(CXType t) const {
    return clang_getCanonicalType(t).kind == CXType_Pointer;
}

bool CheckContext::isCharType(CXType t) const {
    CXType canon = clang_getCanonicalType(t);
    switch (canon.kind) {
        case CXType_Char_S:
        case CXType_Char_U:
        case CXType_SChar:
        case CXType_UChar:
        case CXType_WChar:
        case CXType_Char16:
        case CXType_Char32:
            return true;
        default:
            return false;
    }
}

bool CheckContext::isNullLiteral(CXCursor expr) const {
    expr = unwrapExpr(expr);
    CXCursorKind k = clang_getCursorKind(expr);
    if (k == CXCursor_CXXNullPtrLiteralExpr || k == CXCursor_GNUNullExpr) {
        return true;
    }
    if (k == CXCursor_IntegerLiteral) {
        CXEvalResult res = clang_Cursor_Evaluate(expr);
        if (res) {
            bool isZero = (clang_EvalResult_getKind(res) == CXEval_Int &&
                           clang_EvalResult_getAsLongLong(res) == 0);
            clang_EvalResult_dispose(res);
            if (isZero) return true;
        }
    }
    return false;
}

bool CheckContext::isDefinitelyNonNullExpr(CXCursor expr) const {
    expr = unwrapExpr(expr);
    CXCursorKind k = clang_getCursorKind(expr);
    if (k == CXCursor_StringLiteral || k == CXCursor_CXXNewExpr) return true;
    if (k == CXCursor_UnaryOperator && getUnaryOpSpelling(expr) == "&") return true;
    return false;
}

bool CheckContext::isFromMainFile(CXCursor c) const {
    return clang_Location_isFromMainFile(clang_getCursorLocation(c)) != 0;
}

bool CheckContext::isLineSuppressed(const std::string& filePath, unsigned line,
                                    const std::string& checkName, const std::string& code) {
    if (filePath.empty() || line == 0) return false;
    auto it = fileLinesCache_.find(filePath);
    if (it == fileLinesCache_.end()) {
        std::vector<std::string> lines;
        std::ifstream ifs(filePath);
        std::string l;
        while (std::getline(ifs, l)) {
            lines.push_back(std::move(l));
        }
        it = fileLinesCache_.emplace(filePath, std::move(lines)).first;
    }
    const auto& lines = it->second;
    auto hasNoLint = [&](const std::string& s, bool nextLine) {
        std::string tag = nextLine ? "NOLINTNEXTLINE" : "NOLINT";
        size_t pos = s.find(tag);
        if (pos == std::string::npos) return false;
        if (!nextLine && s.compare(pos, 14, "NOLINTNEXTLINE") == 0) return false;
        size_t after = pos + tag.size();
        if (after < s.size() && s[after] == '(') {
            size_t close = s.find(')', after);
            if (close != std::string::npos) {
                std::string inside = s.substr(after + 1, close - after - 1);
                return inside == "*" ||
                       inside.find(checkName) != std::string::npos ||
                       inside.find(code) != std::string::npos;
            }
        }
        return true;
    };

    if (line <= lines.size() && hasNoLint(lines[line - 1], false)) return true;
    if (line >= 2 && (line - 1) <= lines.size() && hasNoLint(lines[line - 2], true)) return true;
    return false;
}

void CheckContext::emit(CXCursor locCursor, const std::string& code,
                        const std::string& checkName, const std::string& message) {
    CXSourceLocation loc = clang_getCursorLocation(locCursor);
    if (!options_.checkHeaders && !clang_Location_isFromMainFile(loc)) {
        return;
    }
    CXFile file = nullptr;
    unsigned line = 0, col = 0, offset = 0;
    clang_getExpansionLocation(loc, &file, &line, &col, &offset);
    std::string fileName = file ? cxToString(clang_getFileName(file)) : "";
    if (fileName.empty() || line == 0) return;

    if (isLineSuppressed(fileName, line, checkName, code)) return;

    auto key = std::make_tuple(fileName, line, col, code);
    if (emittedKeys_.count(key)) return;
    emittedKeys_.insert(key);

    Diagnostic d;
    d.file = fileName;
    d.line = line;
    d.column = col;
    d.code = code;
    d.checkName = checkName;
    d.message = message;
    diags_.push_back(std::move(d));
}

// ============================================================================
// CheckRegistry
// ============================================================================

CheckRegistry& CheckRegistry::instance() {
    static CheckRegistry reg;
    return reg;
}

void CheckRegistry::registerCheck(CheckDescriptor desc) {
    checks_.push_back(std::move(desc));
    std::sort(checks_.begin(), checks_.end(),
              [](const CheckDescriptor& a, const CheckDescriptor& b) {
                  return a.name < b.name;
              });
}

bool CheckRegistry::matchesGlob(const std::string& pattern, const std::string& text) {
    size_t p = 0, t = 0;
    size_t starIdx = std::string::npos;
    size_t matchIdx = 0;
    while (t < text.size()) {
        if (p < pattern.size() && (pattern[p] == '?' || pattern[p] == text[t])) {
            ++p;
            ++t;
        } else if (p < pattern.size() && pattern[p] == '*') {
            starIdx = p++;
            matchIdx = t;
        } else if (starIdx != std::string::npos) {
            p = starIdx + 1;
            t = ++matchIdx;
        } else {
            return false;
        }
    }
    while (p < pattern.size() && pattern[p] == '*') ++p;
    return p == pattern.size();
}

std::vector<std::unique_ptr<Check>> CheckRegistry::createEnabledChecks(const std::string& filter) const {
    std::vector<bool> enabled(checks_.size(), false);
    for (size_t i = 0; i < checks_.size(); ++i) {
        enabled[i] = checks_[i].enabledByDefault;
    }

    if (!filter.empty()) {
        std::stringstream ss(filter);
        std::string item;
        while (std::getline(ss, item, ',')) {
            item = trim(item);
            if (item.empty()) continue;
            bool disable = false;
            if (item[0] == '-') {
                disable = true;
                item.erase(0, 1);
            }
            for (size_t i = 0; i < checks_.size(); ++i) {
                if (matchesGlob(item, checks_[i].name) || matchesGlob(item, checks_[i].code)) {
                    enabled[i] = !disable;
                }
            }
        }
    }

    std::vector<std::unique_ptr<Check>> result;
    for (size_t i = 0; i < checks_.size(); ++i) {
        if (enabled[i]) {
            result.push_back(checks_[i].factory());
        }
    }
    return result;
}

// ============================================================================
// AnalysisRunner
// ============================================================================

AnalysisRunner::AnalysisRunner(const AnalyzerOptions& options)
    : options_(options),
      checks_(CheckRegistry::instance().createEnabledChecks(options.checksFilter)) {}

bool AnalysisRunner::analyzeFile(const std::string& filePath,
                                 const std::vector<std::string>& clangArgs,
                                 std::vector<Diagnostic>& outDiagnostics,
                                 std::string& errorOut) {
    CXIndex index = clang_createIndex(0, options_.showClangErrors ? 1 : 0);
    if (!index) {
        errorOut = "libclang failed to create CXIndex.";
        return false;
    }

    std::vector<const char*> cArgs;
    cArgs.reserve(clangArgs.size());
    for (const auto& a : clangArgs) {
        cArgs.push_back(a.c_str());
    }

    CXTranslationUnit tu = nullptr;
    CXErrorCode err = clang_parseTranslationUnit2(
        index,
        filePath.c_str(),
        cArgs.data(),
        static_cast<int>(cArgs.size()),
        nullptr,
        0,
        CXTranslationUnit_KeepGoing,
        &tu);

    if (err != CXError_Success || !tu) {
        clang_disposeIndex(index);
        errorOut = "libclang failed to parse '" + filePath + "' (CXErrorCode=" +
                   std::to_string(static_cast<int>(err)) + ").";
        return false;
    }

    if (options_.showClangErrors) {
        unsigned nDiags = clang_getNumDiagnostics(tu);
        unsigned dispOpts = clang_defaultDiagnosticDisplayOptions();
        for (unsigned i = 0; i < nDiags; ++i) {
            CXDiagnostic d = clang_getDiagnostic(tu, i);
            if (clang_getDiagnosticSeverity(d) >= CXDiagnostic_Error) {
                errorOut += cxToString(clang_formatDiagnostic(d, dispOpts)) + "\n";
            }
            clang_disposeDiagnostic(d);
        }
    }

    CheckContext ctx(tu, options_, outDiagnostics);
    for (const auto& check : checks_) {
        check->run(ctx);
    }

    clang_disposeTranslationUnit(tu);
    clang_disposeIndex(index);
    return true;
}

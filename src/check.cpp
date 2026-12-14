#include "check.h"

#include <algorithm>
#include <cctype>
#include <string_view>
#include <sstream>

namespace {

std::string trim(const std::string& s) {
    const size_t first = s.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    const size_t last = s.find_last_not_of(" \t\r\n");
    return s.substr(first, last - first + 1);
}

// A macro defined in a header can expand at a call site in the main file.
// Classify it using the same physical location used to emit diagnostics.
CXSourceLocation expansionLocation(CXTranslationUnit tu, CXCursor cursor) {
    auto loc = clang_getCursorLocation(cursor);
    CXFile file = nullptr;
    unsigned offset = 0;
    clang_getExpansionLocation(loc, &file, nullptr, nullptr, &offset);
    return file ? clang_getLocationForOffset(tu, file, offset) : loc;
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
        if (clang_Location_isInSystemHeader(expansionLocation(tu_, child))) continue;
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
            const auto loc = expansionLocation(s->ctx->tu_, c);
            if (clang_Location_isInSystemHeader(loc) ||
                (!s->ctx->options_.checkHeaders && !clang_Location_isFromMainFile(loc))) {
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
    return clang_Location_isFromMainFile(expansionLocation(tu_, c)) != 0;
}

// Only comment tokens can suppress diagnostics. Cache by physical source line.
bool CheckContext::isLineSuppressed(CXFile file, unsigned line,
                                    const std::string& checkName, const std::string& code) {
    auto [it, inserted] = comments_.try_emplace(file);
    auto& comments = it->second;
    if (inserted) {
        size_t size = 0;
        const char* text = clang_getFileContents(tu_, file, &size);
        if (!text || std::string_view(text, size).find("NOLINT") == std::string_view::npos)
            return false;
        auto range = clang_getRange(clang_getLocationForOffset(tu_, file, 0),
                                    clang_getLocationForOffset(tu_, file, static_cast<unsigned>(size)));
        CXToken* tokens = nullptr;
        unsigned count = 0;
        clang_tokenize(tu_, range, &tokens, &count);
        for (unsigned i = 0; i < count; ++i) {
            if (clang_getTokenKind(tokens[i]) != CXToken_Comment) continue;
            unsigned row = 0;
            clang_getSpellingLocation(clang_getTokenLocation(tu_, tokens[i]), nullptr, &row, nullptr, nullptr);
            std::istringstream lines(cxToString(clang_getTokenSpelling(tu_, tokens[i])));
            std::string part;
            while (std::getline(lines, part)) {
                if (part.find("NOLINT") != std::string::npos) comments[row] += " " + part;
                ++row;
            }
        }
        if (tokens) clang_disposeTokens(tu_, tokens, count);
    }

    auto matches = [&](unsigned row, const std::string& tag) {
        auto found = comments.find(row);
        if (found == comments.end()) return false;
        const auto& text = found->second;
        auto word = [](unsigned char c) { return std::isalnum(c) || c == '_'; };
        for (size_t pos = text.find(tag); pos != std::string::npos; pos = text.find(tag, pos + 1)) {
            size_t end = pos + tag.size();
            if ((pos && word(text[pos - 1])) || (end < text.size() && word(text[end]))) continue;
            if (end == text.size() || text[end] != '(') return true;
            size_t close = text.find(')', end);
            if (close == std::string::npos) continue;
            std::istringstream names(text.substr(end + 1, close - end - 1));
            std::string name;
            while (std::getline(names, name, ',')) {
                name = trim(name);
                if (name == "*" || name == code || name == checkName) return true;
            }
        }
        return false;
    };
    return matches(line, "NOLINT") || matches(line - 1, "NOLINTNEXTLINE");
}

// libclang omits empty for-loop clauses from its child list.
std::vector<unsigned> CheckContext::headerSeparators(CXCursor stmt) const {
    std::vector<unsigned> offsets;
    CXToken* tokens = nullptr;
    unsigned count = 0;
    clang_tokenize(tu_, clang_getCursorExtent(stmt), &tokens, &count);
    int depth = 0;
    for (unsigned i = 0; i < count; ++i) {
        auto token = cxToString(clang_getTokenSpelling(tu_, tokens[i]));
        if (token == "(" || token == "{" || token == "[") ++depth;
        else if (token == ")" || token == "}" || token == "]") {
            if (--depth == 0) break;
        } else if (token == ";" && depth == 1) {
            unsigned offset = 0;
            clang_getExpansionLocation(clang_getTokenLocation(tu_, tokens[i]), nullptr, nullptr, nullptr, &offset);
            offsets.push_back(offset);
        }
    }
    if (tokens) clang_disposeTokens(tu_, tokens, count);
    return offsets;
}

void CheckContext::emit(CXCursor locCursor, const std::string& code,
                        const std::string& checkName, const std::string& message) {
    CXSourceLocation loc = expansionLocation(tu_, locCursor);
    if (clang_Location_isInSystemHeader(loc) || (!options_.checkHeaders && !clang_Location_isFromMainFile(loc))) {
        return;
    }
    CXFile file = nullptr;
    unsigned line = 0, col = 0, offset = 0;
    clang_getExpansionLocation(loc, &file, &line, &col, &offset);
    std::string fileName = file ? cxToString(clang_getFileName(file)) : "";
    if (fileName.empty() || line == 0) return;

    if (isLineSuppressed(file, line, checkName, code)) return;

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

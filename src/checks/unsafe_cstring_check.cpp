#include "check.h"

#include <unordered_map>

// Example of a compact custom check (~35 lines).
// Opt-in by default; enable with: --checks=unsafe-c-string-api  or  --checks=*

namespace {

class UnsafeCStringCheck final : public Check {
public:
    std::string name() const override { return "unsafe-c-string-api"; }
    std::string code() const override { return "CCR002"; }
    std::string description() const override {
        return "Flag unbounded C string functions (strcpy, strcat, sprintf, gets, etc.) in favor of bounded alternatives";
    }
    bool enabledByDefault() const override { return false; }

    void run(CheckContext& ctx) override {
        static const std::unordered_map<std::string, std::string> kReplacements = {
            {"strcpy",   "strcpy_s or strncpy"},
            {"strcat",   "strcat_s or strncat"},
            {"sprintf",  "snprintf or sprintf_s"},
            {"vsprintf", "vsnprintf or vsprintf_s"},
            {"gets",     "fgets or gets_s"},
            {"wcscpy",   "wcscpy_s or wcsncpy"},
            {"wcscat",   "wcscat_s or wcsncat"},
        };

        ctx.visitAllCursors([&](CXCursor c) {
            if (clang_getCursorKind(c) != CXCursor_CallExpr) return;
            CXCursor callee = clang_getCursorReferenced(c);
            if (clang_Cursor_isNull(callee)) return;

            std::string fnName = ctx.getSpelling(callee);
            auto it = kReplacements.find(fnName);
            if (it != kReplacements.end()) {
                ctx.emit(c, code(), name(),
                         "unbounded C string function '" + fnName + "' called; prefer " + it->second);
            }
        });
    }
};

} // namespace

REGISTER_CHECK(UnsafeCStringCheck)

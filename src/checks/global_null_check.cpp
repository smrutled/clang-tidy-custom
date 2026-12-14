#include "check.h"

#include <string>
#include <unordered_map>
#include <unordered_set>

namespace {

constexpr const char* kCheckName = "global-null-check";
constexpr const char* kCheckCode = "CCR001";

struct TrackedVar {
    std::string usr;
    std::string name;
    std::string originGlobalName;
    bool isAlias = false;
};

struct FlowState {
    std::unordered_set<std::string> nonNull;
    std::unordered_map<std::string, std::string> localAliases;

    void markNonNull(const std::string& usr) { nonNull.insert(usr); }
    void markNullable(const std::string& usr) { nonNull.erase(usr); }
    bool isNonNull(const std::string& usr) const { return nonNull.count(usr) > 0; }
};

// A pointer is safe only on every path. A possible global alias on either path matters.
FlowState mergePaths(const FlowState& a, const FlowState& b) {
    FlowState out;
    for (const auto& u : a.nonNull) {
        if (b.nonNull.count(u)) out.nonNull.insert(u);
    }
    out.localAliases = a.localAliases;
    for (const auto& kv : b.localAliases) {
        out.localAliases.emplace(kv.first, kv.second);
    }
    return out;
}

struct CondFacts {
    std::unordered_set<std::string> nonNullWhenTrue;
    std::unordered_set<std::string> nonNullWhenFalse;
};

class GlobalNullCheckImpl {
public:
    explicit GlobalNullCheckImpl(CheckContext& ctx) : ctx_(ctx) {}

    void run() {
        ctx_.forEachFunction([this](CXCursor, CXCursor body) {
            FlowState state;
            visitStmt(body, state);
        });
    }

private:
    CheckContext& ctx_;

    bool isMatchingPointerType(CXType t) const {
        CXType canon = clang_getCanonicalType(t);
        if (canon.kind != CXType_Pointer) return false;
        if (ctx_.options().charOnly) {
            return ctx_.isCharType(clang_getPointeeType(canon));
        }
        return true;
    }

    bool isConstNonNullGlobal(CXCursor varDecl) const {
        CXType canon = clang_getCanonicalType(clang_getCursorType(varDecl));
        if (!clang_isConstQualifiedType(canon)) return false;

        CXCursor def = clang_getCursorDefinition(varDecl);
        CXCursor target = (!clang_Cursor_isNull(def)) ? def : varDecl;
        for (const auto& child : ctx_.getChildren(target)) {
            if (ctx_.isExpressionKind(clang_getCursorKind(child)) &&
                ctx_.isDefinitelyNonNullExpr(child)) {
                return true;
            }
        }
        return false;
    }

    bool isTrackedGlobalVarDecl(CXCursor ref) const {
        if (clang_Cursor_isNull(ref)) return false;
        if (clang_getCursorKind(ref) != CXCursor_VarDecl) return false;
        if (clang_Cursor_hasVarDeclGlobalStorage(ref) == 0) return false;
        if (!isMatchingPointerType(clang_getCursorType(ref))) return false;
        if (isConstNonNullGlobal(ref)) return false;
        return true;
    }

    bool resolveTrackedVar(CXCursor expr, const FlowState& state, TrackedVar& out) const {
        expr = ctx_.unwrapExpr(expr);
        if (clang_getCursorKind(expr) != CXCursor_DeclRefExpr) return false;
        CXCursor ref = clang_getCursorReferenced(expr);
        if (clang_Cursor_isNull(ref) || clang_getCursorKind(ref) != CXCursor_VarDecl) return false;

        std::string usr = ctx_.getUSR(ref);
        if (usr.empty()) return false;

        if (isTrackedGlobalVarDecl(ref)) {
            out.usr = usr;
            out.name = ctx_.getSpelling(ref);
            out.originGlobalName.clear();
            out.isAlias = false;
            return true;
        }

        auto it = state.localAliases.find(usr);
        if (it != state.localAliases.end()) {
            out.usr = usr;
            out.name = ctx_.getSpelling(ref);
            out.originGlobalName = it->second;
            out.isAlias = true;
            return true;
        }

        return false;
    }

    void reportUncheckedUse(CXCursor site, const TrackedVar& var, const std::string& context) {
        std::string subject = var.isAlias
            ? ("local pointer '" + var.name + "' (aliased from global '" + var.originGlobalName + "')")
            : ("global pointer '" + var.name + "'");
        ctx_.emit(site, kCheckCode, kCheckName,
                  subject + " " + context + " without a preceding null check");
    }

    bool isAbortingCallName(const std::string& name) const {
        return name == "_wassert" || name == "__assert_fail" || name == "__assert" ||
               name == "abort" || name == "exit" || name == "_exit" || name == "_Exit" ||
               name == "quick_exit" || name == "terminate" || name == "_CrtDbgReport" ||
               name == "_CrtDbgReportW" || name == "__fastfail";
    }

    bool exprContainsAbortingCall(CXCursor expr) const {
        if (clang_getCursorKind(expr) == CXCursor_CallExpr) {
            CXCursor callee = clang_getCursorReferenced(expr);
            if (!clang_Cursor_isNull(callee) && isAbortingCallName(ctx_.getSpelling(callee))) {
                return true;
            }
        }
        for (const auto& c : ctx_.getChildren(expr)) {
            if (exprContainsAbortingCall(c)) return true;
        }
        return false;
    }

    bool stmtUnconditionallyExits(CXCursor stmt) const {
        CXCursorKind k = clang_getCursorKind(stmt);
        if (k == CXCursor_ReturnStmt || k == CXCursor_BreakStmt ||
            k == CXCursor_ContinueStmt || k == CXCursor_GotoStmt ||
            k == CXCursor_CXXThrowExpr) {
            return true;
        }
        if (k == CXCursor_CallExpr) {
            CXCursor callee = clang_getCursorReferenced(stmt);
            if (!clang_Cursor_isNull(callee) && isAbortingCallName(ctx_.getSpelling(callee))) {
                return true;
            }
        }
        if (k == CXCursor_CompoundStmt) {
            for (const auto& s : ctx_.getChildren(stmt)) {
                if (stmtUnconditionallyExits(s)) return true;
            }
            return false;
        }
        if (k == CXCursor_IfStmt) {
            auto ch = ctx_.getChildren(stmt);
            if (ch.size() >= 3 && !ctx_.isExpressionKind(clang_getCursorKind(ch.back()))) {
                return stmtUnconditionallyExits(ch[ch.size() - 2]) &&
                       stmtUnconditionallyExits(ch[ch.size() - 1]);
            }
        }
        if (k == CXCursor_UnexposedExpr || k == CXCursor_ParenExpr) {
            auto ch = ctx_.getChildren(stmt);
            if (ch.size() == 1) return stmtUnconditionallyExits(ch[0]);
        }
        return false;
    }

    CondFacts extractConditions(CXCursor expr, const FlowState& state) const {
        CondFacts facts;
        expr = ctx_.unwrapExpr(expr);
        CXCursorKind k = clang_getCursorKind(expr);

        TrackedVar tv;
        if (resolveTrackedVar(expr, state, tv)) {
            facts.nonNullWhenTrue.insert(tv.usr);
            return facts;
        }

        if (k == CXCursor_VarDecl) {
            std::string usr = ctx_.getUSR(expr);
            if (!usr.empty() && ctx_.isPointerType(clang_getCursorType(expr))) {
                facts.nonNullWhenTrue.insert(usr);
                for (const auto& c : ctx_.getChildren(expr)) {
                    if (ctx_.isExpressionKind(clang_getCursorKind(c))) {
                        TrackedVar initVar;
                        if (resolveTrackedVar(c, state, initVar)) {
                            facts.nonNullWhenTrue.insert(initVar.usr);
                        }
                    }
                }
            }
            return facts;
        }

        if (k == CXCursor_UnaryOperator && ctx_.getUnaryOpSpelling(expr) == "!") {
            auto ch = ctx_.getChildren(expr);
            if (!ch.empty()) {
                CondFacts inner = extractConditions(ch[0], state);
                facts.nonNullWhenTrue = std::move(inner.nonNullWhenFalse);
                facts.nonNullWhenFalse = std::move(inner.nonNullWhenTrue);
            }
            return facts;
        }

        if (k == CXCursor_BinaryOperator) {
            std::string op = ctx_.getBinaryOpSpelling(expr);
            auto ch = ctx_.getChildren(expr);
            if (ch.size() == 2) {
                if (op == "!=" || op == "==") {
                    TrackedVar lhsVar, rhsVar;
                    bool lhsIsTracked = resolveTrackedVar(ch[0], state, lhsVar);
                    bool rhsIsTracked = resolveTrackedVar(ch[1], state, rhsVar);
                    bool lhsIsNull = ctx_.isNullLiteral(ch[0]);
                    bool rhsIsNull = ctx_.isNullLiteral(ch[1]);

                    if (lhsIsTracked && rhsIsNull) {
                        if (op == "!=") facts.nonNullWhenTrue.insert(lhsVar.usr);
                        else facts.nonNullWhenFalse.insert(lhsVar.usr);
                    } else if (rhsIsTracked && lhsIsNull) {
                        if (op == "!=") facts.nonNullWhenTrue.insert(rhsVar.usr);
                        else facts.nonNullWhenFalse.insert(rhsVar.usr);
                    }
                } else if (op == "&&") {
                    CondFacts lf = extractConditions(ch[0], state);
                    FlowState rhsState = state;
                    for (const auto& u : lf.nonNullWhenTrue) rhsState.markNonNull(u);
                    CondFacts rf = extractConditions(ch[1], rhsState);
                    facts.nonNullWhenTrue = lf.nonNullWhenTrue;
                    facts.nonNullWhenTrue.insert(rf.nonNullWhenTrue.begin(), rf.nonNullWhenTrue.end());
                    for (const auto& u : lf.nonNullWhenFalse) {
                        if (rf.nonNullWhenFalse.count(u)) facts.nonNullWhenFalse.insert(u);
                    }
                } else if (op == "||") {
                    CondFacts lf = extractConditions(ch[0], state);
                    FlowState rhsState = state;
                    for (const auto& u : lf.nonNullWhenFalse) rhsState.markNonNull(u);
                    CondFacts rf = extractConditions(ch[1], rhsState);
                    facts.nonNullWhenFalse = lf.nonNullWhenFalse;
                    facts.nonNullWhenFalse.insert(rf.nonNullWhenFalse.begin(), rf.nonNullWhenFalse.end());
                    for (const auto& u : lf.nonNullWhenTrue) {
                        if (rf.nonNullWhenTrue.count(u)) facts.nonNullWhenTrue.insert(u);
                    }
                } else if (op == "=") {
                    TrackedVar lhsVar;
                    if (resolveTrackedVar(ch[0], state, lhsVar)) {
                        facts.nonNullWhenTrue.insert(lhsVar.usr);
                    }
                }
            }
        }

        return facts;
    }

    void checkUseOfExprAsNonNull(CXCursor argExpr,
                                 const FlowState& state, const std::string& context) {
        TrackedVar tv;
        if (resolveTrackedVar(argExpr, state, tv) && !state.isNonNull(tv.usr)) {
            reportUncheckedUse(argExpr, tv, context);
        }
    }

    void visitVarDeclInit(CXCursor varDecl, FlowState& state) {
        CXCursor initExpr{};
        bool hasInit = false;
        for (const auto& c : ctx_.getChildren(varDecl)) {
            if (ctx_.isExpressionKind(clang_getCursorKind(c))) {
                initExpr = c;
                hasInit = true;
                visitExpr(c, state);
            }
        }

        if (hasInit && clang_Cursor_hasVarDeclGlobalStorage(varDecl) == 0 &&
            isMatchingPointerType(clang_getCursorType(varDecl))) {
            std::string localUsr = ctx_.getUSR(varDecl);
            if (!localUsr.empty()) {
                TrackedVar rhsVar;
                if (resolveTrackedVar(initExpr, state, rhsVar)) {
                    state.localAliases[localUsr] = rhsVar.isAlias ? rhsVar.originGlobalName : rhsVar.name;
                    if (state.isNonNull(rhsVar.usr)) state.markNonNull(localUsr);
                    else state.markNullable(localUsr);
                }
            }
        }
    }

    void visitIfStmt(CXCursor ifStmt, FlowState& state) {
        auto ch = ctx_.getChildren(ifStmt);
        if (ch.size() < 2) return;

        size_t idx = 0;
        if (ch.size() >= 3 &&
            (clang_getCursorKind(ch[0]) == CXCursor_DeclStmt || clang_getCursorKind(ch[0]) == CXCursor_VarDecl) &&
            ctx_.isExpressionKind(clang_getCursorKind(ch[1]))) {
            if (clang_getCursorKind(ch[0]) == CXCursor_VarDecl) visitVarDeclInit(ch[0], state);
            else visitStmt(ch[0], state);
            idx = 1;
        } else if (ch.size() == 4 || (ch.size() == 3 && !ctx_.headerSeparators(ifStmt).empty())) {
            visitStmt(ch[0], state);
            idx = 1;
        }

        CXCursor cond = ch[idx];
        CXCursor thenStmt = ch[idx + 1];
        bool hasElse = (idx + 2 < ch.size());
        CXCursor elseStmt = hasElse ? ch[idx + 2] : CXCursor{};

        if (clang_getCursorKind(cond) == CXCursor_VarDecl) visitVarDeclInit(cond, state);
        else visitExpr(cond, state);

        CondFacts facts = extractConditions(cond, state);

        FlowState thenState = state;
        for (const auto& u : facts.nonNullWhenTrue) thenState.markNonNull(u);
        visitStmt(thenStmt, thenState);

        FlowState elseState = state;
        for (const auto& u : facts.nonNullWhenFalse) elseState.markNonNull(u);
        if (hasElse) visitStmt(elseStmt, elseState);

        bool thenExits = stmtUnconditionallyExits(thenStmt);
        bool elseExits = hasElse && stmtUnconditionallyExits(elseStmt);

        if (thenExits && !elseExits) {
            state = std::move(elseState);
        } else if (!thenExits && elseExits) {
            state = std::move(thenState);
        } else if (!thenExits && !elseExits) {
            state = mergePaths(thenState, elseState);
        }
    }

    void visitStmt(CXCursor stmt, FlowState& state) {
        CXCursorKind k = clang_getCursorKind(stmt);
        switch (k) {
            case CXCursor_CompoundStmt:
                for (const auto& child : ctx_.getChildren(stmt)) visitStmt(child, state);
                return;
            case CXCursor_DeclStmt:
                for (const auto& child : ctx_.getChildren(stmt)) {
                    if (clang_getCursorKind(child) == CXCursor_VarDecl) visitVarDeclInit(child, state);
                    else visitStmt(child, state);
                }
                return;
            case CXCursor_IfStmt:
                visitIfStmt(stmt, state);
                return;
            case CXCursor_WhileStmt: {
                auto ch = ctx_.getChildren(stmt);
                if (ch.size() >= 2) {
                    if (clang_getCursorKind(ch.front()) == CXCursor_VarDecl)
                        visitVarDeclInit(ch.front(), state);
                    CXCursor cond = ch[ch.size() - 2];
                    visitExpr(cond, state);
                    CondFacts facts = extractConditions(cond, state);
                    FlowState bodyState = state;
                    for (const auto& u : facts.nonNullWhenTrue) bodyState.markNonNull(u);
                    visitStmt(ch.back(), bodyState);
                    state = mergePaths(state, bodyState);
                }
                return;
            }
            case CXCursor_DoStmt: {
                auto ch = ctx_.getChildren(stmt);
                if (ch.size() >= 2) {
                    FlowState bodyState = state;
                    visitStmt(ch[0], bodyState);
                    visitExpr(ch[1], bodyState);
                    state = mergePaths(state, bodyState);
                }
                return;
            }
            case CXCursor_ForStmt: {
                auto ch = ctx_.getChildren(stmt);
                if (ch.empty()) return;
                const auto separators = ctx_.headerSeparators(stmt);
                size_t i = 0;
                auto before = [&](unsigned separator) {
                    if (i + 1 >= ch.size()) return false;
                    unsigned offset = 0;
                    clang_getExpansionLocation(clang_getCursorLocation(ch[i]), nullptr, nullptr, nullptr, &offset);
                    return offset < separator;
                };
                CondFacts facts;
                if (separators.size() == 2) {
                    while (before(separators[0])) visitStmt(ch[i++], state);
                    while (before(separators[1])) {
                        visitStmt(ch[i], state);
                        facts = extractConditions(ch[i++], state);
                    }
                }
                FlowState loopState = state;
                for (const auto& u : facts.nonNullWhenTrue) loopState.markNonNull(u);
                visitStmt(ch.back(), loopState);
                // The increment may never execute (zero iterations or break).
                state = mergePaths(state, loopState);
                while (i + 1 < ch.size()) visitStmt(ch[i++], loopState);
                state = mergePaths(state, loopState);
                return;
            }
            case CXCursor_SwitchStmt: {
                auto ch = ctx_.getChildren(stmt);
                if (!ch.empty()) {
                    visitExpr(ch[0], state);
                    for (size_t i = 1; i < ch.size(); ++i) {
                        FlowState caseState = state;
                        visitStmt(ch[i], caseState);
                        state = mergePaths(state, caseState);
                    }
                }
                return;
            }
            case CXCursor_CaseStmt:
            case CXCursor_DefaultStmt:
                for (const auto& child : ctx_.getChildren(stmt)) visitStmt(child, state);
                return;
            case CXCursor_ReturnStmt:
                for (const auto& child : ctx_.getChildren(stmt)) visitExpr(child, state);
                return;
            default:
                if (ctx_.isExpressionKind(k)) {
                    visitExpr(stmt, state);
                    applyAssertionFacts(stmt, state);
                } else {
                    for (const auto& child : ctx_.getChildren(stmt)) visitStmt(child, state);
                }
                return;
        }
    }

    void applyAssertionFacts(CXCursor expr, FlowState& state) {
        expr = ctx_.unwrapExpr(expr);
        CXCursorKind k = clang_getCursorKind(expr);
        if (k == CXCursor_BinaryOperator && ctx_.getBinaryOpSpelling(expr) == "||") {
            auto ch = ctx_.getChildren(expr);
            if (ch.size() == 2 && exprContainsAbortingCall(ch[1])) {
                CondFacts f = extractConditions(ch[0], state);
                for (const auto& u : f.nonNullWhenTrue) state.markNonNull(u);
            }
        } else if (k == CXCursor_ConditionalOperator) {
            auto ch = ctx_.getChildren(expr);
            if (ch.size() == 3) {
                if (exprContainsAbortingCall(ch[2])) {
                    CondFacts f = extractConditions(ch[0], state);
                    for (const auto& u : f.nonNullWhenTrue) state.markNonNull(u);
                } else if (exprContainsAbortingCall(ch[1])) {
                    CondFacts f = extractConditions(ch[0], state);
                    for (const auto& u : f.nonNullWhenFalse) state.markNonNull(u);
                }
            }
        }
    }

    void visitExpr(CXCursor expr, FlowState& state) {
        CXCursorKind k = clang_getCursorKind(expr);

        if (k == CXCursor_UnaryExpr) {
            auto toks = ctx_.getTokenSpellings(expr);
            if (!toks.empty() && (toks[0] == "sizeof" || toks[0] == "alignof" || toks[0] == "_Alignof")) {
                return;
            }
        }

        if (k == CXCursor_LambdaExpr) {
            for (const auto& child : ctx_.getChildren(expr)) {
                if (clang_getCursorKind(child) == CXCursor_CompoundStmt) {
                    FlowState freshState;
                    visitStmt(child, freshState);
                }
            }
            return;
        }

        if (k == CXCursor_ConditionalOperator) {
            auto ch = ctx_.getChildren(expr);
            if (ch.size() == 3) {
                visitExpr(ch[0], state);
                CondFacts facts = extractConditions(ch[0], state);
                FlowState thenState = state;
                for (const auto& u : facts.nonNullWhenTrue) thenState.markNonNull(u);
                visitExpr(ch[1], thenState);

                FlowState elseState = state;
                for (const auto& u : facts.nonNullWhenFalse) elseState.markNonNull(u);
                visitExpr(ch[2], elseState);
                state = mergePaths(thenState, elseState);
            }
            return;
        }

        if (k == CXCursor_BinaryOperator) {
            std::string op = ctx_.getBinaryOpSpelling(expr);
            auto ch = ctx_.getChildren(expr);
            if (ch.size() == 2) {
                if (op == "&&") {
                    visitExpr(ch[0], state);
                    CondFacts lf = extractConditions(ch[0], state);
                    FlowState rhsState = state;
                    for (const auto& u : lf.nonNullWhenTrue) rhsState.markNonNull(u);
                    visitExpr(ch[1], rhsState);
                    state = mergePaths(state, rhsState);
                    return;
                }
                if (op == "||") {
                    visitExpr(ch[0], state);
                    CondFacts lf = extractConditions(ch[0], state);
                    FlowState rhsState = state;
                    for (const auto& u : lf.nonNullWhenFalse) rhsState.markNonNull(u);
                    visitExpr(ch[1], rhsState);
                    state = mergePaths(state, rhsState);
                    return;
                }
                if (op == "=") {
                    visitExpr(ch[1], state);
                    visitExpr(ch[0], state);

                    CXCursor lhsUnwrapped = ctx_.unwrapExpr(ch[0]);
                    if (clang_getCursorKind(lhsUnwrapped) == CXCursor_DeclRefExpr) {
                        CXCursor ref = clang_getCursorReferenced(lhsUnwrapped);
                        if (!clang_Cursor_isNull(ref) && clang_getCursorKind(ref) == CXCursor_VarDecl) {
                            std::string lhsUsr = ctx_.getUSR(ref);
                            if (!lhsUsr.empty()) {
                                if (ctx_.isDefinitelyNonNullExpr(ch[1])) {
                                    state.markNonNull(lhsUsr);
                                    state.localAliases.erase(lhsUsr);
                                } else {
                                    TrackedVar rhsVar;
                                    if (resolveTrackedVar(ch[1], state, rhsVar)) {
                                        if (clang_Cursor_hasVarDeclGlobalStorage(ref) == 0 &&
                                            isMatchingPointerType(clang_getCursorType(ref))) {
                                            state.localAliases[lhsUsr] = rhsVar.isAlias ? rhsVar.originGlobalName : rhsVar.name;
                                        }
                                        if (state.isNonNull(rhsVar.usr)) state.markNonNull(lhsUsr);
                                        else state.markNullable(lhsUsr);
                                    } else {
                                        state.markNullable(lhsUsr);
                                        if (clang_Cursor_hasVarDeclGlobalStorage(ref) == 0) {
                                            state.localAliases.erase(lhsUsr);
                                        }
                                    }
                                }
                            }
                        }
                    }
                    return;
                }
            }
        }

        if (k == CXCursor_UnaryOperator) {
            std::string op = ctx_.getUnaryOpSpelling(expr);
            auto ch = ctx_.getChildren(expr);
            if (!ch.empty()) {
                if (op == "*") {
                    checkUseOfExprAsNonNull(ch[0], state, "dereferenced");
                } else if (op == "&") {
                    TrackedVar tv;
                    if (resolveTrackedVar(ch[0], state, tv)) {
                        state.markNullable(tv.usr);
                    }
                }
                visitExpr(ch[0], state);
            }
            return;
        }

        if (k == CXCursor_ArraySubscriptExpr) {
            auto ch = ctx_.getChildren(expr);
            if (ch.size() == 2) {
                checkUseOfExprAsNonNull(ch[0], state, "indexed via '[]'");
                visitExpr(ch[0], state);
                visitExpr(ch[1], state);
            }
            return;
        }

        if (k == CXCursor_MemberRefExpr) {
            auto ch = ctx_.getChildren(expr);
            if (!ch.empty()) {
                if (ctx_.isPointerType(clang_getCursorType(ch[0]))) {
                    std::string memberName = ctx_.getSpelling(expr);
                    std::string ctxMsg = memberName.empty()
                        ? "dereferenced via '->'"
                        : ("dereferenced via '->" + memberName + "'");
                    checkUseOfExprAsNonNull(ch[0], state, ctxMsg);
                }
                for (const auto& c : ch) visitExpr(c, state);
            }
            return;
        }

        if (k == CXCursor_CXXDeleteExpr) {
            for (const auto& c : ctx_.getChildren(expr)) {
                visitExpr(c, state);
                TrackedVar tv;
                if (resolveTrackedVar(c, state, tv)) state.markNullable(tv.usr);
            }
            return;
        }

        if (k == CXCursor_CallExpr) {
            CXCursor callee = clang_getCursorReferenced(expr);
            std::string calleeName = clang_Cursor_isNull(callee) ? "" : ctx_.getSpelling(callee);
            int numArgs = clang_Cursor_getNumArguments(expr);

            if (!calleeName.empty() && numArgs > 0) {
                const auto& funcs = ctx_.options().nonNullFunctions;
                auto it = funcs.find(calleeName);
                if (it != funcs.end()) {
                    for (int argIdx : it->second) {
                        if (argIdx >= 0 && argIdx < numArgs) {
                            CXCursor arg = clang_Cursor_getArgument(expr, static_cast<unsigned>(argIdx));
                            checkUseOfExprAsNonNull(arg, state,
                                                    "passed to '" + calleeName + "' (arg " + std::to_string(argIdx + 1) + ")");
                        }
                    }
                }
                if ((calleeName == "basic_string" || calleeName == "basic_string_view") && numArgs >= 1) {
                    CXCursor arg0 = clang_Cursor_getArgument(expr, 0);
                    if (ctx_.isPointerType(clang_getCursorType(arg0))) {
                        checkUseOfExprAsNonNull(arg0, state,
                                                "passed to '" + calleeName + "' constructor");
                    }
                }
            }

            for (const auto& c : ctx_.getChildren(expr)) visitExpr(c, state);

            if (calleeName == "free" && numArgs >= 1) {
                TrackedVar tv;
                if (resolveTrackedVar(clang_Cursor_getArgument(expr, 0), state, tv)) {
                    state.markNullable(tv.usr);
                }
            }
            return;
        }

        for (const auto& child : ctx_.getChildren(expr)) visitExpr(child, state);
    }
};

class GlobalNullCheck final : public Check {
public:
    std::string name() const override { return kCheckName; }
    std::string code() const override { return kCheckCode; }
    std::string description() const override {
        return "Flag global pointers (and local aliases) dereferenced or passed to non-null functions without a null check";
    }
    bool enabledByDefault() const override { return true; }

    void run(CheckContext& ctx) override {
        GlobalNullCheckImpl impl(ctx);
        impl.run();
    }
};

} // namespace

REGISTER_CHECK(GlobalNullCheck)

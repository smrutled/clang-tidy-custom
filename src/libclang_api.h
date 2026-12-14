#pragma once

#include <string>

// Direct C ABI declarations for Visual Studio's libclang.lib (no external SDK headers required).
// Linked directly against libclang.lib via CMake.

#if defined(_MSC_VER) && !defined(LIBCLANG_STATIC)
#define CINDEX_LINKAGE __declspec(dllimport)
#else
#define CINDEX_LINKAGE
#endif

extern "C" {

typedef void* CXIndex;
typedef struct CXTranslationUnitImpl* CXTranslationUnit;
typedef void* CXClientData;
typedef void* CXFile;
typedef void* CXDiagnostic;
typedef void* CXEvalResult;

struct CXString {
    const void* data;
    unsigned private_flags;
};

struct CXUnsavedFile {
    const char* Filename;
    const char* Contents;
    unsigned long Length;
};

struct CXSourceLocation {
    const void* ptr_data[2];
    unsigned int_data;
};

struct CXSourceRange {
    const void* ptr_data[2];
    unsigned begin_int_data;
    unsigned end_int_data;
};

enum CXCursorKind {
    CXCursor_FunctionDecl           = 8,
    CXCursor_VarDecl                = 9,
    CXCursor_ParmDecl               = 10,
    CXCursor_TypedefDecl            = 20,
    CXCursor_CXXMethod              = 21,
    CXCursor_Constructor            = 24,
    CXCursor_Destructor             = 25,
    CXCursor_FunctionTemplate       = 30,

    CXCursor_UnexposedExpr          = 100,
    CXCursor_DeclRefExpr            = 101,
    CXCursor_MemberRefExpr          = 102,
    CXCursor_CallExpr               = 103,
    CXCursor_IntegerLiteral         = 106,
    CXCursor_StringLiteral          = 109,
    CXCursor_ParenExpr              = 111,
    CXCursor_UnaryOperator          = 112,
    CXCursor_ArraySubscriptExpr     = 113,
    CXCursor_BinaryOperator         = 114,
    CXCursor_CompoundAssignOperator = 115,
    CXCursor_ConditionalOperator    = 116,
    CXCursor_CStyleCastExpr         = 117,
    CXCursor_CXXStaticCastExpr      = 124,
    CXCursor_CXXReinterpretCastExpr = 126,
    CXCursor_CXXConstCastExpr       = 127,
    CXCursor_CXXFunctionalCastExpr  = 128,
    CXCursor_CXXNullPtrLiteralExpr  = 131,
    CXCursor_GNUNullExpr            = 123,
    CXCursor_CXXThrowExpr           = 133,
    CXCursor_CXXNewExpr             = 134,
    CXCursor_CXXDeleteExpr          = 135,
    CXCursor_UnaryExpr              = 136,
    CXCursor_LambdaExpr             = 144,

    CXCursor_CompoundStmt           = 202,
    CXCursor_CaseStmt               = 203,
    CXCursor_DefaultStmt            = 204,
    CXCursor_IfStmt                 = 205,
    CXCursor_SwitchStmt             = 206,
    CXCursor_WhileStmt              = 207,
    CXCursor_DoStmt                 = 208,
    CXCursor_ForStmt                = 209,
    CXCursor_GotoStmt               = 210,
    CXCursor_ContinueStmt           = 212,
    CXCursor_BreakStmt              = 213,
    CXCursor_ReturnStmt             = 214,
    CXCursor_DeclStmt               = 231,
};

struct CXCursor {
    enum CXCursorKind kind;
    int xdata;
    const void* data[3];
};

enum CXTypeKind {
    CXType_Invalid         = 0,
    CXType_Char_U          = 4,
    CXType_UChar           = 5,
    CXType_Char16          = 6,
    CXType_Char32          = 7,
    CXType_Char_S          = 13,
    CXType_SChar           = 14,
    CXType_WChar           = 15,
    CXType_Pointer         = 101,
    CXType_LValueReference = 103,
    CXType_Typedef         = 107,
};

struct CXType {
    enum CXTypeKind kind;
    void* data[2];
};

enum CXChildVisitResult {
    CXChildVisit_Break    = 0,
    CXChildVisit_Continue = 1,
    CXChildVisit_Recurse  = 2
};

enum CXErrorCode {
    CXError_Success          = 0,
    CXError_Failure          = 1,
    CXError_Crashed          = 2,
    CXError_InvalidArguments = 3,
    CXError_ASTReadError     = 4
};

enum CXTranslationUnit_Flags {
    CXTranslationUnit_None                        = 0x0,
    CXTranslationUnit_DetailedPreprocessingRecord = 0x01,
    CXTranslationUnit_SkipFunctionBodies          = 0x40,
    CXTranslationUnit_KeepGoing                   = 0x200,
};

enum CXTokenKind {
    CXToken_Punctuation = 0,
    CXToken_Keyword     = 1,
    CXToken_Identifier  = 2,
    CXToken_Literal     = 3,
    CXToken_Comment     = 4
};

struct CXToken {
    unsigned int_data[4];
    void* ptr_data;
};

enum CXDiagnosticSeverity {
    CXDiagnostic_Ignored = 0,
    CXDiagnostic_Note    = 1,
    CXDiagnostic_Warning = 2,
    CXDiagnostic_Error   = 3,
    CXDiagnostic_Fatal   = 4
};

enum CXEvalResultKind {
    CXEval_Int = 1,
};

typedef enum CXChildVisitResult (*CXCursorVisitor)(CXCursor cursor,
                                                   CXCursor parent,
                                                   CXClientData client_data);

// Core lifecycle
CINDEX_LINKAGE CXIndex clang_createIndex(int excludeDeclsFromPCH, int displayDiagnostics);
CINDEX_LINKAGE void clang_disposeIndex(CXIndex index);
CINDEX_LINKAGE enum CXErrorCode clang_parseTranslationUnit2(
    CXIndex CIdx, const char* source_filename,
    const char* const* command_line_args, int num_command_line_args,
    struct CXUnsavedFile* unsaved_files, unsigned num_unsaved_files,
    unsigned options, CXTranslationUnit* out_TU);
CINDEX_LINKAGE void clang_disposeTranslationUnit(CXTranslationUnit tu);

// Diagnostics
CINDEX_LINKAGE unsigned clang_getNumDiagnostics(CXTranslationUnit Unit);
CINDEX_LINKAGE CXDiagnostic clang_getDiagnostic(CXTranslationUnit Unit, unsigned Index);
CINDEX_LINKAGE void clang_disposeDiagnostic(CXDiagnostic Diagnostic);
CINDEX_LINKAGE enum CXDiagnosticSeverity clang_getDiagnosticSeverity(CXDiagnostic);
CINDEX_LINKAGE CXString clang_formatDiagnostic(CXDiagnostic Diagnostic, unsigned Options);
CINDEX_LINKAGE unsigned clang_defaultDiagnosticDisplayOptions(void);

// Strings
CINDEX_LINKAGE const char* clang_getCString(CXString string);
CINDEX_LINKAGE void clang_disposeString(CXString string);

// AST traversal & cursor inspection
CINDEX_LINKAGE CXCursor clang_getTranslationUnitCursor(CXTranslationUnit);
CINDEX_LINKAGE unsigned clang_visitChildren(CXCursor parent, CXCursorVisitor visitor, CXClientData client_data);
CINDEX_LINKAGE enum CXCursorKind clang_getCursorKind(CXCursor);
CINDEX_LINKAGE CXString clang_getCursorKindSpelling(enum CXCursorKind Kind);
CINDEX_LINKAGE CXString clang_getCursorSpelling(CXCursor);
CINDEX_LINKAGE CXString clang_getCursorUSR(CXCursor);
CINDEX_LINKAGE CXCursor clang_getCursorReferenced(CXCursor);
CINDEX_LINKAGE CXCursor clang_getCursorDefinition(CXCursor);
CINDEX_LINKAGE CXCursor clang_getCursorSemanticParent(CXCursor);
CINDEX_LINKAGE int clang_Cursor_isNull(CXCursor cursor);
CINDEX_LINKAGE unsigned clang_equalCursors(CXCursor, CXCursor);
CINDEX_LINKAGE int clang_Cursor_hasVarDeclGlobalStorage(CXCursor cursor);
CINDEX_LINKAGE int clang_Cursor_getNumArguments(CXCursor C);
CINDEX_LINKAGE CXCursor clang_Cursor_getArgument(CXCursor C, unsigned i);

// Types
CINDEX_LINKAGE CXType clang_getCursorType(CXCursor C);
CINDEX_LINKAGE CXType clang_getCanonicalType(CXType T);
CINDEX_LINKAGE CXType clang_getPointeeType(CXType T);
CINDEX_LINKAGE unsigned clang_isConstQualifiedType(CXType T);

// Locations & Files
CINDEX_LINKAGE CXSourceLocation clang_getCursorLocation(CXCursor);
CINDEX_LINKAGE CXSourceRange clang_getCursorExtent(CXCursor);
CINDEX_LINKAGE int clang_Location_isInSystemHeader(CXSourceLocation location);
CINDEX_LINKAGE int clang_Location_isFromMainFile(CXSourceLocation location);
CINDEX_LINKAGE void clang_getSpellingLocation(CXSourceLocation location, CXFile* file,
                                              unsigned* line, unsigned* column, unsigned* offset);
CINDEX_LINKAGE void clang_getExpansionLocation(CXSourceLocation location, CXFile* file,
                                               unsigned* line, unsigned* column, unsigned* offset);
CINDEX_LINKAGE CXString clang_getFileName(CXFile SFile);

CINDEX_LINKAGE const char* clang_getFileContents(CXTranslationUnit, CXFile, size_t*);
CINDEX_LINKAGE CXSourceLocation clang_getLocationForOffset(CXTranslationUnit, CXFile, unsigned);
CINDEX_LINKAGE CXSourceRange clang_getRange(CXSourceLocation, CXSourceLocation);
CINDEX_LINKAGE CXSourceLocation clang_getTokenLocation(CXTranslationUnit, CXToken);

// Tokens
CINDEX_LINKAGE void clang_tokenize(CXTranslationUnit TU, CXSourceRange Range,
                                   CXToken** Tokens, unsigned* NumTokens);
CINDEX_LINKAGE void clang_disposeTokens(CXTranslationUnit TU, CXToken* Tokens, unsigned NumTokens);
CINDEX_LINKAGE CXString clang_getTokenSpelling(CXTranslationUnit, CXToken);
CINDEX_LINKAGE enum CXTokenKind clang_getTokenKind(CXToken);

// Constant evaluation
CINDEX_LINKAGE CXEvalResult clang_Cursor_Evaluate(CXCursor C);
CINDEX_LINKAGE enum CXEvalResultKind clang_EvalResult_getKind(CXEvalResult E);
CINDEX_LINKAGE long long clang_EvalResult_getAsLongLong(CXEvalResult E);
CINDEX_LINKAGE void clang_EvalResult_dispose(CXEvalResult E);

// Binary / Unary operator kind (LLVM 17+ / 19+)
CINDEX_LINKAGE int clang_getCursorBinaryOperatorKind(CXCursor cursor);
CINDEX_LINKAGE CXString clang_getBinaryOperatorKindSpelling(int kind);
CINDEX_LINKAGE int clang_getCursorUnaryOperatorKind(CXCursor cursor);
CINDEX_LINKAGE CXString clang_getUnaryOperatorKindSpelling(int kind);

} // extern "C"

inline std::string cxToString(CXString s) {
    if (!s.data) return {};
    const char* c = clang_getCString(s);
    std::string result = c ? c : "";
    clang_disposeString(s);
    return result;
}

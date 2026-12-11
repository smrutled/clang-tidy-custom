# cpp-custom-rules

A lightweight, extensible C++ static checker built on Visual Studio's `libclang`.

It parses each translation unit **once** and runs all enabled checks against the shared AST, emitting Visual Studio Error List diagnostics (`file.cpp(line,col): error CCR001: ...`) directly during MSBuild builds.

## Built-in Checks

Run `cpp-custom-rules --list-checks` to see all registered checks:

| Check | Code | Default | Description |
| :--- | :--- | :--- | :--- |
| `global-null-check` | `CCR001` | **Enabled** | Flags global pointers (and local aliases) dereferenced or passed to non-null functions (`strlen`, `strcmp`, `memcpy`, etc.) without a preceding null check |
| `unsafe-c-string-api` | `CCR002` | Opt-in | Flags unbounded C string functions (`strcpy`, `strcat`, `sprintf`, `gets`, etc.) |

Enable or disable checks using clang-tidy-style `--checks=...` filters:

```powershell
# Default checks (global-null-check)
cpp-custom-rules foo.cpp

# Enable all checks
cpp-custom-rules --checks=* foo.cpp

# Run only a specific check
cpp-custom-rules --checks=-*,unsafe-c-string-api foo.cpp
```

## Prerequisites & Build (~2 seconds)

Requires Visual Studio (2022+) with **Desktop development with C++** and **C++ Clang Compiler for Windows** (provides `libclang.dll`).

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

## Integrating into a C++ `.vcxproj`

Add one line near the bottom of your `.vcxproj` (after `<Import Project="$(VCTargetsPath)\Microsoft.Cpp.targets" />`):

```xml
<Import Project="path\to\cpp-custom-rules\msbuild\CppCustomRules.targets" />
```

Optional MSBuild overrides (in `.vcxproj` or `Directory.Build.props`):

```xml
<PropertyGroup>
  <EnableCppCustomRules>true</EnableCppCustomRules>
  <CppCustomRulesSeverity>error</CppCustomRulesSeverity>          <!-- error | warning -->
  <CppCustomRulesChecks>*</CppCustomRulesChecks>                  <!-- optional --checks filter -->
  <CppCustomRulesExe>$(SolutionDir)tools\cpp-custom-rules.exe</CppCustomRulesExe>
  <CppCustomRulesExtraArgs>--nonnull-func=MyInternalStrFunc:0</CppCustomRulesExtraArgs>
</PropertyGroup>
```

## How to Add a New Check

Adding a new check takes **one `.cpp` file** and **one line in `CMakeLists.txt`**—no changes to `main.cpp` or the parser are needed:

1. Create `src/checks/my_new_check.cpp`:

   ```cpp
   #include "check.h"

   namespace {

   class MyNewCheck final : public Check {
   public:
       std::string name() const override { return "my-new-check"; }
       std::string code() const override { return "CCR003"; }
       std::string description() const override { return "Describe what this check catches"; }
       bool enabledByDefault() const override { return true; } // or false for opt-in

       void run(CheckContext& ctx) override {
           // Use ctx.visitAllCursors(...) for simple AST checks, or
           // ctx.forEachFunction(...) for function-body / control-flow checks.
           ctx.visitAllCursors([&](CXCursor c) {
               if (clang_getCursorKind(c) == CXCursor_CallExpr) {
                   CXCursor callee = clang_getCursorReferenced(c);
                   if (!clang_Cursor_isNull(callee) && ctx.getSpelling(callee) == "forbidden_fn") {
                       ctx.emit(c, code(), name(), "do not call 'forbidden_fn'");
                   }
               }
           });
       }
   };

   } // namespace

   REGISTER_CHECK(MyNewCheck)
   ```

2. Add `src/checks/my_new_check.cpp` to `CHECK_SOURCES` in `CMakeLists.txt`.
3. Rebuild—your check automatically appears in `--list-checks`, supports `--checks=...` filtering, respects `--severity`, `--check-headers`, and `// NOLINT(my-new-check)` / `// NOLINT(CCR003)` suppression!

See `src/checks/unsafe_cstring_check.cpp` for a complete working example.

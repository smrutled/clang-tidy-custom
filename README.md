# cpp-custom-rules

A standalone Windows C/C++ checker built on libclang. It runs before MSBuild's
`ClCompile` step and writes diagnostics to the Visual Studio Error List. It uses
clang-tidy-style filters and does not require a clang-tidy plugin.

| Check | Code | Default | Reports |
|---|---|---|---|
| `global-null-check` | CCR001 | On | Unchecked global pointers and local aliases used in dereferences, indexing, member access and calls such as `strlen`, `strcmp` and `memcpy` |
| `unsafe-c-string-api` | CCR002 | Off | Unbounded calls such as `strcpy`, `strcat`, `sprintf` and `gets` |

## Build and test

Use an **x64 Visual Studio Developer PowerShell** with Desktop development with
C++, C++ Clang Compiler for Windows, CMake 3.22+ and Ninja. Tested with Visual
Studio 2026, MSBuild 18.13 and libclang 22. Older bundled LLVM versions may
lack the operator inspection functions declared in `src/libclang_api.h`.

```powershell
cmake --preset release
cmake --build --preset release
ctest --preset release
```

The presets share `build/`. Reconfigure before switching between Debug and
Release. For a separate MSBuild build with Visual Studio 2026, use:

```powershell
cmake -S . -B out/vs -G "Visual Studio 18 2026" -A x64
cmake --build out/vs --config Release
ctest --test-dir out/vs -C Release --output-on-failure
```

The default targets search `build/Release/` then `build/`. For the separate VS
build set `CppCustomRulesExe` to the full path of `out/vs/Release/cpp-custom-rules.exe`.
The CLI requires the matching `libclang.dll` on PATH. The targets prepend
`$(VCInstallDir)Tools\Llvm\x64\bin`. For a standalone LLVM installation set
`-DLIBCLANG_LIB=C:/path/to/libclang.lib` when configuring and ensure the correct
DLL is loaded (for example, place it beside the executable).

## Roll out to a repository with shared sources

1. Build the checker before building consumers. Copy [examples/Directory.Build.props](examples/Directory.Build.props)
   to the consumer repository root or merge its contents into the existing file.
   It assumes `Tools\ClangTidyCustom` under that root. For a separate checkout set
   `CppCustomRulesRoot` to `C:\Projects\ClangTidyCustom` or supply it with `/p:CppCustomRulesRoot=...`.
2. The example enables warnings and **shared header analysis** for C++ projects.
   It checks that the target file exists. If another tool already owns
   `ForceImportAfterCppTargets`, use one wrapper importing both targets and
   adjust the example's verification target accordingly. A nearer
   `Directory.Build.props` must explicitly import its parent for inheritance.
3. Build each project, platform and configuration you ship. A shared file is
   analyzed in each project's active preprocessor context. A single build
   cannot check branches hidden behind inactive `#if` directives. Give each
   project/configuration its own `IntDir`, especially with `msbuild /m`.
4. Investigate CCR000 warnings before relying on the results. For CI, set
   `CppCustomRulesSeverity` to `error` and `CppCustomRulesExtraArgs` to
   `--check-headers --fail-on-clang-errors`. To opt out of a build, use
   `/p:EnableCppCustomRules=false`.

For a single project, import the targets once after `Microsoft.Cpp.targets`
instead of using the repository hook:

```xml
<Import Project="C:\Projects\ClangTidyCustom\msbuild\CppCustomRules.targets" />
```

### Preserve inherited definitions

Use the typed `ClCompile` fields in project files or property sheets. Keep
`%(PreprocessorDefinitions)` and `%(AdditionalIncludeDirectories)` to retain
inherited values. For example, two projects can supply different values for
`$(FeatureEnabled)` while compiling the same source:

```xml
<ItemDefinitionGroup>
  <ClCompile>
    <PreprocessorDefinitions>FEATURE_ENABLED=$(FeatureEnabled);%(PreprocessorDefinitions)</PreprocessorDefinitions>
    <AdditionalIncludeDirectories>$(MSBuildThisFileDirectory)common;%(AdditionalIncludeDirectories)</AdditionalIncludeDirectories>
  </ClCompile>
</ItemDefinitionGroup>
```

The target groups files with matching definitions, undefines, additional
include paths, forced includes, runtime library and language standard.
Excluded sources and design-time builds are skipped. Identical header
findings are deduplicated within a checker invocation. Separate batches and
projects can report the same line. The last batch's arguments are in
`$(IntDir)$(MSBuildProjectName).cpp-custom-rules.rsp`. Use `--verbose` to see
the files analyzed. For example:

```powershell
msbuild app.vcxproj /t:RunCppCustomRules /p:Configuration=Release /p:Platform=x64 "/p:CppCustomRulesExtraArgs=--check-headers --verbose --show-clang-errors"
```

This target approximates MSVC's preprocessing environment. It does not
replay arbitrary `AdditionalOptions`, MSVC binary PCH state or every
compiler-defined macro. Put project switches in the typed properties above.
Ensure generated headers exist before analysis. Compare the response file
with the CL command line when branches differ.

## What the checker can establish

A declaration such as `extern char* g_text;` in a shared header is enough to
check uses in a separate source file. Both `strlen(g_text)` and
`std::strlen(g_text)` require a guard. For example:

```cpp
#include <cstring>
extern char* g_text;  // Defined in another .cpp
std::size_t length() {
    if (!g_text) return 0;
    return std::strlen(g_text);
}
```

Each translation unit has its own AST. The checker does not infer the value
of a pointer from a different translation unit. Flow analysis is local and
heuristic. It cannot prove safety across arbitrary calls, aliasing, loop
iterations or concurrent writes. Function matching uses unqualified names.
Assertions disappear when `NDEBUG` disables them. Prefer a runtime guard
when null is possible.

## CLI and diagnostics

```powershell
$env:PATH = "$($env:VCINSTALLDIR)Tools\Llvm\x64\bin;$env:PATH"
.\build\cpp-custom-rules.exe --list-checks
.\build\cpp-custom-rules.exe --checks=* foo.cpp bar.cpp
.\build\cpp-custom-rules.exe '--checks=-*,unsafe-c-string-api' foo.cpp
.\build\cpp-custom-rules.exe --nonnull-func=Consume:0 --check-headers foo.cpp
```

Filters modify defaults in order. Set `CppCustomRulesChecks` for the MSBuild
equivalent. Custom function indexes are zero-based. Suppress a specific
finding with `// NOLINT(CCR001)` on its line or `// NOLINTNEXTLINE(global-null-check)`
immediately above. Run `--help` for the full option list.

| Exit | Meaning |
|---|---|
| 0 | No blocking findings. Check for warnings, especially CCR000 (incomplete analysis). |
| 1 | Rule violation in error mode, or invocation without arguments. |
| 2 | Invalid options, missing inputs, parse failure or strict frontend error. |

## Code and tests

- `src/main.cpp` handles CLI arguments, response files and diagnostic output.
- `src/analysis_runner.cpp` owns libclang lifetimes and checks frontend errors.
- `src/check.cpp` provides shared AST helpers, suppression and check selection.
- `src/checks/` contains individual rules. Non-null function defaults are in `AnalyzerOptions::createDefault()`.
- `tests/run_tests.ps1` checks annotated source lines, counts and exit codes.
- `tests/run_msbuild.ps1` builds two projects against the same files in parallel
  with different macros. CMake registers this test when it finds MSBuild.
  The fixture lives under `tests/msbuild/` and builds in the binary directory.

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

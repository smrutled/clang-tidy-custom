# global-null-check

A lightweight, extensible C++ static checker linked directly against Visual Studio's `libclang.lib` (no runtime DLL-searching code in C++).

It parses each translation unit **once** and runs all enabled checks against the shared AST, emitting Visual Studio Error List diagnostics (`file.cpp(line,col): error GNC001: ...`) directly during MSBuild builds.

> **Note on `libclang.lib` vs. static linking:** Visual Studio and the official LLVM Windows installer ship `libclang.lib` (~115 KB) as a **DLL import library** for `libclang.dll` (~84 MB), not a static archive. `GlobalNullCheck.targets` automatically adds `$(VCInstallDir)Tools\Llvm\x64\bin` to `PATH` during MSBuild so no DLL copying is needed. If you build static LLVM/Clang libraries from source, pass `-DLIBCLANG_STATIC=ON -DLIBCLANG_LIB=<path>` to CMake.

## Built-in Checks

Run `global-null-check --list-checks` to see all registered checks:

| Check | Code | Default | Description |
| :--- | :--- | :--- | :--- |
| `global-null-check` | `GNC001` | **Enabled** | Flags global pointers (and local aliases) dereferenced or passed to non-null functions (`strlen`, `strcmp`, `memcpy`, etc.) without a preceding null check |
| `unsafe-c-string-api` | `GNC002` | Opt-in | Flags unbounded C string functions (`strcpy`, `strcat`, `sprintf`, `gets`, etc.) |

Enable or disable checks using clang-tidy-style `--checks=...` filters:

```powershell
# Default checks (global-null-check)
global-null-check foo.cpp

# Enable all checks
global-null-check --checks=* foo.cpp

# Run only a specific check
global-null-check --checks=-*,unsafe-c-string-api foo.cpp
```

## Prerequisites & Build (~2 seconds)

Requires Visual Studio (2022+) with **Desktop development with C++** and **C++ Clang Compiler for Windows** (provides `libclang.dll`).

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

## Integrating into a C++ DLL `.vcxproj`

Add one line near the bottom of your DLL `.vcxproj` (after `<Import Project="$(VCTargetsPath)\Microsoft.Cpp.targets" />`):

```xml
<Import Project="path\to\clang-tidy-custom\msbuild\GlobalNullCheck.targets" />
```

Optional MSBuild overrides (in `.vcxproj` or `Directory.Build.props`):

```xml
<PropertyGroup>
  <GlobalNullCheckSeverity>error</GlobalNullCheckSeverity>          <!-- error | warning -->
  <GlobalNullCheckChecks>*</GlobalNullCheckChecks>                  <!-- optional --checks filter -->
  <GlobalNullCheckExe>$(SolutionDir)tools\global-null-check.exe</GlobalNullCheckExe>
  <GlobalNullCheckExtraArgs>--nonnull-func=MyInternalStrFunc:0</GlobalNullCheckExtraArgs>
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
       std::string code() const override { return "GNC003"; }
       std::string description() const override { return "Describe what this check catches"; }
       bool enabledByDefault() const override { return true; } // or false for opt-in

       void run(CheckContext& ctx) override {
           const auto& api = ctx.api();
           // Use ctx.visitAllCursors(...) for simple AST checks, or
           // ctx.forEachFunction(...) for function-body / control-flow checks.
           ctx.visitAllCursors([&](CXCursor c) {
               if (api.getCursorKind(c) == CXCursor_CallExpr) {
                   CXCursor callee = api.getCursorReferenced(c);
                   if (!api.Cursor_isNull(callee) && ctx.getSpelling(callee) == "forbidden_fn") {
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
3. Rebuild—your check automatically appears in `--list-checks`, supports `--checks=...` filtering, respects `--severity`, `--check-headers`, and `// NOLINT(my-new-check)` / `// NOLINT(GNC003)` suppression!

See `src/checks/unsafe_cstring_check.cpp` for a complete ~45-line working example.

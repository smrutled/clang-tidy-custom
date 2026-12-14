cmake_minimum_required(VERSION 3.22)
project(cpp-custom-rules LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Locate libclang.lib (Visual Studio's bundled LLVM or standalone LLVM).
# You can override with: -DLIBCLANG_LIB="C:/path/to/libclang.lib"
set(_LIBCLANG_HINTS)
if(DEFINED ENV{VCINSTALLDIR})
    list(APPEND _LIBCLANG_HINTS
        "$ENV{VCINSTALLDIR}/Tools/Llvm/x64/lib"
        "$ENV{VCINSTALLDIR}/Tools/Llvm/lib"
    )
endif()
if(DEFINED ENV{VSINSTALLDIR})
    list(APPEND _LIBCLANG_HINTS
        "$ENV{VSINSTALLDIR}/VC/Tools/Llvm/x64/lib"
        "$ENV{VSINSTALLDIR}/VC/Tools/Llvm/lib"
    )
endif()
# Derive VC Tools / LLVM lib dir from compiler path
# e.g. .../VC/Tools/MSVC/<ver>/bin/Hostx64/x64/cl.exe  -> ../../../../../Llvm/x64/lib
# e.g. .../VC/Tools/Llvm/x64/bin/clang-cl.exe          -> ../lib
if(CMAKE_CXX_COMPILER)
    get_filename_component(_cc_dir "${CMAKE_CXX_COMPILER}" DIRECTORY)
    get_filename_component(_cc_parent_lib "${_cc_dir}/../lib" ABSOLUTE)
    get_filename_component(_vc_tools "${_cc_dir}/../../../../.." ABSOLUTE)
    list(APPEND _LIBCLANG_HINTS
        "${_cc_parent_lib}"
        "${_vc_tools}/Llvm/x64/lib"
        "${_vc_tools}/Llvm/lib"
    )
endif()
list(APPEND _LIBCLANG_HINTS "C:/Program Files/LLVM/lib")

find_library(LIBCLANG_LIB
    NAMES libclang
    HINTS ${_LIBCLANG_HINTS}
    DOC "Path to libclang.lib (import or static library)"
)

if(NOT LIBCLANG_LIB)
    message(FATAL_ERROR
        "Could not find libclang.lib. Install Visual Studio's 'C++ Clang Compiler for Windows' "
        "component or pass -DLIBCLANG_LIB=<path/to/libclang.lib>.")
endif()

message(STATUS "Linking against libclang: ${LIBCLANG_LIB}")

# Discover Clang builtin resource directory (<llvm_root>/lib/clang/<ver>) and bin directory
get_filename_component(_LIBCLANG_LIB_DIR "${LIBCLANG_LIB}" DIRECTORY)
get_filename_component(_LLVM_ROOT "${_LIBCLANG_LIB_DIR}" DIRECTORY)
set(_LIBCLANG_BIN_DIR "${_LLVM_ROOT}/bin")

set(CLANG_RESOURCE_DIR "" CACHE PATH "Clang builtin resource directory")
if(NOT CLANG_RESOURCE_DIR AND EXISTS "${_LIBCLANG_LIB_DIR}/clang")
    file(GLOB _clang_vers LIST_DIRECTORIES true "${_LIBCLANG_LIB_DIR}/clang/*")
    list(SORT _clang_vers COMPARE NATURAL ORDER DESCENDING)
    foreach(_v ${_clang_vers})
        if(IS_DIRECTORY "${_v}")
            set(CLANG_RESOURCE_DIR "${_v}")
            break()
        endif()
    endforeach()
endif()

option(LIBCLANG_STATIC "Set ON if linking against a statically built libclang instead of a DLL import lib" OFF)

# Register new checks here (each file uses REGISTER_CHECK(...) to self-register):
set(CHECK_SOURCES
    src/checks/global_null_check.cpp
    src/checks/unsafe_cstring_check.cpp
)

add_executable(cpp-custom-rules
    src/main.cpp
    src/analysis_runner.cpp
    src/check.cpp
    ${CHECK_SOURCES}
)

target_include_directories(cpp-custom-rules PRIVATE src)
target_link_libraries(cpp-custom-rules PRIVATE "${LIBCLANG_LIB}")

if(LIBCLANG_STATIC)
    target_compile_definitions(cpp-custom-rules PRIVATE LIBCLANG_STATIC)
endif()

if(CLANG_RESOURCE_DIR)
    message(STATUS "Default Clang resource dir: ${CLANG_RESOURCE_DIR}")
    target_compile_definitions(cpp-custom-rules PRIVATE
        DEFAULT_CLANG_RESOURCE_DIR="${CLANG_RESOURCE_DIR}"
    )
endif()

if(MSVC)
    target_compile_options(cpp-custom-rules PRIVATE /W4 /permissive- /EHsc)
endif()

enable_testing()
add_test(
    NAME CppCustomRulesSuite
    COMMAND powershell -NoProfile -ExecutionPolicy Bypass
            -File "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_tests.ps1"
            -ExePath "$<TARGET_FILE:cpp-custom-rules>"
)
if(EXISTS "${_LIBCLANG_BIN_DIR}/libclang.dll")
    set_tests_properties(CppCustomRulesSuite PROPERTIES
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${_LIBCLANG_BIN_DIR}"
    )
endif()

# Exercise the checked-in targets against a real consumer, including with Ninja builds.
if(MSVC)
    find_program(CCR_MSBUILD MSBuild HINTS "$ENV{VSINSTALLDIR}/MSBuild/Current/Bin")
    if(CMAKE_VS_MSBUILD_COMMAND)
        set(CCR_MSBUILD "${CMAKE_VS_MSBUILD_COMMAND}")
    endif()
    if(CCR_MSBUILD)
        add_test(NAME MSBuildIntegration
            COMMAND powershell -NoProfile -ExecutionPolicy Bypass
                -File "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_msbuild.ps1"
                -MSBuild "${CCR_MSBUILD}"
                -ExePath "$<TARGET_FILE:cpp-custom-rules>"
                -WorkDir "${CMAKE_CURRENT_BINARY_DIR}/MSBuild test/$<CONFIG>")
    else()
        message(STATUS "MSBuild not found; skipping MSBuildIntegration")
    endif()
endif()

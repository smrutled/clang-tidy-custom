#include "check.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

void printUsage() {
    std::cout <<
        "cpp-custom-rules - Extensible C/C++ static checker (linked directly to libclang.lib)\n\n"
        "Usage:\n"
        "  cpp-custom-rules [options] <file1.cpp> [file2.cpp ...] [-- <extra-clang-args...>]\n"
        "  cpp-custom-rules [options] @response_file.rsp\n\n"
        "Options:\n"
        "  --checks=<pattern>         Comma-separated check filter (clang-tidy style, e.g. '*,-unsafe-*')\n"
        "  --list-checks              List all registered checks (respects --checks filter) and exit\n"
        "  --severity=error|warning   Diagnostic severity (default: error; 'error' fails the build)\n"
        "  --char-only                (global-null-check) Only check global char*/wchar_t* pointers\n"
        "  --check-headers            Also report diagnostics in non-system headers\n"
        "  --nonnull-func=NAME:0,1    (global-null-check) Add function & 0-based non-null arg indices\n"
        "  --include-dirs=D1;D2       Semicolon-separated include directories (MSBuild-friendly)\n"
        "  --defines=M1;M2=1          Semicolon-separated preprocessor macros (MSBuild-friendly)\n"
        "  --std=<std>                C++ standard (c++17, c++20, stdcpp17, stdcpp20, stdcpplatest)\n"
        "  --resource-dir=<path>      Override Clang builtin resource directory\n"
        "  --show-clang-errors        Show all frontend errors instead of the first\n"
        "  --fail-on-clang-errors     Treat incomplete analysis as a parse failure (exit 2)\n"
        "  --verbose                  Print enabled checks and analyzed files\n"
        "  -h, --help                 Show this help message\n";
}

std::vector<std::string> splitSemicolon(const std::string& input) {
    std::vector<std::string> parts;
    std::stringstream ss(input);
    std::string item;
    while (std::getline(ss, item, ';')) {
        while (!item.empty() && (item.front() == ' ' || item.front() == '\t' || item.front() == '"')) {
            item.erase(item.begin());
        }
        while (!item.empty() && (item.back() == ' ' || item.back() == '\t' || item.back() == '"')) {
            item.pop_back();
        }
        if (!item.empty() && item.front() != '%') {
            parts.push_back(item);
        }
    }
    return parts;
}

std::string normalizeStd(std::string s) {
    if (s == "stdcpp14" || s == "c++14") return "-std=c++14";
    if (s == "stdcpp17" || s == "c++17") return "-std=c++17";
    if (s == "stdcpp20" || s == "c++20") return "-std=c++20";
    if (s == "stdcpp23" || s == "stdcpplatest" || s == "c++23" || s == "c++latest") return "-std=c++23";
    if (s.rfind("-std=", 0) == 0) return s;
    return "-std=" + s;
}

bool parseNonNullSpec(const std::string& spec, AnalyzerOptions& opts) {
    size_t colon = spec.find(':');
    if (colon == std::string::npos || colon == 0) return false;
    std::string funcName = spec.substr(0, colon);
    std::string indicesStr = spec.substr(colon + 1);
    std::vector<int> indices;
    std::stringstream ss(indicesStr);
    std::string tok;
    while (std::getline(ss, tok, ',')) {
        if (tok.empty()) continue;
        try {
            size_t parsed = 0;
            int idx = std::stoi(tok, &parsed);
            if (parsed != tok.size() || idx < 0) return false;
            indices.push_back(idx);
        } catch (...) {
            return false;
        }
    }
    if (indices.empty()) return false;
    auto& vec = opts.nonNullFunctions[funcName];
    for (int idx : indices) {
        if (std::find(vec.begin(), vec.end(), idx) == vec.end()) {
            vec.push_back(idx);
        }
    }
    return true;
}

bool expandResponseFiles(int argc, char** argv, std::vector<std::string>& outArgs,
                         std::string& errorOut) {
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (!arg.empty() && arg[0] == '@' && arg.size() > 1) {
            std::string rspPath = arg.substr(1);
            std::ifstream ifs(rspPath);
            if (!ifs) {
                errorOut = "could not open response file '" + rspPath + "'";
                return false;
            }
            std::string line;
            bool firstLine = true;
            while (std::getline(ifs, line)) {
                if (firstLine) {
                    firstLine = false;
                    if (line.size() >= 3 &&
                        static_cast<unsigned char>(line[0]) == 0xEF &&
                        static_cast<unsigned char>(line[1]) == 0xBB &&
                        static_cast<unsigned char>(line[2]) == 0xBF) {
                        line.erase(0, 3);
                    }
                }
                while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' ')) {
                    line.pop_back();
                }
                while (!line.empty() && line.front() == ' ') {
                    line.erase(line.begin());
                }
                if (line.empty() || line[0] == '#') continue;
                if (line.size() >= 2 && line.front() == '"' && line.back() == '"') {
                    line = line.substr(1, line.size() - 2);
                }
                outArgs.push_back(line);
            }
        } else {
            outArgs.push_back(arg);
        }
    }
    return true;
}

std::string getEnvVar(const char* name) {
#ifdef _MSC_VER
    char* buf = nullptr;
    size_t len = 0;
    if (_dupenv_s(&buf, &len, name) == 0 && buf != nullptr) {
        std::string val(buf);
        free(buf);
        return val;
    }
    return {};
#else
    const char* val = std::getenv(name);
    return val ? std::string(val) : std::string();
#endif
}

bool isCFile(const std::string& path) {
    std::string ext = fs::path(path).extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext == ".c";
}

void listChecks(const std::string& filter) {
    const auto& all = CheckRegistry::instance().allChecks();
    auto enabled = CheckRegistry::instance().createEnabledChecks(filter);
    std::vector<std::string> enabledNames;
    for (const auto& c : enabled) enabledNames.push_back(c->name());

    std::cout << "Registered checks (" << enabledNames.size() << "/" << all.size() << " enabled):\n";
    for (const auto& d : all) {
        bool isOn = std::find(enabledNames.begin(), enabledNames.end(), d.name) != enabledNames.end();
        std::cout << "  [" << (isOn ? "x" : " ") << "] "
                  << std::left << std::setw(24) << d.name
                  << " (" << d.code << ")  "
                  << d.description << "\n";
    }
}

} // namespace

int main(int argc, char** argv) {
    std::vector<std::string> rawArgs;
    std::string rspErr;
    if (!expandResponseFiles(argc, argv, rawArgs, rspErr)) {
        std::cerr << "cpp-custom-rules: error: " << rspErr << "\n";
        return 2;
    }

    if (rawArgs.empty()) {
        printUsage();
        return 1;
    }

    AnalyzerOptions opts = AnalyzerOptions::createDefault();
    std::string severity = "error";
    std::string cppStd = "-std=c++17";
    std::string resourceDir;
#ifdef DEFAULT_CLANG_RESOURCE_DIR
    if (fs::exists(DEFAULT_CLANG_RESOURCE_DIR)) {
        resourceDir = DEFAULT_CLANG_RESOURCE_DIR;
    }
#endif
    bool verbose = false;
    bool doListChecks = false;
    std::vector<std::string> files;
    std::vector<std::string> includeDirs;
    std::vector<std::string> defines;
    std::vector<std::string> extraClangArgs;

    bool afterDoubleDash = false;
    for (size_t i = 0; i < rawArgs.size(); ++i) {
        const std::string& a = rawArgs[i];
        if (afterDoubleDash) {
            if (a.rfind("/I", 0) == 0 && a.size() > 2) {
                extraClangArgs.push_back("-I" + a.substr(2));
            } else if (a.rfind("/D", 0) == 0 && a.size() > 2) {
                extraClangArgs.push_back("-D" + a.substr(2));
            } else if (a.rfind("/std:", 0) == 0) {
                cppStd = normalizeStd(a.substr(5));
            } else {
                extraClangArgs.push_back(a);
            }
            continue;
        }

        if (a == "--") {
            afterDoubleDash = true;
        } else if (a == "-h" || a == "--help") {
            printUsage();
            return 0;
        } else if (a == "--list-checks") {
            doListChecks = true;
        } else if (a.rfind("--checks=", 0) == 0) {
            if (!opts.checksFilter.empty()) opts.checksFilter += ",";
            opts.checksFilter += a.substr(9);
        } else if (a == "--char-only") {
            opts.charOnly = true;
        } else if (a == "--check-headers") {
            opts.checkHeaders = true;
        } else if (a == "--show-clang-errors") {
            opts.showClangErrors = true;
        } else if (a == "--fail-on-clang-errors") {
            opts.failOnClangErrors = true;
        } else if (a == "--verbose") {
            verbose = true;
        } else if (a.rfind("--severity=", 0) == 0) {
            severity = a.substr(11);
            if (severity != "error" && severity != "warning") {
                std::cerr << "cpp-custom-rules: error: invalid --severity value '" << severity
                          << "' (expected 'error' or 'warning')\n";
                return 2;
            }
        } else if (a.rfind("--resource-dir=", 0) == 0) {
            resourceDir = a.substr(15);
        } else if (a.rfind("--include-dirs=", 0) == 0) {
            auto dirs = splitSemicolon(a.substr(15));
            includeDirs.insert(includeDirs.end(), dirs.begin(), dirs.end());
        } else if (a.rfind("--defines=", 0) == 0) {
            auto defs = splitSemicolon(a.substr(10));
            defines.insert(defines.end(), defs.begin(), defs.end());
        } else if (a.rfind("--std=", 0) == 0) {
            cppStd = normalizeStd(a.substr(6));
        } else if (a.rfind("--nonnull-func=", 0) == 0) {
            if (!parseNonNullSpec(a.substr(15), opts)) {
                std::cerr << "cpp-custom-rules: error: invalid --nonnull-func format '" << a
                          << "' (expected NAME:0,1)\n";
                return 2;
            }
        } else if (a.rfind("-I", 0) == 0 || a.rfind("/I", 0) == 0) {
            if (a.size() > 2) includeDirs.push_back(a.substr(2));
            else if (i + 1 < rawArgs.size()) includeDirs.push_back(rawArgs[++i]);
        } else if (a.rfind("-D", 0) == 0 || a.rfind("/D", 0) == 0) {
            if (a.size() > 2) defines.push_back(a.substr(2));
            else if (i + 1 < rawArgs.size()) defines.push_back(rawArgs[++i]);
        } else if (!a.empty() && a[0] == '-') {
            std::cerr << "cpp-custom-rules: error: unknown option '" << a << "'\n";
            return 2;
        } else {
            files.push_back(a);
        }
    }

    if (doListChecks) {
        listChecks(opts.checksFilter);
        return 0;
    }

    if (files.empty()) {
        std::cerr << "cpp-custom-rules: error: no input source files specified.\n";
        return 2;
    }

    if (verbose) {
        if (!resourceDir.empty()) {
            std::cout << "cpp-custom-rules: resource-dir " << resourceDir << "\n";
        }
        listChecks(opts.checksFilter);
    }

    std::vector<std::string> baseArgs;
    baseArgs.push_back("-fms-compatibility");
    baseArgs.push_back("-fms-extensions");
    baseArgs.push_back("-fno-delayed-template-parsing");
    baseArgs.push_back("-Wno-everything");

    if (!resourceDir.empty()) {
        baseArgs.push_back("-resource-dir=" + resourceDir);
    }

    for (const auto& dir : includeDirs) {
        baseArgs.push_back("-I" + dir);
    }
    for (const auto& def : defines) {
        baseArgs.push_back("-D" + def);
    }

    std::string envInclude = getEnvVar("INCLUDE");
    if (!envInclude.empty()) {
        for (const auto& dir : splitSemicolon(envInclude)) {
            baseArgs.push_back("-isystem");
            baseArgs.push_back(dir);
        }
    }

    for (const auto& a : extraClangArgs) {
        baseArgs.push_back(a);
    }

    AnalysisRunner runner(opts);
    std::vector<Diagnostic> allDiags;
    int parseFailures = 0;

    for (const auto& file : files) {
        if (!fs::exists(file)) {
            std::cerr << file << "(1,1): error CCR000: source file not found\n";
            ++parseFailures;
            continue;
        }

        std::vector<std::string> fileArgs = baseArgs;
        if (!isCFile(file)) {
            fileArgs.push_back("-x");
            fileArgs.push_back("c++");
            fileArgs.push_back(cppStd);
        }

        if (verbose) {
            std::cout << "cpp-custom-rules: analyzing " << file << "\n";
        }

        std::string err;
        if (!runner.analyzeFile(file, fileArgs, allDiags, err)) {
            std::cerr << file << "(1,1): error CCR000: " << err << "\n";
            ++parseFailures;
        } else if (!err.empty()) {
            std::cerr << file << "(1,1): warning CCR000: incomplete analysis: " << err;
        }
    }

    // The same inline function can appear in many translation units in this batch.
    std::set<std::tuple<std::string, unsigned, unsigned, std::string, std::string>> reported;
    for (const auto& d : allDiags) {
        if (opts.checkHeaders && !reported.emplace(d.file, d.line, d.column, d.code, d.message).second)
            continue;
        std::cout << d.file << "(" << d.line << "," << d.column << "): "
                  << severity << " " << d.code << ": " << d.message
                  << " [" << d.checkName << "]\n";
    }

    if (parseFailures > 0) return 2;
    if (!allDiags.empty() && severity == "error") return 1;
    return 0;
}

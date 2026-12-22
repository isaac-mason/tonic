#include "rc/preprocess.h"

#include <cctype>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "rc/files.h"

#if __has_include(<clang/Frontend/CompilerInstance.h>)
#include "driver.h"
#define RC_PREPROCESS_CLANG 1
#else
#define RC_PREPROCESS_CLANG 0
#endif

namespace rc {

std::string normalizeDiagnosticPath(std::string_view path) {
    while (path.size() > 2 && path.substr(0, 2) == "./") path.remove_prefix(2);
    return std::string(path);
}

namespace {

bool startsWith(std::string_view value, std::string_view prefix) {
    return value.size() >= prefix.size() && value.substr(0, prefix.size()) == prefix;
}

std::string directoryName(std::string_view path) {
    const size_t slash = path.find_last_of("/\\");
    if (slash == std::string_view::npos) return ".";
    if (slash == 0) return std::string(path.substr(0, 1));
    return std::string(path.substr(0, slash));
}

std::string normalizeTriple(std::string_view triple) {
    const size_t dash = triple.find('-');
    if (dash == std::string_view::npos) return std::string(triple);
    const std::string_view arch = triple.substr(0, dash);
    const std::string_view rest = triple.substr(dash + 1);
    if (rest == "windows-msvc") return std::string(arch) + "-pc-windows-msvc";
    return std::string(triple);
}

struct ParsedArguments {
    std::vector<std::string> clangArguments;
    std::optional<std::string> input;
    std::string errors;
};

ParsedArguments parseArguments(const std::vector<std::string> &argv) {
    ParsedArguments parsed;
    if (argv.empty()) {
        parsed.errors += "error: missing command name\n";
        return parsed;
    }

    std::vector<std::string> includeArguments;
    std::string triple = "x86_64-pc-windows-msvc";
    bool msvc = false;
    bool msExtensions = false;
    bool msExtensionsSet = false;
    bool noStandardIncludes = false;
    bool lineCommands = true;
    bool useLineDirectives = false;
    bool comments = false;
    bool gnucVersionSet = false;
    std::string gnucVersion;

    auto addValue = [&](std::string_view flag, std::string value) {
        includeArguments.emplace_back(flag);
        includeArguments.push_back(std::move(value));
    };

    bool positionalOnly = false;
    for (size_t i = 1; i < argv.size(); i++) {
        const std::string &argument = argv[i];
        if (!positionalOnly && argument == "--") {
            positionalOnly = true;
            continue;
        }
        if (!positionalOnly && argument.size() > 1 && argument[0] == '-') {
            if (argument == "-E") {
            } else if (argument == "--comments") {
                comments = true;
            } else if (argument == "-fuse-line-directives") {
                useLineDirectives = true;
            } else if (argument == "-fno-use-line-directives") {
                useLineDirectives = false;
            } else if (argument == "-P" || argument == "--no-line-commands") {
                lineCommands = false;
            } else if (argument == "-fms-extensions") {
                msExtensions = true;
                msExtensionsSet = true;
            } else if (argument == "-fno-ms-extensions") {
                msExtensions = false;
                msExtensionsSet = true;
            } else if (argument == "-nostdinc" || argument == "--no-standard-includes") {
                noStandardIncludes = true;
            } else if (startsWith(argument, "-fgnuc-version=")) {
                gnucVersionSet = true;
                gnucVersion = argument;
            } else if (startsWith(argument, "--target=")) {
                triple = normalizeTriple(std::string_view(argument).substr(9));
            } else if (argument == "--target") {
                if (i + 1 >= argv.size()) {
                    parsed.errors += "error: expected argument after --target\n";
                    return parsed;
                }
                triple = normalizeTriple(argv[++i]);
            } else if (startsWith(argument, "--emulate=")) {
                if (std::string_view(argument).substr(10) == "msvc") msvc = true;
            } else if (argument == "-D" || argument == "-U" || argument == "-I" || argument == "-isystem" ||
                       argument == "-iquote" || argument == "-idirafter" || argument == "-include" ||
                       argument == "-imacros") {
                if (i + 1 >= argv.size()) {
                    parsed.errors += "error: expected argument after " + argument + "\n";
                    return parsed;
                }
                addValue(argument, argv[++i]);
            } else {
                std::string_view prefix;
                for (const char *candidate : {"-isystem", "-iquote", "-idirafter", "-include", "-imacros", "-D", "-U", "-I"}) {
                    if (startsWith(argument, candidate) && argument.size() > std::string_view(candidate).size()) {
                        prefix = candidate;
                        break;
                    }
                }
                if (!prefix.empty()) {
                    addValue(prefix, argument.substr(prefix.size()));
                }
            }
            continue;
        }
        if (!parsed.input.has_value()) {
            const std::string_view view = argument;
            if ((view.size() >= 2 && view.substr(view.size() - 2) == ".o") ||
                (view.size() >= 4 && view.substr(view.size() - 4) == ".obj")) {
                continue;
            }
            parsed.input = argument;
        }
    }

    if (!parsed.input.has_value()) {
        parsed.errors += "error: no input files\n";
        return parsed;
    }

    std::vector<std::string> &args = parsed.clangArguments;
    args.push_back("-cc1");
    args.push_back("-E");
    args.push_back("-triple");
    args.push_back(triple);
    // Aro has no comment warning, so clang's default -Wcomment must not surface.
    args.push_back("-Wno-comment");
    if (msvc) {
        args.push_back("-fms-extensions");
        args.push_back("-fms-compatibility-version=19.33");
        args.push_back("-Wno-builtin-macro-redefined");
        args.push_back("-U__STDC__");
    } else if (msExtensionsSet) {
        args.push_back(msExtensions ? "-fms-extensions" : "-fno-ms-extensions");
    }
    if (gnucVersionSet) args.push_back(gnucVersion);
    if (noStandardIncludes) {
        args.push_back("-nobuiltininc");
        args.push_back("-nostdsysteminc");
    }
    if (comments) args.push_back("-C");
    if (lineCommands && useLineDirectives) args.push_back("-fuse-line-directives");
    args.insert(args.end(), includeArguments.begin(), includeArguments.end());
    if ((msvc || (msExtensionsSet && msExtensions)) && *parsed.input != "-") {
        args.push_back("-idirafter");
        args.push_back(directoryName(*parsed.input));
    }
    args.push_back("-x");
    args.push_back("c");
    args.push_back(*parsed.input);
    return parsed;
}

} // namespace

#if RC_PREPROCESS_CLANG

bool preprocess(const std::vector<std::string> &argv, std::string &output, std::string &errors, compile::Dependencies *dependencies) {
    ParsedArguments parsed = parseArguments(argv);
    if (!parsed.errors.empty()) {
        errors += parsed.errors;
        return false;
    }
    std::string seamOutput;
    std::string seamErrors;
    std::vector<std::string> files;
    if (!runClangPreprocessor(parsed.clangArguments, seamOutput, seamErrors, dependencies != nullptr ? &files : nullptr)) {
        errors += seamErrors;
        return false;
    }
    if (!seamErrors.empty()) {
        std::fwrite(seamErrors.data(), 1, seamErrors.size(), stderr);
        seamErrors.clear();
    }
    output += seamOutput;
    if (dependencies != nullptr) {
        for (std::string &file : files) dependencies->list.push_back(std::move(file));
    }
    return true;
}

#else

namespace {

struct FallbackMacro {
    std::string value;
};

std::string joinPath(std::string_view directory, std::string_view name) {
    if (name.empty() || name[0] == '/' || (name.size() > 1 && name[1] == ':')) return std::string(name);
    if (directory.empty()) return std::string(name);
    if (directory.back() == '/' || directory.back() == '\\') return std::string(directory) + std::string(name);
    return std::string(directory) + "/" + std::string(name);
}

bool fileExists(const std::string &path) {
    std::FILE *file = files::open(path.c_str(), "rb");
    if (file == nullptr) return false;
    std::fclose(file);
    return true;
}

bool readFile(const std::string &path, std::string &contents) {
    std::FILE *file = files::open(path.c_str(), "rb");
    if (file == nullptr) return false;
    char buffer[4096];
    size_t read = 0;
    while ((read = std::fread(buffer, 1, sizeof(buffer), file)) > 0) contents.append(buffer, read);
    std::fclose(file);
    return true;
}

bool isIdentifierStart(unsigned char c) {
    return std::isalpha(c) || c == '_';
}

bool isIdentifierPart(unsigned char c) {
    return std::isalnum(c) || c == '_';
}

class FallbackPreprocessor {
public:
    FallbackPreprocessor(const std::vector<std::string> &args, std::string &output, std::string &errors,
                         compile::Dependencies *dependencies)
        : output(output), errors(errors), dependencies(dependencies) {
        for (size_t i = 0; i < args.size(); i++) {
            const std::string &argument = args[i];
            if (argument == "-I" || argument == "-isystem" || argument == "-iquote" || argument == "-idirafter") {
                if (i + 1 < args.size()) includePaths.push_back(args[++i]);
            } else if (argument == "-D") {
                if (i + 1 < args.size()) define(args[++i]);
            } else if (argument == "-U") {
                if (i + 1 < args.size()) macros.erase(args[++i]);
            } else if (argument == "-fuse-line-directives") {
                useLineDirectives = true;
            } else if (argument == "-triple" || argument == "-x") {
                i += 1;
            } else if (argument == "-cc1" || argument == "-E" || argument == "-C" ||
                       startsWith(argument, "-fms") || startsWith(argument, "-fno-ms") ||
                       startsWith(argument, "-Wno") || startsWith(argument, "-U__") ||
                       startsWith(argument, "-nobuiltin") || startsWith(argument, "-nostdsystem") ||
                       startsWith(argument, "-fgnuc")) {
            } else if (argument.size() > 1 && argument[0] == '-') {
            } else {
                input = argument;
            }
        }
    }

    bool run() {
        if (!input.has_value()) {
            errors += "error: no input files\n";
            return false;
        }
        return processFile(*input, 0);
    }

private:
    void define(const std::string &definition) {
        const size_t equals = definition.find('=');
        if (equals == std::string::npos) {
            macros[definition] = FallbackMacro{"1"};
        } else {
            macros[definition.substr(0, equals)] = FallbackMacro{definition.substr(equals + 1)};
        }
    }

    static std::string_view trimLeft(std::string_view text) {
        size_t i = 0;
        while (i < text.size() && (text[i] == ' ' || text[i] == '\t')) i += 1;
        return text.substr(i);
    }

    static std::string_view trimRight(std::string_view text) {
        size_t end = text.size();
        while (end > 0 && (text[end - 1] == ' ' || text[end - 1] == '\t' || text[end - 1] == '\r')) end -= 1;
        return text.substr(0, end);
    }

    std::string expand(std::string_view line, int depth) const {
        if (depth > 16) return std::string(line);
        std::string result;
        size_t i = 0;
        while (i < line.size()) {
            unsigned char c = static_cast<unsigned char>(line[i]);
            if (isIdentifierStart(c)) {
                size_t start = i;
                i += 1;
                while (i < line.size() && isIdentifierPart(static_cast<unsigned char>(line[i]))) i += 1;
                std::string name(line.substr(start, i - start));
                auto found = macros.find(name);
                if (found != macros.end()) {
                    result += expand(found->second.value, depth + 1);
                } else {
                    result += name;
                }
            } else {
                result += line[i];
                i += 1;
            }
        }
        return result;
    }

    std::optional<std::string> resolveInclude(std::string_view name, bool angled, const std::string &includer) const {
        if (!angled) {
            const std::string sibling = joinPath(directoryName(includer), name);
            if (fileExists(sibling)) return sibling;
        }
        for (const std::string &directory : includePaths) {
            const std::string candidate = joinPath(directory, name);
            if (fileExists(candidate)) return candidate;
        }
        if (input.has_value() && *input != "-") {
            const std::string sourceDir = joinPath(directoryName(*input), name);
            if (fileExists(sourceDir)) return sourceDir;
        }
        return std::nullopt;
    }

    bool processFile(const std::string &path, int depth) {
        if (depth > 64) {
            errors += normalizeDiagnosticPath(path) + ":1:1: fatal error: include depth limit exceeded\n";
            return false;
        }
        std::string contents;
        if (!readFile(path, contents)) {
            errors += normalizeDiagnosticPath(path) + ":1:1: fatal error: unable to open file\n";
            return false;
        }
        if (dependencies != nullptr) dependencies->list.push_back(path);
        if (useLineDirectives) {
            output += "#line 1 \"";
            output += path;
            output += "\"\n";
        }
        size_t lineStart = 0;
        unsigned lineNumber = 1;
        while (lineStart <= contents.size()) {
            size_t lineEnd = contents.find('\n', lineStart);
            const bool hasNewline = lineEnd != std::string::npos;
            if (!hasNewline) lineEnd = contents.size();
            std::string_view raw = std::string_view(contents).substr(lineStart, lineEnd - lineStart);
            std::string_view line = raw;
            if (!line.empty() && line.back() == '\r') line = line.substr(0, line.size() - 1);
            const std::string_view trimmed = trimLeft(line);
            if (!trimmed.empty() && trimmed[0] == '#') {
                const std::string_view directive = trimLeft(trimmed.substr(1));
                size_t directiveEnd = 0;
                while (directiveEnd < directive.size() &&
                       isIdentifierPart(static_cast<unsigned char>(directive[directiveEnd]))) {
                    directiveEnd += 1;
                }
                const std::string_view name = directive.substr(0, directiveEnd);
                const std::string_view afterName = directive.substr(directiveEnd);
                const std::string_view rest = trimLeft(afterName);
                if (name == "define") {
                    size_t nameEnd = 0;
                    while (nameEnd < rest.size() && isIdentifierPart(static_cast<unsigned char>(rest[nameEnd]))) {
                        nameEnd += 1;
                    }
                    const std::string macroName(rest.substr(0, nameEnd));
                    const std::string_view afterMacroName = rest.substr(nameEnd);
                    const std::string_view trimmedAfterMacroName = trimLeft(afterMacroName);
                    const bool functionLike = !afterMacroName.empty() && afterMacroName[0] == '(';
                    if (!macroName.empty() && !functionLike) {
                        macros[macroName] = FallbackMacro{std::string(trimRight(trimmedAfterMacroName))};
                    }
                    output += "\n";
                } else if (name == "undef") {
                    size_t nameEnd = 0;
                    while (nameEnd < rest.size() && isIdentifierPart(static_cast<unsigned char>(rest[nameEnd]))) {
                        nameEnd += 1;
                    }
                    macros.erase(std::string(rest.substr(0, nameEnd)));
                    output += "\n";
                } else if (name == "include") {
                    const std::string_view target = trimLeft(rest);
                    bool angled = false;
                    size_t open = 0;
                    if (!target.empty() && target[0] == '"') {
                        open = 1;
                    } else if (!target.empty() && target[0] == '<') {
                        angled = true;
                        open = 1;
                    }
                    size_t close = std::string_view::npos;
                    if (open != 0) {
                        const char closing = angled ? '>' : '"';
                        close = target.find(closing, open);
                    }
                    if (open == 0 || close == std::string_view::npos) {
                        errors += normalizeDiagnosticPath(path) + ":" + std::to_string(lineNumber) + ":1: error: expected \"FILENAME\" or <FILENAME>\n";
                        return false;
                    }
                    const std::string_view targetName = target.substr(open, close - open);
                    const size_t quoteOffset = static_cast<size_t>(line.find_first_of("\"<", trimmed.data() - line.data()));
                    const unsigned column = static_cast<unsigned>(quoteOffset + 1);
                    std::optional<std::string> resolved = resolveInclude(targetName, angled, path);
                    if (!resolved.has_value()) {
                        errors += normalizeDiagnosticPath(path) + ":" + std::to_string(lineNumber) + ":" + std::to_string(column) +
                            ": fatal error: '" + std::string(targetName) + "' not found\n";
                        errors.append(line.data(), line.size());
                        errors += "\n";
                        errors.append(column > 0 ? column - 1 : 0, ' ');
                        errors += "^\n";
                        return false;
                    }
                    if (!processFile(*resolved, depth + 1)) return false;
                    if (useLineDirectives) {
                        output += "#line " + std::to_string(lineNumber + 1) + " \"";
                        output += path;
                        output += "\"\n";
                    }
                } else if (name == "error") {
                    errors += normalizeDiagnosticPath(path) + ":" + std::to_string(lineNumber) + ":1: error: ";
                    errors.append(rest.data(), rest.size());
                    errors += "\n";
                    return false;
                } else {
                    output += "\n";
                }
            } else {
                output += expand(line, 0);
                output += "\n";
            }
            lineNumber += 1;
            if (!hasNewline) break;
            lineStart = lineEnd + 1;
        }
        return true;
    }

    std::vector<std::string> includePaths;
    std::unordered_map<std::string, FallbackMacro> macros;
    std::string &output;
    std::string &errors;
    compile::Dependencies *dependencies;
    std::optional<std::string> input;
    bool useLineDirectives = false;
};

} // namespace

bool preprocess(const std::vector<std::string> &argv, std::string &output, std::string &errors, compile::Dependencies *dependencies) {
    ParsedArguments parsed = parseArguments(argv);
    if (!parsed.errors.empty()) {
        errors += parsed.errors;
        return false;
    }
    FallbackPreprocessor processor(parsed.clangArguments, output, errors, dependencies);
    return processor.run();
}

#endif

} // namespace rc

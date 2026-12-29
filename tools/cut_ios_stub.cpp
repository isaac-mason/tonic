#include "tool_support.h"

#include <map>
#include <set>

using namespace tool;

using Names = std::map<std::string, std::set<std::string>>;

static std::string unquoted(const std::string &word) {
    if (word.size() >= 2 && (word[0] == '\'' || word[0] == '"') && word.back() == word[0]) return word.substr(1, word.size() - 2);
    return word;
}

static std::vector<std::string> list_words(const std::string &text, size_t open, size_t &end) {
    std::vector<std::string> words;
    std::string word;
    for (size_t i = open + 1; i < text.size(); i++) {
        char c = text[i];
        if (c == ',' || c == ']' || c == ' ' || c == '\n') {
            if (!word.empty()) words.push_back(unquoted(word));
            word.clear();
            if (c == ']') {
                end = i + 1;
                return words;
            }
        } else {
            word += c;
        }
    }
    fatal("a list has no end");
}

static bool is_arm_mac(const std::vector<std::string> &targets) {
    for (const std::string &target : targets)
        if (target.compare(0, 5, "arm64") == 0 && target.size() > 6 && target.compare(target.size() - 6, 6, "-macos") == 0) return true;
    return false;
}

static Names read_arm_mac_names(const std::string &text) {
    Names names;
    std::string section;
    bool wanted = false;
    for (size_t start = 0; start < text.size();) {
        size_t line_end = text.find('\n', start);
        if (line_end == std::string::npos) line_end = text.size();
        std::string line = text.substr(start, line_end - start);
        size_t next = line_end + 1;
        size_t key_start = line.find_first_not_of(" -");
        size_t colon = line.find(':');
        if (line.compare(0, 3, "---") == 0 || line == "..." || key_start == std::string::npos) {
            start = next;
            continue;
        }
        if (colon == std::string::npos) fatal("not a line of a stub: " + line);
        std::string key = line.substr(key_start, colon - key_start);
        if (line[0] != ' ') section = key;
        size_t open = line.find('[', colon);
        std::vector<std::string> words;
        if (open != std::string::npos) {
            size_t end = 0;
            words = list_words(text, start + open, end);
            next = text.find('\n', end);
            next = next == std::string::npos ? text.size() : next + 1;
        }
        if (line[0] == ' ' && (section == "exports" || section == "reexports")) {
            if (key == "targets") {
                wanted = is_arm_mac(words);
            } else if (key == "symbols" || key == "weak-symbols" || key == "thread-local-symbols" || key == "objc-classes" || key == "objc-eh-types" || key == "objc-ivars") {
                if (wanted) names[key].insert(words.begin(), words.end());
            } else {
                fatal("unknown kind of name: " + key);
            }
        }
        start = next;
    }
    return names;
}

int main(int argc, char **argv) {
    if (argc != 4) fatal("usage: cut_ios_stub <libSystem.tbd> <target> <left-out names>");
    std::string stub;
    std::string left_out_text;
    if (!read_file(argv[1], stub)) fatal(std::string("unable to read '") + argv[1] + "'");
    if (!read_file(argv[3], left_out_text)) fatal(std::string("unable to read '") + argv[3] + "'");
    Names names = read_arm_mac_names(stub);

    std::istringstream left_out(left_out_text);
    for (std::string name; std::getline(left_out, name);) {
        size_t removed = 0;
        for (auto &kind : names) removed += kind.second.erase(name);
        if (removed != 1) fatal(std::string(argv[3]) + ": " + name + " is not a name of the Mac's libSystem");
    }

    std::string target = argv[2];
    std::string output = "--- !tapi-tbd\ntbd-version: 4\ntargets: [ " + target + " ]\ninstall-name: '/usr/lib/libSystem.B.dylib'\nexports:\n  - targets: [ " + target + " ]\n";
    for (const auto &kind : names) {
        std::string list;
        for (const std::string &name : kind.second) {
            // These tell the linker about older releases of macOS, not about a name.
            if (name.compare(0, 4, "$ld$") == 0) continue;
            list += (list.empty() ? "" : ",\n") + std::string("      '") + name + "'";
        }
        if (!list.empty()) output += "    " + kind.first + ": [\n" + list + "\n    ]\n";
    }
    write_output(output + "...\n");
    return 0;
}

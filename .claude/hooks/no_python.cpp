// Claude Code PreToolUse hook: refuses writing, editing or creating Python files (this project is C++ only).
// Reads the tool call as JSON on stdin; exit code 2 blocks the call and shows the message to the agent.
// --within <text>: only act when the file path, or the command or its working folder, contains that text
// (for a user-wide copy of this hook that should only guard one project folder).
// .claude/settings.json builds it on first use (and again when this file changes) with the system's c++ compiler.
#include <cstdio>
#include <iostream>
#include <iterator>
#include <map>
#include <regex>
#include <string>

namespace {

// The few fields the hook reads: top-level strings and the strings of "tool_input", by name.
struct Call {
    std::map<std::string, std::string> top, input;
};

// A small JSON reader: keeps the string members of the top object and of "tool_input", skips everything else.
struct Reader {
    const std::string &s;
    size_t i = 0;

    void space() { while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) ++i; }
    bool eat(char c) { space(); if (i < s.size() && s[i] == c) { ++i; return true; } return false; }

    static void utf8(std::string &out, unsigned c) {
        if (c < 0x80) out += char(c);
        else if (c < 0x800) { out += char(0xc0 | c >> 6); out += char(0x80 | (c & 0x3f)); }
        else if (c < 0x10000) { out += char(0xe0 | c >> 12); out += char(0x80 | (c >> 6 & 0x3f)); out += char(0x80 | (c & 0x3f)); }
        else { out += char(0xf0 | c >> 18); out += char(0x80 | (c >> 12 & 0x3f)); out += char(0x80 | (c >> 6 & 0x3f)); out += char(0x80 | (c & 0x3f)); }
    }
    bool hex4(unsigned &v) {
        if (i + 4 > s.size()) return false;
        v = 0;
        for (int k = 0; k < 4; ++k) {
            const char c = s[i++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= unsigned(c - '0');
            else if (c >= 'a' && c <= 'f') v |= unsigned(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= unsigned(c - 'A' + 10);
            else return false;
        }
        return true;
    }
    bool string(std::string &out) {
        if (!eat('"')) return false;
        while (i < s.size()) {
            const char c = s[i++];
            if (c == '"') return true;
            if (c != '\\') { out += c; continue; }
            if (i >= s.size()) return false;
            const char e = s[i++];
            switch (e) {
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            case 'u': {
                unsigned c1;
                if (!hex4(c1)) return false;
                if (c1 >= 0xd800 && c1 < 0xdc00 && i + 1 < s.size() && s[i] == '\\' && s[i + 1] == 'u') {
                    i += 2;
                    unsigned c2;
                    if (!hex4(c2)) return false;
                    c1 = 0x10000 + ((c1 - 0xd800) << 10) + (c2 - 0xdc00);
                }
                utf8(out, c1);
                break;
            }
            default: out += e;   // \" \\ \/
            }
        }
        return false;
    }
    // Any value; a string is stored in *keep, an object's string members in *members (one level only).
    bool value(std::string *keep, std::map<std::string, std::string> *members, std::map<std::string, std::string> *input) {
        space();
        if (i >= s.size()) return false;
        if (s[i] == '"') { std::string v; if (!string(v)) return false; if (keep) *keep = v; return true; }
        if (s[i] == '{') {
            ++i;
            if (eat('}')) return true;
            do {
                std::string key;
                if (!string(key) || !eat(':')) return false;
                std::string *k = members ? &(*members)[key] : nullptr;
                const bool sub = members && input && key == "tool_input";
                if (!value(k, sub ? input : nullptr, nullptr)) return false;
            } while (eat(','));
            return eat('}');
        }
        if (s[i] == '[') {
            ++i;
            if (eat(']')) return true;
            do { if (!value(nullptr, nullptr, nullptr)) return false; } while (eat(','));
            return eat(']');
        }
        while (i < s.size() && s[i] != ',' && s[i] != '}' && s[i] != ']' && s[i] != ' ' && s[i] != '\n' && s[i] != '\r' && s[i] != '\t')
            ++i;   // number, true, false, null
        return true;
    }
};

std::string lower_slashes(std::string t) {
    for (char &c : t) {
        if (c == '\\') c = '/';
        else if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    }
    return t;
}

}  // namespace

int main(int argc, char **argv) {
    std::string within;
    for (int a = 1; a + 1 < argc; ++a)
        if (std::string(argv[a]) == "--within") within = lower_slashes(argv[a + 1]);
    const auto in_scope = [&within](const std::string &text) {
        return within.empty() || lower_slashes(text).find(within) != std::string::npos;
    };

    const std::string text{std::istreambuf_iterator<char>(std::cin), std::istreambuf_iterator<char>()};
    Call call;
    Reader r{text};
    if (!r.value(nullptr, &call.top, &call.input))
        return 0;   // not a tool call this hook understands: let it through

    const std::string tool = call.top["tool_name"];
    const char *msg = "Blocked: this project is C++ only (see AGENTS.md). Do not write, edit or create Python. Write the change "
                      "in C++; to replace a Python tool, port it to C++ and delete the .py in its own commit.";
    const auto icase = std::regex::ECMAScript | std::regex::icase;

    if (tool == "Write" || tool == "Edit" || tool == "MultiEdit" || tool == "NotebookEdit") {
        std::string path = call.input["file_path"];
        if (path.empty()) path = call.input["notebook_path"];
        static const std::regex py_path(R"(\.(py|pyw|pyi|ipynb)$)", icase);
        if (std::regex_search(path, py_path) && in_scope(path)) { std::fprintf(stderr, "%s\n", msg); return 2; }
    } else if (tool == "Bash" || tool == "PowerShell") {
        const std::string cmd = call.input["command"];
        static const std::regex writes(
            R"((>>?|\btee\b|\bcp\b|\bmv\b|Copy-Item|Move-Item|Set-Content|Add-Content|Out-File|New-Item)[^|;&\r\n]*\.(py|pyw|pyi)\b)", icase);
        if (std::regex_search(cmd, writes) && (in_scope(cmd) || in_scope(call.top["cwd"]))) {
            std::fprintf(stderr, "%s\n", msg);
            return 2;
        }
    }
    return 0;
}

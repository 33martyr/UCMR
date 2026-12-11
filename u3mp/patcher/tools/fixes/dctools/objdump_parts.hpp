// dctools/objdump_parts.hpp: a GNU objdump disassembly of a large flat binary ("-D -b binary ..."), run in parts at once.
//
// One objdump over a game's text segment (about 9 MB) takes some 20 s on one core while the Havok-table steps wait for
// it. Here part k disassembles [start_k, start_{k+1} + overlap) on a thread of its own; the lines are then joined in
// the order the single run prints them. A linear disassembly that starts in the middle of an instruction finds the
// real instruction boundaries again after a few instructions: the joint is the first instruction at or after start_k
// that both part k - 1 and part k print with the same text, followed by the same lines up to the end of the
// check window. From there on both decode the same bytes from the same address, so part k's lines are the single
// run's lines. When no such joint is found (or a part fails), the whole binary is disassembled in one run instead.
#pragma once

#include <algorithm>
#include <cstdint>
#include <exception>
#include <functional>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace u3 {

namespace objdump_detail {

// "   1a2b3:\t..." -> 0x1a2b3 (a line of an instruction or of its byte dump); none for headers, labels and "..."
inline std::optional<uint64_t> line_address(const std::string &l) {
    size_t i = 0;
    while (i < l.size() && l[i] == ' ') i++;
    const size_t a = i;
    uint64_t v = 0;
    for (; i < l.size(); i++) {
        const char c = l[i];
        if (c >= '0' && c <= '9') v = v * 16 + uint64_t(c - '0');
        else if (c >= 'a' && c <= 'f') v = v * 16 + uint64_t(c - 'a' + 10);
        else break;
    }
    if (i == a || i + 1 >= l.size() || l[i] != ':' || l[i + 1] != '\t') return std::nullopt;
    return v;
}

// an instruction's own line (not the second line of a long byte dump): with raw bytes "addr:\tbytes\tinstruction"
inline bool instruction_line(const std::string &l, bool raw_bytes) {
    if (!line_address(l)) return false;
    return !raw_bytes || std::count(l.begin(), l.end(), '\t') >= 2;
}

}  // namespace objdump_detail

// cmd: objdump and its options, the binary last; size: the binary's length; run_lines(cmd, on_line) runs a program and
// hands it every stdout line (without the line end), giving the exit code. raw_bytes: the lines carry the byte dump
// (no --no-show-raw-insn). on_line gets the lines of one objdump run over the whole binary; the exit code is returned.
inline int objdump_in_parts(const std::vector<std::string> &cmd, uint64_t size, bool raw_bytes,
                            const std::function<int(const std::vector<std::string> &, const std::function<void(const std::string &)> &)> &run_lines,
                            const std::function<void(const std::string &)> &on_line) {
    using namespace objdump_detail;
    const uint64_t OVERLAP = 1 << 18, CHECK = 256;   // bytes past a part's end; lines that must agree after a joint
    const size_t parts = size < (uint64_t(4) << 20) ? 1 : std::min<size_t>(std::max(1u, std::thread::hardware_concurrency()), 16);
    if (parts > 1) {
        std::vector<uint64_t> start(parts + 1);
        for (size_t k = 0; k <= parts; k++) start[k] = size * k / parts;
        std::vector<std::vector<std::string>> out(parts);
        std::vector<int> rc(parts, -1);
        std::vector<std::exception_ptr> err(parts);
        std::vector<std::thread> th;
        for (size_t k = 0; k < parts; k++)
            th.emplace_back([&, k] {
                try {
                    std::vector<std::string> c(cmd.begin(), cmd.end() - 1);
                    c.push_back("--start-address=" + std::to_string(start[k]));
                    if (k + 1 < parts) c.push_back("--stop-address=" + std::to_string(std::min(size, start[k + 1] + OVERLAP)));
                    c.push_back(cmd.back());
                    rc[k] = run_lines(c, [&](const std::string &l) { out[k].push_back(l); });
                } catch (...) {
                    err[k] = std::current_exception();
                }
            });
        for (std::thread &t : th) t.join();
        bool ok = true;
        for (size_t k = 0; k < parts; k++) ok = ok && !err[k] && rc[k] == 0;
        // joint[k]: the index of the first line of part k that is used (part k - 1 ends right before the same line)
        std::vector<size_t> from(parts, 0), upto(parts, 0);
        for (size_t k = 1; ok && k < parts; k++) {
            const std::vector<std::string> &a = out[k - 1], &b = out[k];
            // part k - 1's lines by address from start[k] on (instruction lines only)
            size_t ia = 0;
            while (ia < a.size() && !(line_address(a[ia]) && *line_address(a[ia]) >= start[k])) ia++;
            bool found = false;
            for (size_t ib = 0; ib < b.size() && !found; ib++) {
                if (!instruction_line(b[ib], raw_bytes)) continue;
                const uint64_t addr = *line_address(b[ib]);
                if (addr + OVERLAP / 2 > start[k] + OVERLAP) break;   // too close to the end of part k - 1
                while (ia < a.size() && !(line_address(a[ia]) && *line_address(a[ia]) >= addr)) ia++;
                if (ia >= a.size() || a[ia] != b[ib] || !instruction_line(a[ia], raw_bytes)) continue;
                size_t n = 0;
                while (n < CHECK && ia + n < a.size() && ib + n < b.size() && a[ia + n] == b[ib + n]) n++;
                if (n < CHECK) continue;
                upto[k - 1] = ia;
                from[k] = ib;
                found = true;
            }
            ok = found;
        }
        if (ok) {
            upto[parts - 1] = out[parts - 1].size();
            for (size_t k = 0; k < parts; k++)
                for (size_t i = from[k]; i < upto[k]; i++) on_line(out[k][i]);
            return 0;
        }
    }
    return run_lines(cmd, on_line);
}

}  // namespace u3

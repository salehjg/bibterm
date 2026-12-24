#include "core/versions.hpp"

#include <algorithm>

namespace bt {

std::vector<json> current_versions(const json& file) {
    std::set<std::string> replaced;
    for (auto& version : file.at("versions"))
        for (auto& parent : version.at("parents")) replaced.insert(parent);
    std::vector<json> out;
    for (auto& version : file.at("versions"))
        if (!replaced.contains(version.at("id"))) out.push_back(version);
    return out;
}

std::set<std::string> lineage(const json& file, const std::string& version) {
    std::set<std::string> out{version};
    const json& versions = file.at("versions");
    for (auto it = versions.rbegin(); it != versions.rend(); ++it)  // parents always come before children
        if (out.contains(it->at("id")))
            for (auto& parent : it->at("parents")) out.insert(parent);
    return out;
}

using Lines = std::vector<std::string>;

static Lines split_lines(const std::string& text) {
    Lines out;
    for (size_t start = 0; start < text.size();) {
        const size_t end = std::min(text.find('\n', start), text.size() - 1) + 1;
        out.push_back(text.substr(start, end - start));
        start = end;
    }
    return out;
}

// For each line of `a`, the matching line of `b` in a longest common subsequence, or -1.
static std::vector<long> matches(const Lines& a, const Lines& b) {
    std::vector<long> out(a.size(), -1);
    size_t start = 0, a_end = a.size(), b_end = b.size();
    for (; start < std::min(a_end, b_end) && a[start] == b[start]; ++start)
        out[start] = static_cast<long>(start);
    for (; a_end > start && b_end > start && a[a_end - 1] == b[b_end - 1]; --a_end, --b_end)
        out[a_end - 1] = static_cast<long>(b_end - 1);
    const size_t rows = a_end - start, columns = b_end - start;
    if (rows * columns > 25'000'000) return out;  // too different to compare line by line

    std::vector<uint32_t> length((rows + 1) * (columns + 1));  // of the common subsequence from here on
    auto at = [&](size_t i, size_t j) -> uint32_t& { return length[i * (columns + 1) + j]; };
    for (size_t i = rows; i-- > 0;)
        for (size_t j = columns; j-- > 0;)
            at(i, j) =
                a[start + i] == b[start + j] ? at(i + 1, j + 1) + 1 : std::max(at(i + 1, j), at(i, j + 1));
    for (size_t i = 0, j = 0; i < rows && j < columns;) {
        if (a[start + i] == b[start + j])
            out[start + i++] = static_cast<long>(start + j++);
        else if (at(i + 1, j) >= at(i, j + 1))
            ++i;
        else
            ++j;
    }
    return out;
}

Merged merge(const std::string& base, const std::string& ours, const std::string& theirs,
             const std::string& our_name, const std::string& their_name) {
    const Lines base_lines = split_lines(base), a = split_lines(ours), b = split_lines(theirs);
    const std::vector<long> in_a = matches(base_lines, a), in_b = matches(base_lines, b);
    Merged out;
    auto part = [](const Lines& lines, size_t from, size_t to) {
        std::string text;
        for (size_t i = from; i < to; ++i) text += lines[i];
        return text;
    };
    auto own_line = [](std::string text) { return text.empty() || text.back() == '\n' ? text : text + "\n"; };
    // Lines that all three have divide the texts into pieces, which are merged one by one.
    for (size_t i = 0, ai = 0, bi = 0;;) {
        size_t next = i;
        while (next < base_lines.size() && (in_a[next] < 0 || in_b[next] < 0)) ++next;
        const bool last = next == base_lines.size();
        const size_t a_next = last ? a.size() : static_cast<size_t>(in_a[next]);
        const size_t b_next = last ? b.size() : static_cast<size_t>(in_b[next]);
        const std::string before = part(base_lines, i, next), mine = part(a, ai, a_next),
                          other = part(b, bi, b_next);
        if (mine == other || other == before) {
            out.text += mine;
        } else if (mine == before) {
            out.text += other;
        } else {
            out.text = own_line(out.text) + "<<<<<<< " + our_name + "\n" + own_line(mine) + "=======\n" +
                       own_line(other) + ">>>>>>> " + their_name + "\n";
            ++out.conflicts;
        }
        if (last) return out;
        out.text += base_lines[next];
        i = next + 1;
        ai = a_next + 1;
        bi = b_next + 1;
    }
}

}  // namespace bt

#include "core/bibtex.hpp"

#include <algorithm>
#include <array>
#include <map>
#include <optional>
#include <set>

namespace bt {
namespace {

// ---------- LaTeX accents and ASCII ----------

struct Accent {
    char command;
    const char *letters, *accented;
};
constexpr Accent kAccents[] = {
    {'"', "aeiouyAEIOUY", "äëïöüÿÄËÏÖÜŸ"},
    {'\'', "aceilnorsuyzACEILNORSUYZ", "áćéíĺńóŕśúýźÁĆÉÍĹŃÓŔŚÚÝŹ"},
    {'`', "aeiouAEIOU", "àèìòùÀÈÌÒÙ"},
    {'^', "aceghijosuwyACEGHIJOSUWY", "âĉêĝĥîĵôŝûŵŷÂĈÊĜĤÎĴÔŜÛŴŶ"},
    {'~', "ainouAINOU", "ãĩñõũÃĨÑÕŨ"},
    {'=', "aeiouAEIOU", "āēīōūĀĒĪŌŪ"},
    {'.', "cegzCEGIZ", "ċėġżĊĖĠİŻ"},
    {'u', "aegiouAEGIOU", "ăĕğĭŏŭĂĔĞĬŎŬ"},
    {'v', "cdenrstzCDENRSTZ", "čďěňřšťžČĎĚŇŘŠŤŽ"},
    {'c', "cgklnrstCGKLNRST", "çģķļņŗşţÇĢĶĻŅŖŞŢ"},
    {'k', "aeiuAEIU", "ąęįųĄĘĮŲ"},
    {'H', "ouOU", "őűŐŰ"},
    {'r', "auAU", "åůÅŮ"},
};
const std::map<std::string, std::pair<std::string, std::string>> kSymbols = {
    // LaTeX command: {letter, ASCII}
    {"ss", {"ß", "ss"}}, {"o", {"ø", "o"}},   {"O", {"Ø", "O"}},   {"l", {"ł", "l"}},   {"L", {"Ł", "L"}},
    {"ae", {"æ", "ae"}}, {"AE", {"Æ", "AE"}}, {"oe", {"œ", "oe"}}, {"OE", {"Œ", "OE"}}, {"aa", {"å", "a"}},
    {"AA", {"Å", "A"}},  {"i", {"i", "i"}},   {"j", {"j", "j"}},   {"dh", {"ð", "d"}},  {"th", {"þ", "th"}},
    {"dj", {"đ", "d"}},  {"DJ", {"Đ", "D"}}};

// The UTF-8 character that starts at `i`.
std::string character(std::string_view s, size_t i) {
    unsigned char c = static_cast<unsigned char>(s[i]);
    return std::string(s.substr(i, c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4));
}

std::optional<std::string> accented(char command, char letter) {
    for (auto& accent : kAccents) {
        if (accent.command != command) continue;
        std::string_view letters = accent.letters, results = accent.accented;
        for (size_t i = 0, at = 0; i < letters.size(); ++i) {
            std::string result = character(results, at);
            if (letters[i] == letter) return result;
            at += result.size();
        }
    }
    return std::nullopt;
}

bool is_letter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
bool is_space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

// \"{o} and {\"o} -> ö, \& -> &. Anything not known stays exactly as it was.
std::string from_latex(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size();) {
        const bool braced = s[i] == '{' && i + 1 < s.size() && s[i + 1] == '\\';  // {\"o}
        size_t at = braced ? i + 1 : i;
        if (s[at] != '\\' || at + 1 >= s.size()) {
            out += s[i++];
            continue;
        }
        const char command = s[++at];
        std::string result;
        if (std::string_view("&%#_").find(command) !=
            std::string_view::npos) {  // not \$: a bare $ starts a formula
            result = command;
            ++at;
        } else {
            size_t end = at + 1;
            while (is_letter(command) && end < s.size() && is_letter(s[end])) ++end;
            const std::string name = s.substr(at, end - at);
            if (auto symbol = kSymbols.find(name); symbol != kSymbols.end()) {
                at = end;
                if (at < s.size() && s[at] == ' ' && !braced)
                    ++at;
                else if (s.compare(at, 2, "{}") == 0)
                    at += 2;
                result = symbol->second.first;
            } else if (name.size() == 1) {
                size_t letter = end;
                while (letter < s.size() && s[letter] == ' ') ++letter;
                const bool inner = letter < s.size() && s[letter] == '{';
                letter += inner;
                const bool dotless = letter < s.size() && s[letter] == '\\';  // \'{\i} or \'\i
                letter += dotless;
                if (letter < s.size() && (!inner || s.compare(letter + 1, 1, "}") == 0))
                    if (auto found = accented(command, s[letter])) {
                        result = *found;
                        at = letter + 1 + inner;
                        if (dotless && !inner && !braced && at < s.size() && s[at] == ' ') ++at;
                    }
            }
        }
        if (result.empty() || (braced && s.compare(at, 1, "}") != 0)) {
            out += s[i++];
        } else {
            out += result;
            i = at + braced;
        }
    }
    return out;
}

const std::set<std::string> kVerbatim{"url", "doi", "eprint", "file"};  // never escaped

std::string to_latex(const std::string& s) {
    int depth = 0;
    bool balanced = true;
    for (char c : s) {
        depth += (c == '{') - (c == '}');
        balanced &= depth >= 0;
    }
    auto escaped = [&](size_t i) { return i > 0 && s[i - 1] == '\\'; };
    size_t dollars = 0;
    for (size_t i = 0; i < s.size(); ++i) dollars += s[i] == '$' && !escaped(i);
    const bool formulas = dollars % 2 == 0;  // otherwise a $ is just a $

    std::string out;
    bool formula = false;
    for (size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if ((c == '{' || c == '}') && (!balanced || depth != 0)) continue;  // would break the file
        if (c == '$' && !escaped(i) && formulas) formula = !formula;
        const bool special =
            std::string_view("&%#_").find(c) != std::string_view::npos || (c == '$' && !formulas);
        if (special && !formula && !escaped(i)) out += '\\';
        out += c;
    }
    return out;
}

// ---------- Names and dates ----------

constexpr std::array<const char*, 12> kMonths{"jan", "feb", "mar", "apr", "may", "jun",
                                              "jul", "aug", "sep", "oct", "nov", "dec"};

// Splits at `separator` outside braces.
std::vector<std::string> split(const std::string& s, const std::string& separator) {
    std::vector<std::string> out(1);
    int depth = 0;
    for (size_t i = 0; i < s.size();) {
        if (depth == 0 && s.compare(i, separator.size(), separator) == 0) {
            out.emplace_back();
            i += separator.size();
            continue;
        }
        depth += (s[i] == '{') - (s[i] == '}');
        out.back() += s[i++];
    }
    return out;
}

// "Ludwig van Beethoven" -> "van Beethoven, Ludwig". Names in braces are left alone.
std::string family_first(const std::string& name) {
    if (name.starts_with('{') || split(name, ",").size() > 1) return name;
    auto words = split(name, " ");
    if (words.size() < 2) return name;
    size_t family = words.size() - 1;
    for (size_t i = 1; i + 1 < words.size(); ++i)
        if (!words[i].empty() && words[i][0] >= 'a' && words[i][0] <= 'z') {
            family = i;
            break;
        }
    std::string first, last;
    for (size_t i = 0; i < words.size(); ++i) {
        std::string& part = i < family ? first : last;
        part += (part.empty() ? "" : " ") + words[i];
    }
    return last + ", " + first;
}

// ---------- Parser ----------

class Reader {
  public:
    explicit Reader(const std::string& input) : s_(input) {
        for (auto month : kMonths) strings_[month] = month;
    }

    BibFile read() {
        BibFile out;
        while ((at_ = s_.find('@', at_)) != s_.npos) {
            const size_t start = at_++;
            try {
                entry(out);
            } catch (const Error& e) {
                const auto line = 1 + std::count(s_.begin(), s_.begin() + static_cast<long>(start), '\n');
                out.problems.push_back("line " + std::to_string(line) + ": " + e.what());
                at_ = s_.find("\n@", start + 1);  // continue with the next entry
                if (at_ == s_.npos) break;
            }
        }
        return out;
    }

  private:
    char peek() {
        while (at_ < s_.size() && is_space(s_[at_])) ++at_;
        return at_ < s_.size() ? s_[at_] : '\0';
    }
    void expect(char c) {
        if (peek() != c) throw Error("invalid", std::string("expected ") + c);
        ++at_;
    }
    std::string word() {
        peek();
        const size_t start = at_;
        while (at_ < s_.size() && !is_space(s_[at_]) &&
               std::string_view("{}(),=\"#").find(s_[at_]) == std::string_view::npos)
            ++at_;
        return s_.substr(start, at_ - start);
    }

    std::string braced(char close) {  // at_ is just behind the opening character
        const size_t start = at_;
        for (int depth = 0; at_ < s_.size(); ++at_) {
            if (s_[at_] == '\\') {
                ++at_;
            } else if (s_[at_] == close && depth == 0) {
                return s_.substr(start, at_++ - start);
            } else {
                depth += (s_[at_] == '{') - (s_[at_] == '}');
            }
        }
        throw Error("invalid", "a value is not closed");
    }

    std::string value() {  // pieces joined with #
        std::string out;
        do {
            const char c = peek();
            if (c == '{' || c == '"') {
                ++at_;
                out += braced(c == '{' ? '}' : '"');
            } else {
                std::string name = word();
                if (name.empty()) throw Error("invalid", "a value is missing");
                auto known = strings_.find(lower(name));
                out += known == strings_.end() ? name : known->second;
            }
        } while (peek() == '#' && ++at_);
        std::string clean;  // line breaks and repeated spaces mean nothing in BibTeX
        for (char c : out)
            if (!is_space(c))
                clean += c;
            else if (!clean.empty() && clean.back() != ' ')
                clean += ' ';
        if (!clean.empty() && clean.back() == ' ') clean.pop_back();
        return clean;
    }

    void entry(BibFile& out) {
        const std::string type = lower(word());
        if (peek() != '{' && peek() != '(') return;  // an @ in ordinary text
        const char close = s_[at_++] == '{' ? '}' : ')';
        if (type == "comment" || type == "preamble") {
            braced(close);
            return;
        }
        if (type == "string") {
            std::string name = lower(word());
            expect('=');
            strings_[name] = value();
            expect(close);
            return;
        }
        std::string key = word();
        json fields = json::object();
        while (peek() == ',') {
            ++at_;
            if (peek() == close) break;
            std::string name = lower(word());
            if (name.empty()) throw Error("invalid", "a field name is missing in " + key);
            expect('=');
            fields[name] = value();
        }
        expect(close);
        out.entries.push_back({{"type", type}, {"citekey", key}, {"fields", convert(fields)}});
    }

    static json convert(const json& raw) {
        json fields = json::object();
        std::string year, month;
        for (auto& [name, field] : raw.items()) {
            std::string value = field;
            if (value.empty()) continue;
            if (name == "author" || name == "editor") {
                fields[name] = json::array();
                for (auto& person : split(value, " and ")) {
                    std::string clean = from_latex(person);
                    std::replace(clean.begin(), clean.end(), '~', ' ');  // J.~Doe
                    fields[name].push_back(family_first(clean));
                }
            } else if (name == "year") {
                year = value;
            } else if (name == "month") {
                month = lower(value);
            } else {
                fields[name] = kVerbatim.contains(name) ? value : from_latex(value);
            }
        }
        if (!year.empty() && !fields.contains("date")) {
            int number = 0;
            for (int i = 0; i < 12; ++i)
                if (month.starts_with(kMonths[static_cast<size_t>(i)]) || month == std::to_string(i + 1) ||
                    month == "0" + std::to_string(i + 1))
                    number = i + 1;
            fields["date"] = number ? year + (number < 10 ? "-0" : "-") + std::to_string(number) : year;
            if (!number && !month.empty()) fields["month"] = month;  // e.g. "spring": keep it
        }
        return fields;
    }

    const std::string& s_;
    size_t at_ = 0;
    std::map<std::string, std::string> strings_;
};

}  // namespace

BibFile read_bibtex(const std::string& input) { return Reader(input).read(); }

std::string write_bibtex(const json& entry) {
    std::string out =
        "@" + entry.at("type").get<std::string>() + "{" + entry.at("citekey").get<std::string>();
    auto add = [&](const std::string& name, const std::string& value) {
        out += ",\n  " + name + " = " + value;
    };
    for (auto& [name, field] : entry.at("fields").items()) {
        if (name == "date") {
            const std::string date = field.is_string() ? field.get<std::string>() : text(field);
            add("year", "{" + to_latex(date.substr(0, date.find('-'))) + "}");
            const int month = date.size() >= 7 && date[4] == '-' ? std::atoi(date.substr(5, 2).c_str()) : 0;
            if (month >= 1 && month <= 12) add("month", kMonths[static_cast<size_t>(month - 1)]);
            continue;
        }
        std::string value;
        if (field.is_array()) {
            const char* separator = name == "author" || name == "editor" ? " and " : ", ";
            for (auto& part : field) value += (value.empty() ? "" : separator) + to_latex(part);
        } else {
            value = field.is_string() ? field.get<std::string>() : text(field);
            if (!kVerbatim.contains(name)) value = to_latex(value);
        }
        add(name, "{" + value + "}");
    }
    return out + "\n}\n";
}

std::string to_ascii(const std::string& utf8) {
    static const std::map<std::string, std::string> table = [] {
        std::map<std::string, std::string> t;
        for (auto& accent : kAccents) {
            std::string_view results = accent.accented;
            for (size_t i = 0, at = 0; accent.letters[i]; ++i) {
                std::string letter = character(results, at);
                t[letter] = accent.letters[i];
                at += letter.size();
            }
        }
        for (auto& [command, symbol] : kSymbols) t[symbol.first] = symbol.second;
        return t;
    }();
    std::string out;
    for (size_t i = 0; i < utf8.size();) {
        std::string letter = character(utf8, i);
        i += letter.size();
        if (letter.size() == 1)
            out += letter;
        else if (auto known = table.find(letter); known != table.end())
            out += known->second;
    }
    return out;
}

std::string make_citekey(const json& fields) {
    auto words = [&](const json& value) {  // lowercase ASCII words
        std::vector<std::string> out(1);
        for (char c : lower(to_ascii(value.is_string() ? value.get<std::string>() : "")))
            if (is_letter(c) || (c >= '0' && c <= '9'))
                out.back() += c;
            else if (c != '\'' && c != '{' && c != '}' && !out.back().empty())
                out.emplace_back();
        if (out.back().empty()) out.pop_back();
        return out;
    };
    std::string key;
    for (auto name : {"author", "editor"}) {
        if (!key.empty() || !fields.contains(name) || !fields[name].is_array() || fields[name].empty())
            continue;
        const std::string person = family_first(fields[name][0]);
        for (auto& word : words(person.substr(0, person.find(',')))) key += word;
    }
    if (key.empty()) key = "anon";
    const std::string date = fields.value("date", json("")).is_string() ? fields.value("date", "") : "";
    if (date.size() >= 4 && date.find_first_not_of("0123456789") >= 4) key += date.substr(0, 4);
    static const std::set<std::string> skip{"a",   "an",  "the", "on",   "of",   "in",
                                            "for", "and", "to",  "with", "from", "by"};
    for (auto& word : words(fields.value("title", json(""))))
        if (!skip.contains(word)) return key + word;
    return key;
}

bool is_citekey(const std::string& key) {
    if (key.empty() || key.size() > 200) return false;
    for (char c : key)
        if (static_cast<unsigned char>(c) <= ' ' || c == 127 ||
            std::string_view("{}(),=\"#%~\\'").find(c) != std::string_view::npos)
            return false;
    return true;
}

}  // namespace bt

#include "core/query.hpp"

#include <algorithm>
#include <cctype>

namespace bt {
namespace {

struct Token {
    enum Type { term, open, close, either, negate, end } type = end;
    std::string field, value;
};

bool one_of(std::string_view set, char c) { return set.find(c) != set.npos; }

std::vector<Token> tokenize(const std::string& s) {
    std::vector<Token> out;
    size_t i = 0;
    auto quoted = [&] {  // s[i] is the opening quote
        size_t close = s.find('"', i + 1);
        if (close == s.npos) throw Error("invalid", "search: missing closing quote");
        std::string value = s.substr(i + 1, close - i - 1);
        i = close + 1;
        return value;
    };
    while (i < s.size()) {
        char c = s[i];
        if (c == ' ' || c == '\t' || c == '\n') {
            ++i;
        } else if (c == '(' || c == ')') {
            out.push_back({c == '(' ? Token::open : Token::close, "", ""});
            ++i;
        } else if (c == '-' && i + 1 < s.size() && s[i + 1] != ' ') {
            out.push_back({Token::negate, "", ""});
            ++i;
        } else if (c == '"') {
            out.push_back({Token::term, "", quoted()});
        } else {
            size_t start = i;
            while (i < s.size() && !one_of(" \t\n()\":", s[i])) ++i;
            std::string word = s.substr(start, i - start);
            if (i + 1 < s.size() && s[i] == ':' && !word.empty() && s[i + 1] != '/' && s[i + 1] != ' ') {
                ++i;
                std::string value;
                if (s[i] == '"') {
                    value = quoted();
                } else {
                    start = i;
                    while (i < s.size() && !one_of(" \t\n()\"", s[i])) ++i;
                    value = s.substr(start, i - start);
                }
                out.push_back({Token::term, lower(word), value});
            } else {
                while (i < s.size() && !one_of(" \t\n()\"", s[i])) ++i;  // e.g. a URL
                word = s.substr(start, i - start);
                out.push_back(word == "OR" ? Token{Token::either, "", ""} : Token{Token::term, "", word});
            }
        }
    }
    out.push_back({});
    return out;
}

class Parser {
  public:
    Parser(const std::string& input, const NameLookup& lookup, int depth)
        : tokens_(tokenize(input)), lookup_(lookup), depth_(depth) {}

    Query parse() {
        if (peek() == Token::end) return {"1", {}};
        query_.condition = any();
        if (peek() != Token::end) throw Error("invalid", "search: unexpected )");
        return query_;
    }

  private:
    Token::Type peek() const { return tokens_[at_].type; }

    std::string any() {
        std::string sql = all();
        while (peek() == Token::either) {
            ++at_;
            sql += " OR " + all();
        }
        return "(" + sql + ")";
    }

    std::string all() {
        std::string sql;
        while (peek() == Token::term || peek() == Token::open || peek() == Token::negate)
            sql += (sql.empty() ? "" : " AND ") + one();
        if (sql.empty()) throw Error("invalid", "search: something is missing around OR or ( )");
        return sql;
    }

    std::string one() {
        Token token = tokens_[at_++];
        if (token.type == Token::negate) {
            if (peek() != Token::term && peek() != Token::open)
                throw Error("invalid", "search: nothing after -");
            return "NOT " + one();
        }
        if (token.type == Token::open) {
            std::string sql = any();
            if (peek() != Token::close) throw Error("invalid", "search: missing )");
            ++at_;
            return sql;
        }
        return condition(token.field, token.value);
    }

    std::string value(const std::string& v) {
        query_.values.push_back(v);
        return "?";
    }

    // Every word must appear; the last one may be the start of a longer word.
    std::string full_text(const std::string& column, const std::string& words) {
        // "&" alone has nothing to look for and must not make "R & D" find nothing.
        if (std::ranges::all_of(words, [](unsigned char c) { return c < 0x80 && !std::isalnum(c); }))
            return "1";
        std::string phrase = "\"";
        for (char c : words) phrase += c == '"' ? std::string("\"\"") : std::string(1, c);
        phrase += "\"*";
        return "rowid IN (SELECT rowid FROM words WHERE words MATCH " +
               value(column.empty() ? phrase : "{" + column + "} : " + phrase) + ")";
    }

    // 2019, 2015..2022, 2015.. or ..2022; also works for full dates.
    std::string range(const std::string& expression, const std::string& v) {
        size_t dots = v.find("..");
        std::string from = v.substr(0, dots), to = dots == v.npos ? v : v.substr(dots + 2);
        std::string sql = expression + " != ''";
        if (!from.empty()) sql += " AND " + expression + " >= " + value(from);
        if (!to.empty()) sql += " AND " + expression + " <= " + value(to) + " || '~'";
        return "(" + sql + ")";
    }

    std::string any_id(const std::string& expression, const std::string& kind, const std::string& name) {
        std::string list;
        for (auto& id : lookup_(kind, name)) list += (list.empty() ? "" : ", ") + value(id);
        return expression + " IN (" + list + ")";
    }

    std::string condition(const std::string& field, const std::string& v) {
        if (field.empty() && v.starts_with('@')) {
            if (depth_ > 8) throw Error("invalid", "search: saved searches refer to each other");
            auto saved = lookup_("search", v.substr(1));
            Query inner = Parser(saved.at(0), lookup_, depth_ + 1).parse();
            query_.values.insert(query_.values.end(), inner.values.begin(), inner.values.end());
            return "(" + inner.condition + ")";
        }
        if (field.empty()) return full_text("", v);
        if (field == "title" || field == "author" || field == "note" || field == "text")
            return full_text(field, v);
        if (field == "tag")
            return "EXISTS (SELECT 1 FROM json_each(item.json, '$.tags') WHERE lower(value) = " +
                   value(lower(v)) + ")";
        if (field == "in")
            return "EXISTS (SELECT 1 FROM json_each(item.json, '$.collections') WHERE " +
                   any_id("value", "collection", v) + ")";
        if (field == "lib") return any_id("library", "library", v);
        if (field == "type") return "type = " + value(lower(v));
        if (field == "key") return "citekey = " + value(v);
        if (field == "year" || field == "date") return range("date", v);
        if (field == "added" || field == "modified") return range(field, v);
        if (field == "is" && v == "trashed") return "trashed";
        if (field == "is" && v == "conflict") return "conflict";
        if (field == "has" && v == "file") return "json_array_length(item.json, '$.files') > 0";
        if (field == "has" && v == "note")
            return "EXISTS (SELECT 1 FROM json_each(item.json, '$.files') WHERE json_extract(value, "
                   "'$.role') = 'note')";
        // The document was not identified for certain.
        if (field == "is" && v == "unsure") return "json_extract(item.json, '$.lookup') IS NOT NULL";
        if (field == "is") throw Error("invalid", "search: is: accepts trashed, conflict or unsure");
        if (field == "has") return "json_extract(item.json, " + value(path(v)) + ") IS NOT NULL";
        std::string sql = "ifnull(json_extract(item.json, " + value(path(field)) + "), '') LIKE ";
        return sql + value(like(v)) + " ESCAPE '\\'";  // a separate step: values must be added in order
    }

    static std::string path(const std::string& field) {
        if (field.find('"') != field.npos) throw Error("invalid", "search: bad field name");
        return "$.fields.\"" + field + "\"";
    }

    static std::string like(const std::string& v) {
        std::string out = "%";
        for (char c : v) out += c == '%' || c == '_' || c == '\\' ? std::string("\\") + c : std::string(1, c);
        return out + "%";
    }

    std::vector<Token> tokens_;
    const NameLookup& lookup_;
    int depth_;
    size_t at_ = 0;
    Query query_;
};

}  // namespace

Query parse_query(const std::string& input, const NameLookup& lookup) {
    return Parser(input, lookup, 0).parse();
}

}  // namespace bt

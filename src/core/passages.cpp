#include "core/passages.hpp"

#include <algorithm>
#include <cmath>
#include <set>

#include "core/documents.hpp"
#include "core/versions.hpp"

namespace bt {

std::vector<TextSource> text_sources(const json& item) {
    std::vector<TextSource> out;
    bool document = false;
    for (auto& file : item.at("files")) {
        const std::string name = file.at("name");
        if (!Documents::readable(name)) continue;
        document = document || file.at("role") != "note";
        for (auto& version : current_versions(file))
            out.push_back({version.at("hash"),
                           name,
                           file.at("role") == "note",
                           {{"id", file.at("id")}, {"name", name}}});
    }
    const json abstract = item.at("fields").value("abstract", json());
    if (!document && abstract.is_string())
        out.push_back({"abstract-" + sha256(abstract.get<std::string>()), "", false, nullptr});
    return out;
}

// ---------- Cutting ----------

// About 150 words. Signs of scripts such as Chinese count more, because each says more.
static size_t length(std::string_view s) {
    size_t out = 0;
    for (char c : s) {
        const auto byte = static_cast<unsigned char>(c);
        out += byte < 0x80 || (byte & 0xE0) == 0xC0 ? 1 : byte >= 0xE0 ? 3 : 0;
    }
    return out;
}

static std::vector<std::string> cut(const std::string& page) {
    constexpr size_t kLength = 900;
    std::vector<std::string> out;
    std::string passage;
    auto finish = [&] {
        if (passage.find_first_not_of(" \n") != passage.npos) out.push_back(passage);
        passage.clear();
    };
    for (size_t start = 0, end; start < page.size(); start = end) {
        // The next sentence, or a part of it if it is very long, as in tables.
        for (end = start + 1; end < page.size(); ++end) {
            const std::string_view before(page.data() + start, end - start);
            const bool sentence =
                before.ends_with('\n') || before.ends_with("。") || before.ends_with("！") ||
                before.ends_with("？") ||
                (page[end] == ' ' && std::string_view(".?!").find(page[end - 1]) != std::string_view::npos);
            if (sentence || (before.size() > kLength && page[end] == ' ') || before.size() > 3 * kLength)
                break;
        }
        while (end < page.size() && (static_cast<unsigned char>(page[end]) & 0xC0) == 0x80) ++end;
        const std::string sentence = page.substr(start, end - start);
        if (length(passage) + length(sentence) > kLength) finish();
        passage += sentence;
    }
    // A short rest belongs to what is before it.
    if (!out.empty() && length(passage) < kLength / 4)
        out.back() += passage;
    else
        finish();
    for (auto& p : out) {
        p.erase(p.find_last_not_of(" \n") + 1);
        p.erase(0, p.find_first_not_of(" \n"));
    }
    return out;
}

// ---------- Storing ----------

Passages::Passages(const fs::path& path, Database& db) : path_(path), db_(db) {
    try {
        open();
    } catch (const Error& e) {
        if (e.code != "damaged") throw;
        clear();
    }
}

void Passages::open() {
    FileLock lock(path_.string() + ".lock");
    sql_ = std::make_unique<Sqlite>(path_, false);
    sql_->exec(R"(
        CREATE TABLE IF NOT EXISTS document (id INTEGER PRIMARY KEY, key TEXT UNIQUE, model TEXT);
        CREATE VIRTUAL TABLE IF NOT EXISTS passage USING fts5(
            text, document UNINDEXED, page UNINDEXED, tokenize='unicode61 remove_diacritics 2');
        CREATE TABLE IF NOT EXISTS vector (passage INTEGER PRIMARY KEY, document INT, vector BLOB);)");
}

void Passages::clear() {
    sql_.reset();
    for (auto suffix : {"", "-wal", "-shm"}) fs::remove(path_.string() + suffix);
    open();
}

void Passages::replace_by(Passages& other) {
    sql_.reset();
    for (auto suffix : {"", "-wal", "-shm"}) fs::remove(path_.string() + suffix);
    other.sql_->run("VACUUM INTO ?", path_.string());
    open();
}

std::string Passages::model() {
    const std::string url = db_.setting("embedding_url"), name = db_.setting("embedding_model");
    return url.empty() || name.empty() ? url : name;
}

bool Passages::missing(const std::string& key) {
    const std::string wanted = model();
    if (wanted.empty() && db_.setting("ai_url").empty()) return false;
    auto row = sql_->query("SELECT model FROM document WHERE key = ?", key);
    return !row.step() || (!wanted.empty() && row.str(0) != wanted);
}

void Passages::add(const std::string& key, const json& pages) {
    Transaction transaction(*sql_);
    if (sql_->query("SELECT 1 FROM document WHERE key = ?", key).step()) return;
    sql_->run("INSERT INTO document (key, model) VALUES (?, '')", key);
    int64_t number = 0;
    for (auto& page : pages) {
        ++number;
        for (auto& passage : cut(page))
            sql_->run(
                "INSERT INTO passage (text, document, page) VALUES (?, (SELECT id FROM document WHERE key = "
                "?), ?)",
                passage, key, number);
    }
    transaction.commit();
}

std::vector<std::string> Passages::texts(const std::string& key) {
    std::vector<std::string> out;
    auto row = sql_->query(
        "SELECT text FROM passage WHERE document = (SELECT id FROM document WHERE key = ?) ORDER BY rowid",
        key);
    while (row.step()) out.push_back(row.str(0));
    return out;
}

// One byte for each number is precise enough for comparing, and much faster to read.
static std::string packed(const std::vector<float>& vector) {
    std::string out;
    for (float v : vector) out += static_cast<char>(std::lround(v * 127));
    return out;
}

void Passages::embed(const std::string& key, const std::vector<std::vector<float>>& vectors) {
    Transaction transaction(*sql_);
    std::vector<std::pair<int64_t, int64_t>> passages;
    {
        auto row = sql_->query(
            "SELECT rowid, document FROM passage WHERE document = (SELECT id FROM document WHERE key = ?) "
            "ORDER BY rowid",
            key);
        while (row.step()) passages.emplace_back(row.num(0), row.num(1));
    }
    if (passages.size() != vectors.size()) return;  // changed in the meantime
    for (size_t i = 0; i < vectors.size(); ++i)
        sql_->run("INSERT OR REPLACE INTO vector VALUES (?, ?, CAST(? AS BLOB))", passages[i].first,
                  passages[i].second, packed(vectors[i]));
    sql_->run("UPDATE document SET model = ? WHERE key = ?", model(), key);
    transaction.commit();
}

// ---------- Finding ----------

// Any of the words may match; the ranking prefers passages with many and rare ones.
static std::string any_word(const std::string& question) {
    std::string out, word;
    for (char c : question + " ")
        if (static_cast<unsigned char>(c) >= 0x80 || std::isalnum(static_cast<unsigned char>(c)))
            word += c;
        else if (!word.empty())
            out += (out.empty() ? "\"" : " OR \"") + std::exchange(word, "") + "\"";
    return out;
}

std::vector<Passages::Hit> Passages::find(const std::string& question, const std::vector<float>& vector,
                                          const std::vector<std::string>& keys, size_t limit) {
    constexpr size_t kConsidered = 100;
    json allowed = json::array();
    std::set<int64_t> allowed_vectors;
    const std::string wanted_model = model();
    {
        auto row = sql_->query("SELECT id, model FROM document WHERE key IN (SELECT value FROM json_each(?))",
                               text(json(keys)));
        while (row.step()) {
            allowed.push_back(row.num(0));
            if (row.str(1) == wanted_model) allowed_vectors.insert(row.num(0));
        }
    }
    // Two rankings are combined by position, because their numbers cannot be compared.
    std::map<int64_t, double> scores;
    auto add = [&](size_t position, int64_t passage) {
        scores[passage] += 1.0 / (60.0 + static_cast<double>(position));
    };
    if (const std::string words = any_word(question); !words.empty()) {
        auto row = sql_->query(
            "SELECT rowid FROM passage WHERE passage MATCH ? AND document IN (SELECT value FROM "
            "json_each(?)) "
            "ORDER BY rank LIMIT ?",
            "text : (" + words + ")", text(allowed), static_cast<int64_t>(kConsidered));
        for (size_t position = 0; row.step(); ++position) add(position, row.num(0));
    }
    if (!vector.empty() && !allowed_vectors.empty()) {
        const std::string wanted = packed(vector);
        std::vector<std::pair<int, int64_t>> all;
        auto row = sql_->query("SELECT passage, document, vector FROM vector");
        while (row.step()) {
            if (!allowed_vectors.contains(row.num(1))) continue;
            const std::string_view other = row.bytes(2);
            if (other.size() != wanted.size()) continue;
            int sum = 0;
            for (size_t i = 0; i < wanted.size(); ++i)
                sum += static_cast<signed char>(wanted[i]) * static_cast<signed char>(other[i]);
            all.emplace_back(sum, row.num(0));
        }
        const size_t best = std::min(kConsidered, all.size());
        std::ranges::partial_sort(all, all.begin() + static_cast<long>(best), std::greater());
        for (size_t position = 0; position < best; ++position) add(position, all[position].second);
    }
    std::vector<std::pair<double, int64_t>> ranked;
    for (auto& [passage, score] : scores) ranked.emplace_back(score, passage);
    std::ranges::sort(ranked, std::greater());
    std::vector<Hit> out;
    for (auto& [score, passage] : ranked) {
        if (out.size() == limit) break;
        auto row = sql_->query(
            "SELECT key, text, page FROM passage JOIN document ON document.id = passage.document "
            "WHERE passage.rowid = ?",
            passage);
        if (row.step()) out.push_back({row.str(0), row.str(1), static_cast<int>(row.num(2)), score});
    }
    return out;
}

void Passages::forget_if(const std::function<bool(const std::string& key)>& condition) {
    Transaction transaction(*sql_);
    std::vector<int64_t> gone;
    {
        auto row = sql_->query("SELECT id, key FROM document");
        while (row.step())
            if (condition(row.str(1))) gone.push_back(row.num(0));
    }
    for (int64_t id : gone) {
        sql_->run("DELETE FROM vector WHERE document = ?", id);
        sql_->run("DELETE FROM passage WHERE document = ?", id);
        sql_->run("DELETE FROM document WHERE id = ?", id);
    }
    transaction.commit();
}

}  // namespace bt

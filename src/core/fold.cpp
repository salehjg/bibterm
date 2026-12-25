#include "core/fold.hpp"

#include <sqlite3.h>

#include "core/util.hpp"

namespace bt {
namespace {

// The rules for all scripts are in SQLite's search tokenizer.
struct Tokenizer {
    sqlite3* db = nullptr;
    fts5_tokenizer functions{};
    Fts5Tokenizer* self = nullptr;

    Tokenizer() {
        fts5_api* api = nullptr;
        sqlite3_stmt* statement = nullptr;
        sqlite3_open(":memory:", &db);
        sqlite3_prepare_v2(db, "SELECT fts5(?1)", -1, &statement, nullptr);
        sqlite3_bind_pointer(statement, 1, &api, "fts5_api_ptr", nullptr);
        sqlite3_step(statement);
        sqlite3_finalize(statement);
        void* context = nullptr;
        const char* options[] = {"remove_diacritics", "2"};
        if (!api || api->xFindTokenizer(api, "unicode61", &context, &functions) != SQLITE_OK ||
            functions.xCreate(context, options, 2, &self) != SQLITE_OK)
            throw Error("failed", "the text tokenizer is missing");
    }
};

}  // namespace

static std::string words(const std::string& text, const std::string& separator) {
    static const Tokenizer tokenizer;
    std::pair<std::string, const std::string&> out{"", separator};
    auto add = [](void* target, int, const char* token, int size, int, int) {
        auto& [all, between] = *static_cast<decltype(out)*>(target);
        if (!all.empty()) all += between;
        all.append(token, static_cast<size_t>(size));
        return SQLITE_OK;
    };
    tokenizer.functions.xTokenize(tokenizer.self, &out, FTS5_TOKENIZE_DOCUMENT, text.c_str(),
                                  static_cast<int>(text.size()), add);
    return out.first;
}

std::string fold(const std::string& text) { return words(text, ""); }
std::string sort_key(const std::string& text) { return words(text, " "); }

size_t weight(const std::string& folded) {
    size_t total = 0;
    for (unsigned char c : folded)
        if ((c & 0xC0) != 0x80) total += c >= 0xE3 ? 3 : 1;  // characters, not bytes
    return total;
}

}  // namespace bt

#pragma once
#define DOCTEST_CONFIG_TREAT_CHAR_STAR_AS_STRING
#include <doctest.h>
#include <unistd.h>

#include <functional>
#include <set>
#include <thread>

#include "engine/engine.hpp"

using namespace bt;

// A new data folder on the build disk (not in RAM, so that flushing is real), removed afterwards.
struct Folder {
    fs::path path = fs::current_path() / ("test-" + new_id());
    ~Folder() {
        // An engine may have left a process that still reads documents here.
        std::error_code error;
        for (int i = 0; i < 100 && (fs::remove_all(path, error), error); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    operator const fs::path&() const { return path; }
};

inline std::string code_of(const std::function<void()>& action) {
    try {
        action();
    } catch (const Error& e) {
        return e.code;
    }
    return "no error";
}

inline json make(Engine& e, const std::string& title, json more = json::object()) {
    json item{{"fields", {{"title", title}}}};
    item.merge_patch(more);
    return e.create("item", item);
}

inline std::string store(Engine& e, const std::string& content) {
    FileStore::Writer writer(e.files());
    writer.write(content);
    return writer.finish();
}

inline std::set<std::string> keys(Engine& e, const std::string& query) {
    std::set<std::string> out;
    const json found = e.search(query, "title", -1, 0);
    for (auto& item : found["items"]) out.insert(item["citekey"]);
    CHECK(found["total"] == out.size());
    return out;
}

using Keys = std::set<std::string>;

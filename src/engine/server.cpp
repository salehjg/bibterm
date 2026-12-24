#include "engine/server.hpp"

#include <chrono>
#include <fstream>
#include <map>
#include <optional>

namespace bt {
namespace {

struct Request {
    Engine& engine;
    Channel& channel;
    const json& params;
    fs::path body = {};  // set by a handler whose answer includes a file, or a part of one
    uint64_t offset = 0, length = 0;

    std::string str(const char* name) const { return params.at(name).get<std::string>(); }
    std::string str(const char* name, const char* fallback) const { return params.value(name, fallback); }
};

// Waits until any client changes something. Another request, or the end of the connection, ends the wait
// early.
json wait_for_changes(Request& r) {
    using Clock = std::chrono::steady_clock;
    const auto end = Clock::now() + std::chrono::seconds(r.params.value("timeout", 60));
    int64_t last = r.params.value("after", r.engine.last_change());
    for (;;) {
        const json changes = r.engine.changes(last);
        if (!changes.empty()) last = changes.back()["seq"];
        if (!changes.empty() || Clock::now() >= end || r.channel.readable(250))
            return {{"last", last}, {"changes", changes}};
    }
}

json put_blob(Request& r) {
    FileStore::Writer writer(r.engine.files());
    r.channel.read_body([&](std::string_view piece) { writer.write(piece); });
    return {{"hash", writer.finish()}};
}

json get_blob(Request& r) {
    const std::string hash = r.str("hash");
    if (!r.engine.files().has(hash)) throw Error("not_found", "there is no such file");
    r.body = r.engine.files().path(hash);
    const uint64_t size = fs::file_size(r.body);
    r.offset = std::min(r.params.value("offset", uint64_t{0}), size);
    r.length = std::min(r.params.value("length", size), size - r.offset);
    return {{"size", size}};
}

using Handler = json (*)(Request&);
const std::map<std::string, Handler> kMethods{
    {"hello",
     [](Request& r) {
         r.engine.device = r.str("device", "unknown");
         json methods = json::array();
         for (auto& [name, handler] : kMethods) methods.push_back(name);
         return json{{"protocol", 1},
                     {"version", BIBTERM_VERSION},
                     {"data", r.engine.identity()},
                     {"methods", methods}};
     }},
    {"changes.wait", wait_for_changes},
    {"record.get", [](Request& r) { return r.engine.get(r.str("kind"), r.str("id")); }},
    {"record.list", [](Request& r) { return r.engine.list(r.str("kind")); }},
    {"record.create",
     [](Request& r) {
         return r.engine.create(r.str("kind"), r.params.at("record"), r.params.value("files", json::array()));
     }},
    {"record.edit",
     [](Request& r) { return r.engine.edit(r.str("kind"), r.str("id"), r.params.at("changes")); }},
    {"record.remove",
     [](Request& r) {
         r.engine.remove(r.str("kind"), r.str("id"));
         return json(true);
     }},
    {"record.history", [](Request& r) { return r.engine.history(r.str("kind"), r.str("id")); }},
    {"record.undo", [](Request& r) { return r.engine.undo(r.str("kind"), r.str("id")); }},
    {"item.search",
     [](Request& r) {
         return r.engine.search(r.str("query", ""), r.str("sort", "-added"), r.params.value("limit", 100),
                                r.params.value("offset", 0));
     }},
    {"item.count", [](Request& r) { return r.engine.count(r.str("query", ""), r.str("by")); }},
    {"type.get", [](Request& r) { return r.engine.type(r.str("id")); }},
    {"collection.find",
     [](Request& r) {
         return r.engine.collection(r.str("library", "main"), r.str("path"), r.params.value("create", false));
     }},
    {"blob.put", put_blob},
    {"blob.get", get_blob},
    {"file.add", [](Request& r) { return r.engine.add_file(r.str("item"), r.params.at("file")); }},
    {"file.commit",
     [](Request& r) {
         return r.engine.commit_file(r.str("item"), r.str("file"), r.str("hash"), r.params.at("parents"));
     }},
    {"file.edit", [](Request& r) { return r.engine.edit_file(r.str("item"), r.str("file"), r.params); }},
    {"file.pick",
     [](Request& r) { return r.engine.pick_version(r.str("item"), r.str("file"), r.str("version")); }},
    {"file.keep-both", [](Request& r) { return r.engine.keep_both(r.str("item"), r.str("file")); }},
    {"file.merge", [](Request& r) { return r.engine.merge_file(r.str("item"), r.str("file")); }},
    {"bibtex.import",
     [](Request& r) {
         return r.engine.import_bibtex(r.str("text"), r.params.value("defaults", json::object()));
     }},
    {"bibtex.export", [](Request& r) { return json(r.engine.export_bibtex(r.str("query", ""))); }},
    {"check", [](Request& r) { return r.engine.check(r.params.value("repair", false)); }},
    {"reindex",
     [](Request& r) {
         r.engine.reindex();
         return json(true);
     }},
};

}  // namespace

void serve(Channel& channel, const std::function<Engine&()>& engine) {
    channel.greet();
    while (auto message = channel.receive()) {
        json answer{{"jsonrpc", "2.0"}, {"id", message->value("id", json())}};
        auto fail = [&](const std::string& code, const std::string& what, const json& data = nullptr) {
            answer.erase("result");
            answer["error"] = {
                {"code", -32000}, {"message", what}, {"data", {{"code", code}, {"detail", data}}}};
        };
        std::optional<Request> request;
        try {
            const std::string method = message->value("method", "");
            const json params = message->value("params", json::object());
            auto handler = kMethods.find(method);
            if (handler == kMethods.end()) throw Error("invalid", "unknown method: " + method);
            request.emplace(Request{engine(), channel, params});
            answer["result"] = handler->second(*request);
        } catch (const Error& e) {
            fail(e.code, e.what(), e.data);
        } catch (const json::exception& e) {
            fail("invalid", e.what());
        } catch (const std::exception& e) {
            fail("failed", e.what());
        }
        if (answer.contains("error") || !request || request->body.empty()) {
            channel.send(answer);
        } else {
            std::ifstream in(request->body, std::ios::binary);
            in.seekg(static_cast<std::streamoff>(request->offset));
            channel.send(answer, in, request->length);
        }
    }
}

}  // namespace bt

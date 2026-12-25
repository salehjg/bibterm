#include "engine/server.hpp"

#include "engine/location.hpp"

#include <chrono>
#include <fstream>
#include <map>
#include <optional>
#include <sstream>

namespace bt {
namespace {

struct Request {
    Engine& engine;
    Channel& channel;
    const json& params;
    std::unique_ptr<std::istream> body = nullptr;  // set by a handler whose answer includes a file
    uint64_t length = 0;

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

json missing_blobs(Request& r) {
    json out = json::array();
    for (auto& hash : r.params.at("hashes"))
        if (!r.engine.files().has(hash)) out.push_back(hash);
    return out;
}

json get_blob(Request& r) {
    const std::string hash = r.str("hash");
    if (!r.engine.files().has(hash)) throw Error("not_found", "there is no such file");
    const fs::path path = r.engine.files().path(hash);
    const uint64_t size = fs::file_size(path), offset = std::min(r.params.value("offset", uint64_t{0}), size);
    r.length = std::min(r.params.value("length", size), size - offset);
    r.body = std::make_unique<std::ifstream>(path, std::ios::binary);
    r.body->seekg(static_cast<std::streamoff>(offset));
    return {{"size", size}, {"hash", hash}};
}

// ---------- Backup ----------

// Its content is not needed any more once this process is done with it.
struct TemporaryFile {
    fs::path path;
    ~TemporaryFile() {
        std::error_code ignored;
        for (auto suffix : {"", "-wal", "-shm", "-journal"}) fs::remove(path.string() + suffix, ignored);
    }
};

json get_snapshot(Request& r) {
    const TemporaryFile copy{r.engine.cache() / ("snapshot-" + new_id())};
    const json manifest = r.engine.snapshot(copy.path);
    r.body = std::make_unique<std::ifstream>(copy.path, std::ios::binary);
    r.length = manifest["size"];
    return manifest;
}

// First the contents are uploaded with blob.put, then this puts the records in place, all or nothing.
json restore_snapshot(Request& r) {
    r.engine.require_new();
    if (r.params.value("check", false)) return true;  // to know before a long upload
    const TemporaryFile copy{r.engine.cache() / ("snapshot-" + new_id())};
    Sha256 sum;
    {
        std::ofstream out(copy.path, std::ios::binary);
        r.channel.read_body([&](std::string_view piece) {
            sum.update(piece);
            out.write(piece.data(), static_cast<std::streamsize>(piece.size()));
        });
        if (!out.flush()) throw Error("failed", "cannot write the snapshot");
    }
    if (sum.hex() != r.str("hash")) throw Error("damaged", "this snapshot is damaged");
    return r.engine.restore(copy.path);
}

// ---------- Reading documents: {"hash", "name"} say which one, and the name what kind it is ----------

json page_image(Request& r) {
    std::string image = r.engine.documents().image(r.str("hash"), r.str("name"), r.params.at("page"),
                                                   r.params.value("dpi", 100.0));
    r.length = image.size();
    r.body = std::make_unique<std::istringstream>(std::move(image));
    return {{"size", r.length}};
}

json page_text(Request& r) {
    const int page = r.params.at("page");
    const json document = r.engine.documents().read(r.str("hash"), r.str("name"), page, page);
    if (document.size() < 2) throw Error("not_found", "there is no page " + std::to_string(page));
    return document[1];
}

json outline(Request& r) {
    json document = r.engine.documents().read(r.str("hash"), r.str("name"), 1, 0);
    document[0].erase("xmp");
    return document[0];
}

json annotations(Request& r) {
    json out = json::array();
    for (auto& page : r.engine.documents().read(r.str("hash"), r.str("name"), 1, 100'000))
        for (json annotation : page.value("annotations", json::array())) {
            annotation["page"] = page["page"];
            out.push_back(annotation);
        }
    return out;
}

json document_text(Request& r) {
    if (!r.engine.documents().has_text(r.str("hash")))
        r.engine.documents().extract(r.str("hash"), r.str("name"), "");
    return r.engine.documents().text(r.str("hash"));
}

// ---------- Answers of a language model ----------

// With "stream": true the client gets the answer in pieces while it is written, as messages without an ID:
// {"method": "ai.text", "params": {"text": ...}}. Another request, or the end of the connection, stops it.
Receiver live(Request& r) {
    return [&channel = r.channel, stream = r.params.value("stream", false)](std::string_view piece) {
        if (stream && !piece.empty())
            channel.send({{"jsonrpc", "2.0"}, {"method", "ai.text"}, {"params", {{"text", piece}}}});
        return !channel.readable(0);
    };
}

// Says how far it is about three times a second, as messages without an ID like those above. The end of the
// connection stops it.
json move_data(Request& r) {
    using Clock = std::chrono::steady_clock;
    const fs::path path = full_path(r.str("path"));
    auto next = Clock::now();
    json out = r.engine.move(path, [&](size_t done, size_t all) {
        if (r.params.value("stream", false) && Clock::now() >= next) {
            r.channel.send(
                {{"jsonrpc", "2.0"},
                 {"method", "progress"},
                 {"params", {{"text", std::to_string(done) + " of " + std::to_string(all) + " files"}}}});
            next = Clock::now() + std::chrono::milliseconds(300);
        }
        return !r.channel.readable(0);
    });
    out["used"] = !r.engine.folder_is_given;
    if (out["used"]) use_data(path);
    return out;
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
    {"collection.tree", [](Request& r) { return r.engine.tree(r.str("library", "")); }},
    {"collection.find",
     [](Request& r) {
         return r.engine.collection(r.str("library", "main"), r.str("path"), r.params.value("create", false));
     }},
    {"blob.put", put_blob},
    {"blob.get", get_blob},
    {"blob.missing", missing_blobs},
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
    {"file.outline", outline},
    {"file.annotations", annotations},
    {"file.text", document_text},
    {"page.text", page_text},
    {"page.image", page_image},
    {"item.import",
     [](Request& r) {
         return r.engine.import_item(r.params.at("source"), r.params.value("defaults", json::object()),
                                     r.params.value("again", false), r.params.value("later", false));
     }},
    {"item.lookup", [](Request& r) { return r.engine.look_up(r.str("id")); }},
    {"item.merge", [](Request& r) { return r.engine.merge_items(r.str("id"), r.str("into")); }},
    {"item.accept", [](Request& r) { return r.engine.accept(r.str("id"), r.str("suggestion", "")); }},
    {"item.citations", [](Request& r) { return r.engine.citations(r.params); }},
    {"item.duplicates", [](Request& r) { return r.engine.duplicates(); }},
    {"work.status", [](Request& r) { return r.engine.work_status(); }},
    {"bibtex.import",
     [](Request& r) {
         return r.engine.import_bibtex(r.str("text"), r.params.value("defaults", json::object()));
     }},
    {"bibtex.export", [](Request& r) { return json(r.engine.export_bibtex(r.str("query", ""))); }},
    {"csl.export", [](Request& r) { return r.engine.export_csl(r.str("query", "")); }},
    {"snapshot.get", get_snapshot},
    {"snapshot.restore", restore_snapshot},
    {"backup.check", [](Request& r) { return r.engine.check_backup_place(r.str("folder"), r.str("probe")); }},
    {"backup.done",
     [](Request& r) {
         r.engine.backup_done(r.params.at("last"));
         return json(true);
     }},
    {"ai.status", [](Request& r) { return r.engine.ai_status(); }},
    {"ai.search",
     [](Request& r) {
         return r.engine.passages(r.str("question"), r.str("query", ""), r.params.value("limit", size_t{10}));
     }},
    {"ai.ask", [](Request& r) { return r.engine.ask(r.str("question"), r.str("query", ""), live(r)); }},
    {"ai.summary", [](Request& r) { return json(r.engine.summarize(r.str("id"), live(r))); }},
    {"ai.tags", [](Request& r) { return r.engine.suggest_tags(r.str("id")); }},
    {"setting.list", [](Request& r) { return r.engine.settings(); }},
    {"data.info",
     [](Request& r) {
         json out = describe_data(r.engine.folder());
         out["items"] = r.engine.search("", "added", 0, 0)["total"];
         return out;
     }},
    {"data.create",
     [](Request& r) {
         const fs::path path = full_path(r.str("path"));
         create_data(path, r.params.value("resume", false));
         return json{{"path", path.string()}};
     }},
    {"data.use",
     [](Request& r) {
         const fs::path path = full_path(r.str("path"));
         r.engine.folder_is_given ? require_data(path) : use_data(path);
         return json{{"path", path.string()}, {"used", !r.engine.folder_is_given}};
     }},
    {"data.move", move_data},
    {"data.wipe", [](Request& r) { return r.engine.wipe(r.str("confirm", "")); }},
    {"backup.status", [](Request& r) { return r.engine.backup_status(); }},
    {"prune", [](Request& r) { return r.engine.prune(r.params.value("really", false)); }},
    {"check", [](Request& r) { return r.engine.check(r.params.value("repair", false)); }},
    {"reindex",
     [](Request& r) {
         r.engine.reindex();
         return json(true);
     }},
};

}  // namespace

void serve(Channel& channel, const std::function<Engine&()>& engine,
           const std::function<void(Engine&)>& after_request) {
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
            request->engine.require_place();
            answer["result"] = handler->second(*request);
        } catch (const Error& e) {
            fail(e.code, e.what(), e.data);
        } catch (const json::exception& e) {
            fail("invalid", e.what());
        } catch (const std::exception& e) {
            fail("failed", e.what());
        }
        if (answer.contains("result") && request->body)
            channel.send(answer, *request->body, request->length);
        else
            channel.send(answer);
        if (request) after_request(request->engine);
    }
}

}  // namespace bt

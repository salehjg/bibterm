// Commands that use a language model. Nothing it says is stored unless the user agrees.

#include <unistd.h>

#include <algorithm>
#include <fstream>

#include "cli/common.hpp"

namespace bt {
namespace {

const char* const kSetUp =
    "Needs a server with an OpenAI-style API, such as llama-server, that the engine's machine can reach:\n"
    "  bibterm config set ai_url=http://127.0.0.1:8080/v1 ai_model=NAME ai_key_file=~/.config/llama/api-key\n"
    "To find passages by meaning and not only by their words, also an embedding model:\n"
    "  bibterm config set embedding_url=http://127.0.0.1:8081/v1 embedding_model=NAME\n"
    "Then the texts are prepared in the background; bibterm status shows how many are left.";

// "smith2020, page 3"
std::string place(const json& passage) {
    std::string out = plain(passage["citekey"]);
    if (!passage["page"].is_null()) return out + ", page " + passage["page"].dump();
    return out + (passage["file"].is_null() ? ", abstract" : ", " + plain(passage["file"]["name"]));
}

// One line of a passage, enough to recognize it on the page.
std::string beginning(std::string text) {
    std::replace(text.begin(), text.end(), '\n', ' ');
    if (text.size() <= 240) return text;
    return text.substr(0, text.find(' ', 220)) + " […]";
}

// Only on a terminal: elsewhere the complete answer is printed at the end.
bool live() { return isatty(1) && !as_json; }

json answer(const std::string& method, json params) {
    params["stream"] = live();
    const json result = engine().call(
        method, params, [](const std::string& piece) { std::cout << plain(piece) << std::flush; });
    if (live()) std::cout << "\n";
    return result;
}

void warn(const json& result) {
    if (result.contains("problem"))
        std::cerr << "Searched by words only: " << plain(result["problem"]) << "\n";
    if (result["waiting"] != 0)
        std::cerr << result["waiting"] << " documents are still being prepared and are missing here.\n";
}

void find(const std::string& question, const std::string& query, size_t limit) {
    const json result =
        engine().call("ai.search", {{"question", question}, {"query", query}, {"limit", limit}});
    if (!readable(result)) return;
    for (auto& p : result["passages"])
        std::cout << bold(place(p)) << "  " << plain(p["title"]) << "\n" << plain(p["text"]) << "\n\n";
    warn(result);
}

void ask(const std::string& question, const std::string& query) {
    const json result = answer("ai.ask", {{"question", question}, {"query", query}});
    if (!readable(result)) return;
    if (!live()) std::cout << plain(result["answer"]) << "\n";
    bool cited = false;
    for (auto& p : result["passages"]) {
        if (!p["cited"].get<bool>()) continue;
        std::cout << "\n[" << p["number"] << "] " << bold(place(p)) << "  " << plain(p["title"]) << "\n    "
                  << beginning(plain(p["text"])) << "\n";
        cited = true;
    }
    if (!cited) std::cerr << "This answer names no source in your library, so do not rely on it.\n";
    if (plain(result["answer"]).find("[?]") != std::string::npos)
        std::cerr << "[?]: the model named a passage that does not exist.\n";
    warn(result);
}

void summarize(const std::string& ref, bool save) {
    const json item = item_record(ref);
    const std::string summary = answer("ai.summary", {{"id", item["id"]}});
    if (readable(summary) && !live()) std::cout << summary << "\n";
    if (!save && !(live() && confirmed("Keep this as a note?"))) return;
    const fs::path folder = fs::temp_directory_path() / ("bibterm-" + new_id()), file = folder / "summary.md";
    fs::create_directories(folder);
    std::ofstream(file) << "Summary by a language model\n\n" << summary << "\n";
    const json note = upload_file(engine(), file, "note");
    fs::remove_all(folder);
    engine().call("file.add", {{"item", item["id"]}, {"file", note}});
}

void tags(const std::string& ref, bool save) {
    const json item = item_record(ref), suggested = engine().call("ai.tags", {{"id", item["id"]}});
    if (readable(suggested)) {
        for (auto& tag : suggested) std::cout << plain(tag) << "\n";
        if (suggested.empty()) std::cerr << "No new tags.\n";
    }
    if (!suggested.empty() && (save || (live() && confirmed("Add these tags?"))))
        edit_list(item["id"], "/tags", suggested, json::array());
}

void status() {
    const json result = engine().call("ai.status");
    if (!readable(result)) return;
    for (auto [kind, name] : {std::pair{"ai", "Language model"}, {"embedding", "Embedding model"}}) {
        const json& server = result[kind];
        std::cout << name << ": ";
        if (server.is_null())
            std::cout << "not set up\n";
        else
            std::cout << plain(server["model"]) << " at " << plain(server["url"])
                      << (server["works"] ? ", works" : "\n  problem: " + plain(server["problem"])) << "\n";
    }
    std::cout << "Documents still to be prepared: " << result["waiting"] << "\n";
}

}  // namespace

void add_ai_commands(CLI::App& app) {
    static std::string query, item;
    static Strings words;
    static size_t limit = 5;
    static bool save = false;
    auto* group = app.add_subcommand("ai", "Questions, summaries and tags with a language model")
                      ->require_subcommand(1);
    group->footer(kSetUp);

    auto* c =
        group->add_subcommand("ask", "Answer a question from your library, with the pages it is based on");
    c->add_option("question", words)->required();
    c->add_option("--in", query, "Only items this search finds, such as 'tag:gpu' or key:smith2020");
    c->callback([] { ask(joined(words), query); });

    c = group->add_subcommand("search", "Find passages that fit a question or a statement");
    c->add_option("question", words)->required();
    c->add_option("--in", query, "Only items this search finds");
    c->add_option("--limit", limit, "How many");
    c->callback([] { find(joined(words), query, limit); });

    c = group->add_subcommand("summary", "Summarize a document, and keep it as a note if you want");
    c->add_option("item", item)->required();
    c->add_flag("--save", save, "Keep it without asking");
    c->callback([] { summarize(item, save); });

    c = group->add_subcommand("tags", "Suggest tags, and add them if you want");
    c->add_option("item", item)->required();
    c->add_flag("--save", save, "Add them without asking");
    c->callback([] { tags(item, save); });

    group->add_subcommand("status", "Try the servers")->callback([] { status(); });
}

}  // namespace bt

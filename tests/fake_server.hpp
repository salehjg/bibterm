#pragma once
// Plays the services the engine asks. As a language model with an OpenAI-style API it knows nothing, but can
// fail in every way a real one does; the name of the model says how it behaves. As OpenAlex it knows one
// work, which 250 others cite. None of these has a DOI, because the engine would look that up on the
// internet.
#include <httplib.h>

#include <atomic>
#include <map>
#include <nlohmann/json.hpp>
#include <thread>

class FakeServer {
  public:
    using json = nlohmann::json;

    FakeServer() {
        server_.Post("/v1/embeddings", [this](const httplib::Request& r, httplib::Response& out) {
            const json body = json::parse(r.body);
            if (!allowed(r, out)) return;
            json data = json::array();
            for (auto& text : body["input"]) {
                ++embedded;
                data.push_back({{"index", data.size()}, {"embedding", vector(text)}});
            }
            std::reverse(data.begin(), data.end());  // the order is not promised, the index counts
            if (body.value("model", "") == "wrong") data.erase(data.begin());
            out.set_content(json{{"data", data}}.dump(), "application/json");
        });
        server_.Post("/v1/chat/completions", [this](const httplib::Request& r, httplib::Response& out) {
            const json body = json::parse(r.body);
            if (!allowed(r, out)) return;
            const std::string model = body.value("model", "");
            last = body;
            if (model == "loading" && ++loading_ < 2) {
                out.status = 503;
                out.set_content(R"({"error": {"message": "Loading model"}})", "application/json");
            } else if (model == "too-long") {
                out.status = 400;
                out.set_content(R"({"error": {"message": "the request exceeds the context size"}})",
                                "application/json");
            } else if (model == "not-streaming") {
                out.set_content(json{{"choices", {{{"message", {{"content", answer}}}}}}}.dump(),
                                "application/json");
            } else {
                stream(model, out);
            }
        });
        server_.Get("/slow", [this](const httplib::Request&, httplib::Response&) {
            ++slow;
            std::this_thread::sleep_for(std::chrono::milliseconds(600));
        });
        server_.Get("/works", [this](const httplib::Request& r, httplib::Response& out) {
            if (allowed(r, out)) out.set_content(citations(r).dump(), "application/json");
        });
        server_.Get("/works/(.*)", [this](const httplib::Request& r, httplib::Response& out) {
            if (!allowed(r, out)) return;
            if (r.matches[1] == "doi:10.1000/cited")
                out.set_content(R"({"id": "https://openalex.org/W1"})", "application/json");
            else
                out.status = 404;
        });
        port = server_.bind_to_any_port("127.0.0.1");
        thread_ = std::thread([this] { server_.listen_after_bind(); });
        server_.wait_until_ready();
    }
    ~FakeServer() {
        server_.stop();
        thread_.join();
    }
    std::string url() const { return openalex() + "/v1"; }
    std::string openalex() const { return "http://127.0.0.1:" + std::to_string(port); }

    int port = 0;
    std::string answer = "It is so [1]. This is made up [99].", key;
    json last;                      // the last request for an answer
    std::atomic<int> embedded = 0;  // texts
    std::atomic<int> pieces = 0;    // of answers, sent
    std::atomic<int> slow = 0;      // requests for an answer that takes long

  private:
    bool allowed(const httplib::Request& r, httplib::Response& out) {
        if (key.empty() || r.get_header_value("Authorization") == "Bearer " + key) return true;
        out.status = 401;
        return false;
    }

    static json citations(const httplib::Request& r) {
        const std::string filter = r.get_param_value("filter"), mark = "title_and_abstract.search:";
        const size_t at = filter.find(mark);
        const std::string wanted = at == filter.npos ? "" : filter.substr(at + mark.size());
        // Of any other work: a few with a title that says of which one.
        const int of = std::atoi(filter.c_str() + filter.find('W') + 1);
        const bool citing = filter.starts_with("cites:"), first = of == 1;
        std::vector<json> works;
        for (int i = 0; !first && i < (citing ? 7 : 2); ++i)
            works.push_back({{"id", "https://openalex.org/W" + std::to_string(of % 100'000 * 10 + i)},
                             {"title", (citing ? "Citing W" : "Cited by W") + std::to_string(of) +
                                           ", number " + std::to_string(i)},
                             {"type", "preprint"},
                             {"publication_date", "2026-02-0" + std::to_string(9 - i)},
                             {"cited_by_count", i},
                             {"primary_location",
                              {{"landing_page_url",
                                "https://example.org/w" + std::to_string(of) + "/" + std::to_string(i)}}}});
        for (int i = 0; first && citing && i < 250; ++i) {
            const char* topic = i % 3 == 0 ? "solvers" : i % 3 == 1 ? "graphs" : "weather";
            if (wanted.find_first_not_of(' ') != wanted.npos && wanted.find(topic) == wanted.npos) continue;
            works.push_back(
                {{"id", "https://openalex.org/W" + std::to_string(1000 + i)},
                 {"title", "Work " + std::to_string(i) + " about " + topic},
                 {"type", "article"},
                 {"publication_date", std::to_string(2026 - i / 25) + "-01-02"},
                 {"cited_by_count", i},
                 {"authorships",
                  {{{"author",
                     {{"display_name", i < 200 ? "Ann van Test"
                                       : i % 2 ? "Wei Li"
                                               : "Bo Liang"}}}}}},
                 {"abstract_inverted_index", {{"All", {0}}, {"about", {1}}, {topic, {2, 3}}}},
                 {"primary_location",
                  {{"landing_page_url", "https://example.org/" + std::to_string(i)},
                   {"source",
                    {{"type", "journal"}, {"display_name", i < 200 ? "Journal of Tests" : "Annals"}}}}}});
        }
        if (r.get_param_value("sort") == "cited_by_count:desc") std::reverse(works.begin(), works.end());
        const std::string cursor = r.get_param_value("cursor");
        const size_t start = cursor == "*" ? 0 : std::stoul(cursor),
                     size = std::stoul(r.get_param_value("per_page")),
                     end = std::min(start + size, works.size());
        json out{{"meta", {{"count", works.size()}, {"next_cursor", std::to_string(end)}}},
                 {"results", json::array()}};
        for (size_t i = start; i < end; ++i) out["results"].push_back(works[i]);
        return out;
    }

    // Words with the same meaning give the same vector, which is all this model understands.
    static std::vector<double> vector(const std::string& text) {
        static const std::map<std::string, std::string> meaning{
            {"automobile", "car"}, {"vehicle", "car"}, {"quick", "fast"}, {"rapid", "fast"}};
        std::vector<double> out(256, 0.001);
        std::string word;
        for (char c : text + " ")
            if (std::isalpha(static_cast<unsigned char>(c))) {
                word += static_cast<char>(std::tolower(c));
            } else if (!word.empty()) {
                const auto found = meaning.find(word);
                out[std::hash<std::string>{}(found == meaning.end() ? word : found->second) % out.size()] +=
                    1;
                word.clear();
            }
        return out;
    }

    void stream(const std::string& model, httplib::Response& out) {
        out.set_chunked_content_provider("text/event-stream", [this, model, at = size_t{0}, thoughts = 0](
                                                                  size_t, httplib::DataSink& sink) mutable {
            json delta;
            if (model == "thinking" && thoughts < 3) {
                ++thoughts;
                delta["reasoning_content"] = "hmm";
            } else {
                if (model == "breaks-off" && at > 4) return false;
                if (model == "endless") std::this_thread::sleep_for(std::chrono::milliseconds(20));
                delta["content"] = model == "silent" ? "" : model == "endless" ? "on " : answer.substr(at, 3);
                at += 3;
            }
            const std::string line = "data: " + json{{"choices", {{{"delta", delta}}}}}.dump() + "\n\n";
            // Cut anywhere, as networks do.
            sink.write(line.data(), 9);
            sink.write(line.data() + 9, line.size() - 9);
            ++pieces;
            if (at >= answer.size() && model != "endless") {
                sink.write("data: [DONE]\n\n", 14);
                sink.done();
            }
            return true;
        });
    }

    httplib::Server server_;
    std::thread thread_;
    std::atomic<int> loading_ = 0;
};

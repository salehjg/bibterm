#include "engine/ai.hpp"

#include <chrono>
#include <cmath>
#include <thread>

namespace bt {

Response Ai::request(const std::string& path, json body, const Receiver& on_data) {
    body.update(options_);
    if (!model_.empty()) body["model"] = model_;
    Headers headers;
    if (!key_.empty()) headers.emplace("Authorization", "Bearer " + key_);
    Response answer;
    for (int attempt = 0; attempt < 60; ++attempt) {
        answer = post_(url_ + path, headers, text(body), on_data);
        if (answer.status != 503) break;  // 503: still loading the model
        std::this_thread::sleep_for(std::chrono::seconds(2));
    }
    if (answer.status == 200) return answer;
    if (answer.status == 0) throw Error("failed", "the AI server at " + url_ + " does not answer");
    if (answer.status == 401 || answer.status == 403)
        throw Error("failed", "the AI server at " + url_ + " refuses the key");
    const json reason = json::parse(answer.body, nullptr, false);
    std::string message = answer.body.substr(0, 300);
    if (reason.is_object() && reason.contains("error")) {
        const json& error = reason["error"];
        message = error.is_object() ? error.value("message", message) : text(error);
    }
    throw Error("failed", "the AI server says: " + message);
}

std::string Ai::chat(const std::string& instructions, const std::string& message, const Receiver& on_text) {
    std::string out, line;
    bool cut = false, stopped = false;
    // The answer comes as lines such as: data: {"choices": [{"delta": {"content": "text"}}]}
    auto take = [&](const json& event, const char* part) {
        const json choices = event.is_object() ? event.value("choices", json::array()) : json::array();
        if (choices.empty()) return !on_text || on_text("");
        cut = cut || choices[0].value("finish_reason", json()) == "length";
        const json content = choices[0].value(part, json::object()).value("content", json());
        const std::string piece = content.is_string() ? content.get<std::string>() : "";
        out += piece;
        return !on_text || on_text(piece);
    };
    const Response answer = request(
        "/chat/completions",
        {{"stream", true},
         {"messages",
          {{{"role", "system"}, {"content", instructions}}, {{"role", "user"}, {"content", message}}}}},
        [&](std::string_view data) {
            for (char c : data) {
                if (c != '\n') {
                    line += c;
                    continue;
                }
                if (line.starts_with("data:") && !take(json::parse(line.substr(5), nullptr, false), "delta"))
                    stopped = true;
                line.clear();
                if (stopped) return false;
            }
            return true;
        });
    if (stopped) throw Error("failed", "stopped");
    if (out.empty()) take(json::parse(answer.body, nullptr, false), "message");  // it does not stream
    // Some servers leave the thoughts in the text.
    if (const size_t end = out.find("</think>"); out.starts_with("<think>") && end != out.npos)
        out.erase(0, end + 8);
    out.erase(0, out.find_first_not_of(" \n"));
    if (out.empty())
        throw Error("failed", "the model gave no answer" + std::string(cut ? "; it ran out of space" : ""));
    return out + (cut ? " […]" : "");
}

std::vector<std::vector<float>> Ai::embed(const std::vector<std::string>& texts) {
    const json answer = json::parse(request("/embeddings", {{"input", texts}}, nullptr).body, nullptr, false);
    std::vector<std::vector<float>> out(texts.size());
    if (answer.is_object())
        for (auto& entry : answer.value("data", json::array()))
            if (const size_t i = entry.value("index", texts.size()); i < texts.size())
                out[i] = entry.at("embedding").get<std::vector<float>>();
    for (auto& vector : out) {
        double sum = 0;
        for (float v : vector) sum += static_cast<double>(v) * static_cast<double>(v);
        if (vector.size() != out[0].size() || !(sum > 0) || !std::isfinite(sum))
            throw Error("failed", "the AI server at " + url_ + " does not return usable embeddings");
        for (float& v : vector) v = static_cast<float>(static_cast<double>(v) / std::sqrt(sum));
    }
    return out;
}

json json_in(const std::string& answer, char kind) {
    const size_t start = answer.find(kind), end = answer.rfind(kind == '{' ? '}' : ']');
    if (start == answer.npos || end == answer.npos || end < start) return nullptr;
    const json found = json::parse(answer.substr(start, end - start + 1), nullptr, false);
    return found.is_discarded() ? json() : found;
}

}  // namespace bt

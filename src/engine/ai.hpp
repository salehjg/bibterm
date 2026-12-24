#pragma once
// A server with an OpenAI-style API, such as llama-server, for answers and for embeddings.

#include "engine/http.hpp"

namespace bt {

class Ai {
  public:
    // `url` ends in /v1, as is usual. `options` are added to every request, for what only this server knows.
    Ai(std::string url, std::string model, std::string key, json options, Post post)
        : url_(std::move(url)),
          model_(std::move(model)),
          key_(std::move(key)),
          options_(std::move(options)),
          post_(std::move(post)) {}

    // `on_text` gets the answer in pieces as it is written, and stops it by returning false. While the model
    // is thinking, the pieces are empty.
    std::string chat(const std::string& instructions, const std::string& message,
                     const Receiver& on_text = nullptr);

    // One vector of length 1 for each text.
    std::vector<std::vector<float>> embed(const std::vector<std::string>& texts);

  private:
    Response request(const std::string& path, json body, const Receiver& on_data);

    std::string url_, model_, key_;
    json options_;
    Post post_;
};

// The first JSON value of this kind ('{' or '[') in an answer, which often has words around it.
json json_in(const std::string& answer, char kind);

}  // namespace bt

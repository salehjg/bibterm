// What can be set, in words, for every frontend. The values are in the record "main" of the kind "setting".
#include "engine/defaults.hpp"
#include "engine/engine.hpp"

namespace bt {

//   kind   choice (one of "choices"), number, text, file (on the machine of the engine, under ~/), or long
static const json& descriptions() {
    static const json all = json::parse(R"json([
  {"name": "lookup", "title": "Look up new items", "kind": "choice", "choices": ["on", "off"], "default": "on",
   "help": "Send title, authors or IDs of new PDFs to doi.org, Crossref, DataCite and Open Library to find their details."},
  {"name": "ocr", "title": "Text recognition", "kind": "text", "default": "off",
   "help": "Languages of scanned pages, such as eng+deu. Their data is fetched once, a few MB for each. off: no recognition."},
  {"name": "ai_url", "title": "Language model: address", "kind": "text",
   "help": "A server with an OpenAI-style API, such as http://127.0.0.1:8080/v1, seen from the machine of the engine."},
  {"name": "ai_model", "title": "Language model: name", "kind": "text",
   "help": "The name of the model, as the server knows it."},
  {"name": "ai_key_file", "title": "Language model: key file", "kind": "file",
   "help": "A file with the key, such as ~/.config/llama/api-key, on the machine of the engine. The key itself is never stored."},
  {"name": "ai_options", "title": "Language model: options", "kind": "text",
   "help": "Sent along with each request, as JSON, such as {\"temperature\": 0}."},
  {"name": "ai_passages", "title": "Passages for an answer", "kind": "number", "default": "12",
   "help": "How many passages of your documents the model reads to answer a question."},
  {"name": "ai_characters", "title": "Text for a summary", "kind": "number", "default": "24000",
   "help": "How many characters of a document the model reads. Of a longer one it gets the beginning and the end."},
  {"name": "embedding_url", "title": "Search by meaning: address", "kind": "text",
   "help": "A server with an embedding model, such as http://127.0.0.1:8081/v1. Without one, passages are found by words."},
  {"name": "embedding_model", "title": "Search by meaning: name", "kind": "text",
   "help": "The name of the embedding model. After a change, all documents are prepared again."},
  {"name": "embedding_key_file", "title": "Search by meaning: key file", "kind": "file",
   "help": "A file with the key of this server, if it needs one."},
  {"name": "embedding_options", "title": "Search by meaning: options", "kind": "text",
   "help": "Sent along with each request, as JSON."},
  {"name": "embedding_query_prefix", "title": "Search by meaning: before a question", "kind": "text",
   "help": "Words that this model wants in front of a question."},
  {"name": "embedding_text_prefix", "title": "Search by meaning: before a text", "kind": "text",
   "help": "Words that this model wants in front of a passage."},
  {"name": "prompt_ask", "title": "Instructions for answers", "kind": "long",
   "help": "What the model is told before it answers a question."},
  {"name": "prompt_summary", "title": "Instructions for summaries", "kind": "long",
   "help": "What the model is told before it summarizes a document."},
  {"name": "prompt_tags", "title": "Instructions for tags", "kind": "long",
   "help": "What the model is told before it suggests tags."},
  {"name": "prompt_title", "title": "Instructions for titles", "kind": "long",
   "help": "What the model is told before it looks for the title of a document."},
  {"name": "openalex_url", "title": "OpenAlex: address", "kind": "text", "default": "https://api.openalex.org",
   "help": "Where works that cite others are looked up."}
])json");
    return all;
}

json Engine::settings() {
    json values = get("setting", "main"), out = descriptions();
    for (auto name : {"id", "rev", "created", "modified"}) values.erase(name);
    for (auto& entry : out) {
        const std::string name = entry["name"];
        if (name.starts_with("prompt_")) entry["default"] = default_prompts().at(name.substr(7));
        entry["value"] = values.value(name, json());
        values.erase(name);
    }
    for (auto& [name, value] : values.items())
        out.push_back({{"name", name},
                       {"title", name},
                       {"kind", "text"},
                       {"help", "Not known to bibterm."},
                       {"value", value}});
    return out;
}

}  // namespace bt

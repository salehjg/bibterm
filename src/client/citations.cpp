#include "client/citations.hpp"

namespace bt {

Citations::Citations(json wanted) : wanted_(std::move(wanted)) {
    if (const char* key = std::getenv("OPENALEX_API_KEY"); key && *key) wanted_["key"] = key;
}

json Citations::next(Client& client) {
    const json page = client.call("item.citations", wanted_);
    total = page["total"];
    partial = page.value("partial", false);
    left_out += page["left_out"].get<size_t>();
    more_ = page.contains("cursor");
    if (more_) wanted_["cursor"] = page["cursor"];
    return page["works"];
}

json add_work(Client& client, const json& work, const std::string& library, const json& collections) {
    return client.call("item.import", {{"source", {{"id", work["id"]}, {"record", work["record"]}}},
                                       {"defaults", {{"library", library}, {"collections", collections}}}});
}

}  // namespace bt

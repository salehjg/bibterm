#pragma once
// Requests to web services.

#include <chrono>
#include <functional>
#include <map>

#include "core/util.hpp"

namespace bt {

struct Response {
    int status = 0;  // 0: no connection
    std::string body;
};
using Headers = std::multimap<std::string, std::string>;
// Engine code calls services through such a function, so that tests can answer in their place.
using Fetch = std::function<Response(const std::string& url, const Headers& headers)>;

// Follows redirects, and waits and tries again if the service is busy.
Response http_get(const std::string& url, const Headers& headers);
inline std::chrono::milliseconds longest_wait = std::chrono::seconds(20);  // a test shortens this

// Sends JSON. `on_data`, if given, gets a good answer in pieces as it comes, and stops it by returning false.
using Receiver = std::function<bool(std::string_view)>;
using Post = std::function<Response(const std::string& url, const Headers& headers, const std::string& body,
                                    const Receiver& on_data)>;
Response http_post(const std::string& url, const Headers& headers, const std::string& body,
                   const Receiver& on_data);
inline std::chrono::milliseconds longest_answer = std::chrono::minutes(20);  // a test shortens this

std::string url_encoded(const std::string& text);

}  // namespace bt

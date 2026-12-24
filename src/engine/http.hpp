#pragma once
// Requests to web services.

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

std::string url_encoded(const std::string& text);

}  // namespace bt

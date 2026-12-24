#include "engine/http.hpp"

#include <httplib.h>

#include <chrono>
#include <thread>

namespace bt {

// Used if the system has no certificates of its own.
extern "C" const char bibterm_certificates[], bibterm_certificates_end[];
asm(".section .rodata\n"
    ".global bibterm_certificates, bibterm_certificates_end\n"
    "bibterm_certificates: .incbin \"" BIBTERM_CERTIFICATES
    "\"\n"
    "bibterm_certificates_end: .byte 0\n"
    ".previous\n");

static const std::string& certificates() {
    static const std::string all = [] {
        for (auto path : {"/etc/ssl/certs/ca-certificates.crt", "/etc/pki/tls/certs/ca-bundle.crt",
                          "/etc/ssl/ca-bundle.pem", "/etc/ssl/cert.pem"})
            if (fs::exists(path)) return read_file(path);
        return std::string(bibterm_certificates, bibterm_certificates_end);
    }();
    return all;
}

// A connection to the server in `url`; `path` becomes the rest of the address.
static httplib::Client client_for(const std::string& url, std::string& path) {
    const size_t scheme = url.find("://"), slash = url.find('/', scheme + 3);
    path = slash == url.npos ? "/" : url.substr(slash);
    httplib::Client client(url.substr(0, slash));
    if (url.starts_with("https:")) client.load_ca_cert_store(certificates().c_str(), certificates().size());
    client.set_connection_timeout(10);
    client.set_payload_max_length(100 << 20);  // more than the largest language data
    return client;
}

static httplib::Headers with_defaults(const Headers& headers) {
    httplib::Headers all{{"User-Agent", "biblio-client/1.0"}};
    for (auto& [name, value] : headers) all.emplace(name, value);
    return all;
}

Response http_get(const std::string& url, const Headers& headers) {
    std::string path;
    httplib::Client client = client_for(url, path);
    client.set_follow_location(true);
    client.set_read_timeout(longest_wait);
    // Crossref allows one search per second. To be refused would cost more time than to wait for that.
    static std::chrono::steady_clock::time_point next_search;
    if (url.starts_with("https://api.crossref.org/works?")) {
        std::this_thread::sleep_until(next_search);
        next_search = std::chrono::steady_clock::now() + std::chrono::milliseconds(1100);
    }
    Response out;
    for (int attempt = 1; attempt <= 3; ++attempt) {
        const auto start = std::chrono::steady_clock::now();
        const auto result = client.Get(path, with_defaults(headers));
        out = result ? Response{result->status, result->body} : Response{};
        if (out.status != 0 && out.status != 429 && out.status < 500) break;
        // Who is that slow will not be faster the next time, and somebody is waiting.
        if (std::chrono::steady_clock::now() - start > longest_wait / 2) break;
        if (attempt < 3)
            std::this_thread::sleep_for(std::chrono::seconds(out.status == 429 ? 4 * attempt : 1));
    }
    return out;
}

Response http_post(const std::string& url, const Headers& headers, const std::string& body,
                   const Receiver& on_data) {
    std::string path;
    httplib::Client client = client_for(url, path);
    client.set_read_timeout(600);  // a model may have to be loaded, and then it thinks
    client.set_max_timeout(longest_answer);
    Response out;
    int status = 0;
    httplib::Request request;
    request.method = "POST";
    request.start_time_ = std::chrono::steady_clock::now();  // without it, the limit has no effect
    request.path = path;
    request.headers = with_defaults(headers);
    request.set_header("Content-Type", "application/json");
    request.body = body;
    request.response_handler = [&](const httplib::Response& r) {
        status = r.status;
        return true;
    };
    request.content_receiver = [&](const char* data, size_t size, size_t, size_t) {
        out.body.append(data, size);
        return status != 200 || !on_data || on_data({data, size});
    };
    const auto result = client.send(request);
    // An answer that breaks off is no answer, unless the receiver has stopped it.
    if (result || result.error() == httplib::Error::Canceled) out.status = status;
    return out;
}

std::string url_encoded(const std::string& text) {
    static const char* digits = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : text) {
        if (std::isalnum(c) || std::string_view("-_.~").find(static_cast<char>(c)) != std::string_view::npos)
            out += static_cast<char>(c);
        else
            (out += '%') += {digits[c >> 4], digits[c & 15]};
    }
    return out;
}

}  // namespace bt

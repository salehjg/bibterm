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

Response http_get(const std::string& url, const Headers& headers) {
    const size_t scheme = url.find("://"), slash = url.find('/', scheme + 3);
    httplib::Client client(url.substr(0, slash));
    if (url.starts_with("https:")) client.load_ca_cert_store(certificates().c_str(), certificates().size());
    client.set_follow_location(true);
    client.set_connection_timeout(10);
    client.set_read_timeout(25);
    client.set_payload_max_length(100 << 20);  // more than the largest language data
    httplib::Headers all{{"User-Agent", "biblio-client/1.0"}};
    for (auto& [name, value] : headers) all.emplace(name, value);
    Response out;
    for (int attempt = 1; attempt <= 3; ++attempt) {
        const auto result = client.Get(slash == url.npos ? "/" : url.substr(slash), all);
        out = result ? Response{result->status, result->body} : Response{};
        if (out.status != 0 && out.status != 429 && out.status < 500) break;
        if (attempt < 3)
            std::this_thread::sleep_for(std::chrono::seconds(out.status == 429 ? 4 * attempt : 1));
    }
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

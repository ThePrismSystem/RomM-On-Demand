#include "protocol.hpp"
#include "android_trust.hpp"
#include "romm_api.hpp"

#include <curl/curl.h>

#include <memory>
#include <stdexcept>

namespace romm {
namespace {

struct ProbeResult {
    CURLcode result;
    long status;
};

std::size_t discard_body(char*, std::size_t size, std::size_t count, void*) {
    return size * count;
}

ProbeResult probe(const std::string& server) {
    using Handle = std::unique_ptr<CURL, decltype(&curl_easy_cleanup)>;

    Handle handle(curl_easy_init(), curl_easy_cleanup);

    if (!handle)
        throw std::runtime_error("Unable to initialize protocol probe");

    const auto url = server + "/api/platforms";

    auto set = [&](CURLoption option, auto value) {
        if (curl_easy_setopt(handle.get(), option, value) != CURLE_OK)
            throw std::runtime_error("Unable to configure protocol probe");
    };

    set(CURLOPT_URL, url.c_str());
#if LIBCURL_VERSION_NUM >= 0x075500
    set(CURLOPT_PROTOCOLS_STR, "http,https");
#else
    set(CURLOPT_PROTOCOLS, static_cast<long>(CURLPROTO_HTTP | CURLPROTO_HTTPS));
#endif
    set(CURLOPT_FOLLOWLOCATION, 0L);
    set(CURLOPT_SSL_VERIFYPEER, 1L);
    set(CURLOPT_SSL_VERIFYHOST, 2L);
#ifdef __ANDROID__
    if (server.rfind("https://", 0) == 0) {
        const auto trust = configure_android_trust(handle.get());
        if (trust != CURLE_OK) return {trust, 0};
    }
#endif
    set(CURLOPT_CONNECTTIMEOUT_MS, 3000L);
    set(CURLOPT_TIMEOUT_MS, 5000L);
    set(CURLOPT_NOSIGNAL, 1L);
    set(CURLOPT_NETRC, static_cast<long>(CURL_NETRC_IGNORED));
    set(CURLOPT_HTTPAUTH, 0L);
    set(CURLOPT_WRITEFUNCTION, discard_body);

    const auto result = curl_easy_perform(handle.get());

    long status = 0;

    curl_easy_getinfo(handle.get(), CURLINFO_RESPONSE_CODE, &status);

    return {result, status};
}

bool api_response(const ProbeResult& result) {
    return result.result == CURLE_OK &&
           (result.status == 200 || result.status == 401 || result.status == 403);
}

bool certificate_failure(CURLcode result) {
    return result == CURLE_PEER_FAILED_VERIFICATION || result == CURLE_SSL_CACERT_BADFILE ||
           result == CURLE_SSL_CERTPROBLEM || result == CURLE_SSL_ISSUER_ERROR ||
           result == CURLE_SSL_PINNEDPUBKEYNOTMATCH || result == CURLE_SSL_INVALIDCERTSTATUS;
}

} // namespace

ProtocolResult resolve_protocol(const std::string& address) {
    // Reuse existing URL validation and curl initialization.
    // Synthetic credentials are never used for network requests.
    RomMApi normalized(address, "probe-user", "probe-password");

    const auto& https = normalized.server();

    const auto secure = probe(https);

    if (api_response(secure))
        return {ProtocolStatus::HttpsAvailable, https};

    if (certificate_failure(secure.result))
        return {ProtocolStatus::CertificateFailure, https};

    // Never downgrade on an HTTPS response.
    if (secure.result == CURLE_OK)
        return {ProtocolStatus::Unavailable, https};

    const auto first = address.find_first_not_of(" \t\r\n");

    if (first != std::string::npos && address.compare(first, 8, "https://") == 0)
        return {ProtocolStatus::Unavailable, https};

    // Probe HTTP only for selected connection failures.
    if (secure.result != CURLE_COULDNT_CONNECT && secure.result != CURLE_SSL_CONNECT_ERROR)
        return {ProtocolStatus::Unavailable, https};

    const auto http = "http://" + https.substr(8);

    const auto insecure = probe(http);

    if (api_response(insecure))
        return {ProtocolStatus::HttpApprovalRequired, http};

    return {ProtocolStatus::Unavailable, https};
}

} // namespace romm

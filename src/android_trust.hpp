#pragma once
#ifdef __ANDROID__
#include <curl/curl.h>
#include <mutex>
#include <string>
namespace romm {
inline std::mutex android_trust_mutex;
inline std::string android_trust_pem;
inline CURLcode configure_android_trust(CURL* handle) {
    std::lock_guard<std::mutex> lock(android_trust_mutex);
    if (android_trust_pem.empty()) return CURLE_SSL_CACERT_BADFILE;
    auto rc = curl_easy_setopt(handle, CURLOPT_CAPATH, static_cast<const char*>(nullptr));
    if (rc != CURLE_OK) return rc;
    rc = curl_easy_setopt(handle, CURLOPT_CAINFO, static_cast<const char*>(nullptr));
    if (rc != CURLE_OK) return rc;
    curl_blob blob{android_trust_pem.data(), android_trust_pem.size(), CURL_BLOB_COPY};
    return curl_easy_setopt(handle, CURLOPT_CAINFO_BLOB, &blob);
}
}
#endif

#include <gtest/gtest.h>
#include "http.hpp"

using romm::HttpClient;
using romm::HttpError;
using romm::HttpOptions;

TEST(HttpTransport, EncodesFilename) {
    EXPECT_EQ(HttpClient::encode_path_segment("Game (USA) [Disc 1].chd"),
              "Game%20%28USA%29%20%5BDisc%201%5D.chd");
}

TEST(HttpTransport, EncodesReservedCharacters) {
    EXPECT_EQ(HttpClient::encode_path_segment("a/b?c#d%"), "a%2Fb%3Fc%23d%25");
}

TEST(HttpTransport, EncodesUTF8) {
    EXPECT_EQ(HttpClient::encode_path_segment("\xC3\xA9"), "%C3%A9");
}

TEST(HttpTransport, PreservesUnreservedCharacters) {
    EXPECT_EQ(HttpClient::encode_path_segment("ABCxyz012-_.~"), "ABCxyz012-_.~");
}

TEST(HttpTransport, RejectsUnencryptedHTTP) {
    HttpClient client("test", "synthetic-password");

    EXPECT_THROW(client.get("http://localhost"), HttpError);
}

TEST(HttpTransport, RejectsInvalidTimeout) {
    HttpClient client("test", "synthetic-password");

    HttpOptions options;
    options.connect_timeout_ms = 0;

    EXPECT_THROW(client.get("https://localhost", {}, options), HttpError);
}

TEST(HttpTransport, RejectsZeroResponseLimit) {
    HttpClient client("test", "synthetic-password");

    HttpOptions options;
    options.maximum_response_bytes = 0;

    EXPECT_THROW(client.get("https://localhost", {}, options), HttpError);
}

TEST(HttpTransport, RejectsHeaderInjection) {
    HttpClient client("test", "synthetic-password");

    EXPECT_THROW(client.get("https://localhost", {{"Range", "bytes=0-10\r\nInjected: value"}}),
                 HttpError);
}

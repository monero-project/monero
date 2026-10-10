#include <atomic>
#include <cstddef>
#include <functional>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#include <boost/asio/connect.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/address_v6.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/read.hpp>
#include <boost/asio/write.hpp>
#include <boost/version.hpp>

#include "gtest/gtest.h"
#include "net/http_auth.h"
#include "net/net_utils_base.h"
#include "rpc/http_server.h"
#include "string_tools.h"

namespace
{
class test_endpoint final : public epee::net_utils::i_service_endpoint
{
public:
    bool do_send(epee::byte_slice message) override
    {
        if (fail_send)
        {
            ++failed_sends;
            return false;
        }
        ++sends;
        sent.append(reinterpret_cast<const char*>(message.data()), message.size());
        return true;
    }
    bool close(const bool) override { return true; }
    bool send_done() override { return true; }
    bool call_run_once_service_io() override { return true; }
    bool request_callback() override { return true; }
    boost::asio::io_context& get_io_context() override { return io_context; }

    boost::asio::io_context io_context;
    std::string sent;
    std::size_t sends = 0;
    std::size_t failed_sends = 0;
    bool fail_send = false;
};

struct captured_request
{
    std::string method, target, body;
};

struct capture
{
    std::vector<bool> results;
    std::vector<captured_request> requests;
    std::string sent;
    std::size_t sends = 0;
};

std::shared_ptr<const rpc::router> make_router(std::vector<captured_request>& requests)
{
    auto routes = std::make_shared<rpc::router>();
    routes->add("/echo", [&requests](const rpc::http_request& q, const rpc::connection_context&)
    {
        requests.push_back({std::string{q.method}, std::string{q.target}, std::string{q.body}});
        rpc::http_response r{};
        r.body = epee::byte_slice{std::string{q.body}};
        r.content_type = "text/plain";
        return r;
    });
    routes->add("/throw",
                [](const rpc::http_request&, const rpc::connection_context&) -> rpc::http_response
    {
        throw std::runtime_error{"test"};
    });
    routes->add("/fail", [](const rpc::http_request&, const rpc::connection_context&)
    {
        return rpc::http_response{500};
    });
    return routes;
}

using setup_config = std::function<void(rpc::server_config&)>;

capture feed_chunks(const std::vector<std::string>& chunks, const setup_config& setup = {})
{
    capture out{};
    test_endpoint endpoint;
    epee::net_utils::connection_context_base context;
    rpc::server_config config;
    config.routes = make_router(out.requests);
    if (setup) setup(config);

    rpc::http_connection connection{&endpoint, config, context};
    for (const std::string& chunk : chunks)
    {
        out.results.push_back(connection.handle_recv(chunk.data(), chunk.size()));
        if (!out.results.back()) break; // transport closes the connection here
    }
    out.sent = std::move(endpoint.sent);
    out.sends = endpoint.sends;
    return out;
}

capture feed(const std::string& request)
{
    return feed_chunks(std::vector<std::string>{request});
}

std::size_t count(const std::string_view haystack, const std::string_view needle)
{
    std::size_t n = 0;
    for (std::size_t pos = haystack.find(needle); pos != std::string_view::npos;
         pos = haystack.find(needle, pos + needle.size()))
        ++n;
    return n;
}

bool starts_with(const std::string_view s, const std::string_view prefix)
{
    return s.substr(0, prefix.size()) == prefix;
}

bool contains(const std::string_view s, const std::string_view part)
{
    return s.find(part) != std::string_view::npos;
}

// expects a single status-only response that closes the connection
void expect_rejected(const capture& c, const std::string_view status_line)
{
    ASSERT_EQ(1u, c.results.size());
    EXPECT_FALSE(c.results[0]);
    EXPECT_TRUE(c.requests.empty());
    EXPECT_TRUE(starts_with(c.sent, status_line)) << c.sent;
    EXPECT_TRUE(contains(c.sent, "\r\nConnection: close\r\n")) << c.sent;
    EXPECT_EQ(1u, count(c.sent, "HTTP/1.1 ")) << c.sent;
}

epee::net_utils::network_address make_ipv6(const char* const address)
{
    return epee::net_utils::ipv6_network_address{boost::asio::ip::make_address_v6(address), 18081};
}

const std::string get_echo = "GET /echo HTTP/1.1\r\nHost: x\r\n\r\n";
} // namespace

TEST(rpc_http_server, body_with_content_length)
{
    const auto c = feed("POST /echo HTTP/1.1\r\nContent-Length: 10\r\nHost: example.com\r\n\r\n"
                        "0123456789");

    ASSERT_EQ(1u, c.results.size());
    EXPECT_TRUE(c.results[0]);
    ASSERT_EQ(1u, c.requests.size());
    EXPECT_EQ("POST", c.requests[0].method);
    EXPECT_EQ("/echo", c.requests[0].target);
    EXPECT_EQ("0123456789", c.requests[0].body);
    EXPECT_TRUE(starts_with(c.sent, "HTTP/1.1 200 OK\r\n"));
    EXPECT_TRUE(contains(c.sent, "\r\nContent-Type: text/plain\r\n"));
    EXPECT_FALSE(contains(c.sent, "Connection: close"));
    EXPECT_EQ("\r\n\r\n0123456789", c.sent.substr(c.sent.size() - 14));
}

TEST(rpc_http_server, split_request_line)
{
    const auto c =
        feed_chunks({"POST /echo HTTP/1.1\r\n", "Host: x\r\nContent-Length: 10\r\n\r\n0123456789"});

    ASSERT_EQ(2u, c.results.size());
    EXPECT_TRUE(c.results[0]);
    EXPECT_TRUE(c.results[1]);
    ASSERT_EQ(1u, c.requests.size());
    EXPECT_EQ("0123456789", c.requests[0].body);
}

TEST(rpc_http_server, split_header_terminator)
{
    for (const std::size_t split : {1u, 2u, 3u})
    {
        const std::size_t at = get_echo.size() - split;
        const auto c = feed_chunks({get_echo.substr(0, at), get_echo.substr(at)});

        ASSERT_EQ(2u, c.results.size()) << split;
        EXPECT_TRUE(c.results[0]) << split;
        EXPECT_TRUE(c.results[1]) << split;
        EXPECT_EQ(1u, c.requests.size()) << split;
    }
}

TEST(rpc_http_server, one_byte_at_a_time)
{
    const std::string request = "POST /echo HTTP/1.1\r\nHost: x\r\nContent-Length: 4\r\n\r\ntest";
    std::vector<std::string> chunks;
    for (const char c : request)
        chunks.emplace_back(1, c);

    const auto c = feed_chunks(chunks);
    ASSERT_EQ(request.size(), c.results.size());
    for (const bool result : c.results)
        EXPECT_TRUE(result);
    ASSERT_EQ(1u, c.requests.size());
    EXPECT_EQ("test", c.requests[0].body);
}

TEST(rpc_http_server, pipelined_requests)
{
    const std::string first = "POST /echo HTTP/1.1\r\nHost: x\r\nContent-Length: 3\r\n\r\none";
    const std::string second = "POST /echo HTTP/1.1\r\nHost: x\r\nContent-Length: 3\r\n\r\ntwo";

    const auto together = feed(first + second);
    ASSERT_EQ(1u, together.results.size());
    EXPECT_TRUE(together.results[0]);
    ASSERT_EQ(2u, together.requests.size());
    EXPECT_EQ("one", together.requests[0].body);
    EXPECT_EQ("two", together.requests[1].body);
    EXPECT_EQ(2u, count(together.sent, "HTTP/1.1 200 OK\r\n"));

    const std::size_t half = second.size() / 2;
    const auto split = feed_chunks({first + second.substr(0, half), second.substr(half)});
    ASSERT_EQ(2u, split.results.size());
    EXPECT_TRUE(split.results[0]);
    EXPECT_TRUE(split.results[1]);
    ASSERT_EQ(2u, split.requests.size());
    EXPECT_EQ("two", split.requests[1].body);
}

TEST(rpc_http_server, rejects_malformed_requests)
{
    for (const std::string request :
         {"POST /echo HTTP/1.1\r\nHost: x\r\nContent-Length: 5abc\r\n\r\n0123456789",
          "POST /echo HTTP/1.1\r\nHost: x\r\nContent-Length: 0\r\nContent-Length: 4\r\n\r\ntest",
          "POST /echo HTTP/1.1\r\nHost: x\r\nContent-Length: 0, 4\r\n\r\ntest",
          "POST /echo HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: "
          "chunked\r\n\r\n4\r\ntest\r\n0\r\n\r\n",
          "POST /echo HTTP/1.1\r\nHost: x\r\nContent-Length: 4\r\nTransfer-Encoding: "
          "chunked\r\n\r\n"
          "test",
          "GET /echo HTTP/1.1\r\nBad Header Without Colon\r\nHost: x\r\n\r\n",
          "GET /echo HTTP/1.1\r\nHost: x\r\nBad Header Without Colon\r\n\r\n",
          "GET /echo HTTP/1.1\r\nHost: x\r\nX: a\nContent-Length: 4\r\n\r\ntest",
          "GET /echo\r\nHost: x\r\n\r\n", "GET /echo HTTP/2.0\r\nHost: x\r\n\r\n",
          "\nGET /echo HTTP/1.1\r\nHost: x\r\n\r\n", "\r\n\nGET /echo HTTP/1.1\r\nHost: x\r\n\r\n",
          "\rGET /echo HTTP/1.1\r\nHost: x\r\n\r\n"})
    {
        SCOPED_TRACE(request);
        expect_rejected(feed(request), "HTTP/1.1 400 Bad Request\r\n");
    }
}

TEST(rpc_http_server, rejects_non_http_before_header_end)
{
    // start of a TLS 1.2 ClientHello record; no header end ever arrives
    const std::string client_hello{"\x16\x03\x01\x02\x00\x01\x00\x01\xfc\x03\x03", 11};
    for (const std::string& request : std::vector<std::string>{
             client_hello, {"\x80\x2e\x01\x03\x01", 5}, " /echo HTTP/1.1\r\n",
             "GET\t/echo HTTP/1.1\r\n", "G(T /echo"})
    {
        SCOPED_TRACE(request);
        expect_rejected(feed(request), "HTTP/1.1 400 Bad Request\r\n");
    }

    // a byte at a time, the first one is enough
    const auto split = feed_chunks({client_hello.substr(0, 1), client_hello.substr(1)});
    expect_rejected(split, "HTTP/1.1 400 Bad Request\r\n");

    // a partial request, or one with an unknown or long method, still waits for its header
    for (const std::string& partial : std::vector<std::string>{
             "G", "GET", "GET ", "GET /echo HTTP/1.1\r\nHost: x\r\n", "FOO /echo HTTP/1.1\r\n",
             std::string(64, 'A')})
    {
        SCOPED_TRACE(partial);
        const auto c = feed(partial);
        ASSERT_EQ(1u, c.results.size());
        EXPECT_TRUE(c.results[0]);
        EXPECT_TRUE(c.sent.empty());
    }
}

TEST(rpc_http_server, obs_fold)
{
    // RFC 9112 5.2: Beast replaces the fold with spaces, so the folded line is part of the Host
    // value and never sets a body length; the spaces then make the Host invalid
    expect_rejected(feed("POST /echo HTTP/1.1\r\nHost: x\r\n Content-Length: 4\r\n\r\ntest"),
                    "HTTP/1.1 400 Bad Request\r\n");

    // a fold in any other field is kept as part of its value
    const auto c = feed("POST /echo HTTP/1.1\r\nHost: x\r\nX: a\r\n Content-Length: 4\r\n\r\ntest");
    ASSERT_EQ(1u, c.results.size());
    EXPECT_TRUE(c.results[0]);
    ASSERT_EQ(1u, c.requests.size());
    EXPECT_TRUE(c.requests[0].body.empty());
    EXPECT_EQ(1u, count(c.sent, "HTTP/1.1 ")) << c.sent;
}

TEST(rpc_http_server, leading_empty_lines)
{
    const auto one = feed("\r\n" + get_echo);
    ASSERT_EQ(1u, one.results.size());
    EXPECT_TRUE(one.results[0]);
    EXPECT_EQ(1u, one.requests.size());

    const auto max = feed("\r\n\r\n\r\n\r\n" + get_echo);
    ASSERT_EQ(1u, max.results.size());
    EXPECT_TRUE(max.results[0]);
    EXPECT_EQ(1u, max.requests.size());

    expect_rejected(feed("\r\n\r\n\r\n\r\n\r\n" + get_echo), "HTTP/1.1 400 Bad Request\r\n");

    // only empty lines so far: wait for the request
    const auto waiting = feed("\r\n\r\n");
    ASSERT_EQ(1u, waiting.results.size());
    EXPECT_TRUE(waiting.results[0]);
    EXPECT_TRUE(waiting.sent.empty());

    const auto split = feed_chunks({"\r", "\n\r", "\n", get_echo});
    ASSERT_EQ(4u, split.results.size());
    for (const bool result : split.results)
        EXPECT_TRUE(result);
    EXPECT_EQ(1u, split.requests.size());

    // the count is per request, and a stray CRLF after a body doesn't break the next request
    const auto pipelined =
        feed("POST /echo HTTP/1.1\r\nHost: x\r\nContent-Length: 4\r\n\r\ntest\r\n" + get_echo +
             "\r\n\r\n\r\n\r\n" + get_echo);
    ASSERT_EQ(1u, pipelined.results.size());
    EXPECT_TRUE(pipelined.results[0]);
    EXPECT_EQ(3u, pipelined.requests.size());
}

TEST(rpc_http_server, unknown_target)
{
    const auto c = feed("GET /nope HTTP/1.1\r\nHost: x\r\n\r\n");
    ASSERT_EQ(1u, c.results.size());
    EXPECT_TRUE(c.results[0]);
    EXPECT_TRUE(starts_with(c.sent, "HTTP/1.1 404 Not Found\r\n"));
    EXPECT_TRUE(contains(c.sent, "\r\nContent-Length: 0\r\n"));
    // the old server's default
    EXPECT_TRUE(contains(c.sent, "\r\nContent-Type: text/plain\r\n"));
}

TEST(rpc_http_server, routes_on_path)
{
    for (const std::string target :
         {"/echo?a=b", "http://example.com/echo", "HTTPS://example.com:18081/echo?x",
          "http://[::1]:18081/echo", "http://[v1.x:y]/echo", "http://ex%41mple.com/echo"})
    {
        const auto c = feed("GET " + target + " HTTP/1.1\r\nHost: x\r\n\r\n");
        ASSERT_EQ(1u, c.requests.size()) << target;
        // handlers still see the full target
        EXPECT_EQ(target, c.requests[0].target);
    }

    for (const std::string target : {"ftp://example.com/echo", "http://example.com?echo", "echo"})
    {
        const auto c = feed("GET " + target + " HTTP/1.1\r\nHost: x\r\n\r\n");
        EXPECT_TRUE(c.requests.empty()) << target;
        EXPECT_TRUE(starts_with(c.sent, "HTTP/1.1 404 Not Found\r\n")) << target;
    }

    // an absolute-form target needs a valid authority
    for (const std::string target :
         {"http:///echo", "https://?x", "http://", "http://user@example.com/echo",
          "http://exa mple.com/echo", "http://[::1/echo", "http://[::1]x/echo",
          "http://[::1]:x/echo", "http://[]/echo", "http://[g::1]/echo", "http://[fe80::1%25eth0]/echo",
          "http://[v1.]/echo", "http://[vx.y]/echo", "http://example.com:port/echo",
          "http://example.com:1:2/echo", "http://:18081/echo", "http://ex%4/echo",
          "http://ex%zzample.com/echo", "http://ex[ample.com/echo"})
    {
        SCOPED_TRACE(target);
        expect_rejected(feed("GET " + target + " HTTP/1.1\r\nHost: x\r\n\r\n"),
                        "HTTP/1.1 400 Bad Request\r\n");
    }
}

TEST(rpc_http_server, connection_close)
{
    const auto c = feed("GET /echo HTTP/1.1\r\nHost: x\r\nConnection: Close\r\n\r\n" + get_echo);
    ASSERT_EQ(1u, c.results.size());
    EXPECT_FALSE(c.results[0]);
    EXPECT_EQ(1u, c.requests.size());
    EXPECT_EQ(1u, count(c.sent, "HTTP/1.1 "));
    EXPECT_TRUE(contains(c.sent, "\r\nConnection: close\r\n"));
}

TEST(rpc_http_server, connection_options)
{
    // RFC 9110 7.6.1: `Connection` is a list
    const auto listed =
        feed("GET /echo HTTP/1.1\r\nHost: x\r\nConnection: keep-alive, close\r\n\r\n");
    ASSERT_EQ(1u, listed.results.size());
    EXPECT_FALSE(listed.results[0]);
    EXPECT_TRUE(contains(listed.sent, "\r\nConnection: close\r\n"));

    // RFC 9112 9.3: HTTP/1.0 closes unless asked to keep alive
    const auto http10 = feed("GET /echo HTTP/1.0\r\n\r\n");
    ASSERT_EQ(1u, http10.results.size());
    EXPECT_FALSE(http10.results[0]);
    EXPECT_EQ(1u, http10.requests.size());

    const auto http10_kept = feed("GET /echo HTTP/1.0\r\nConnection: Keep-Alive\r\n\r\n");
    ASSERT_EQ(1u, http10_kept.results.size());
    EXPECT_TRUE(http10_kept.results[0]);

    // close in Connection beats Proxy-Connection: keep-alive
    for (const std::string fields :
         {"Connection: close\r\nProxy-Connection: keep-alive\r\n",
          "Proxy-Connection: keep-alive\r\nConnection: close\r\n",
          "Connection: keep-alive\r\nConnection: close\r\n"})
    {
        SCOPED_TRACE(fields);
        const auto c = feed("GET /echo HTTP/1.0\r\n" + fields + "\r\n" + get_echo);
        ASSERT_EQ(1u, c.results.size());
        EXPECT_FALSE(c.results[0]);
        EXPECT_EQ(1u, c.requests.size());
        EXPECT_TRUE(contains(c.sent, "\r\nConnection: close\r\n"));
    }

    // Proxy-Connection is ignored (RFC 9112, 9.3)
    const auto proxy_close =
        feed("GET /echo HTTP/1.1\r\nHost: x\r\nProxy-Connection: close\r\n\r\n" + get_echo);
    ASSERT_EQ(1u, proxy_close.results.size());
    EXPECT_TRUE(proxy_close.results[0]);
    EXPECT_EQ(2u, proxy_close.requests.size());
    EXPECT_FALSE(contains(proxy_close.sent, "\r\nConnection: close\r\n"));

    const auto proxy_keep = feed("GET /echo HTTP/1.0\r\nProxy-Connection: keep-alive\r\n\r\n");
    ASSERT_EQ(1u, proxy_keep.results.size());
    EXPECT_FALSE(proxy_keep.results[0]);
    EXPECT_TRUE(contains(proxy_keep.sent, "\r\nConnection: close\r\n"));
}

TEST(rpc_http_server, host_required)
{
    expect_rejected(feed("GET /echo HTTP/1.1\r\n\r\n"), "HTTP/1.1 400 Bad Request\r\n");
    expect_rejected(feed("GET /echo HTTP/1.1\r\nHost: a\r\nHost: b\r\n\r\n"),
                    "HTTP/1.1 400 Bad Request\r\n");
    expect_rejected(feed("GET /echo HTTP/1.0\r\nHost: a\r\nHost: b\r\n\r\n"),
                    "HTTP/1.1 400 Bad Request\r\n");

    // HTTP/1.0 doesn't require it
    const auto http10 = feed("GET /echo HTTP/1.0\r\n\r\n");
    EXPECT_EQ(1u, http10.requests.size());
}

TEST(rpc_http_server, host_validated)
{
    for (const std::string host :
         {"example.com", "example.com:18081", "127.0.0.1:18081", "[::1]:18081", "[::1]",
          "[::ffff:127.0.0.1]", "example.com:", "", "::1", "2001:db8::1", "::ffff:127.0.0.1",
          "fe80::1%eth0"})
    {
        const auto c = feed("GET /echo HTTP/1.1\r\nHost: " + host + "\r\n\r\n");
        EXPECT_EQ(1u, c.requests.size()) << host;
    }

    for (const std::string host : {"a b", "user@example.com", "a\tb", "a/b", "[::1", "[::1]x",
                                   "example.com:abc", "a:1:2", ":18081", "[fe80::1%eth0]",
                                   "fe80::1%", "fe80::1%a/b", "::1%eth0%1", "v1.a:b", "1::2::3"})
    {
        SCOPED_TRACE(host);
        expect_rejected(feed("GET /echo HTTP/1.1\r\nHost: " + host + "\r\n\r\n"),
                        "HTTP/1.1 400 Bad Request\r\n");
    }
}

TEST(rpc_http_server, head)
{
    const auto c =
        feed("HEAD /echo HTTP/1.1\r\nHost: x\r\nContent-Length: 4\r\n\r\ntest" + get_echo);
    ASSERT_EQ(1u, c.results.size());
    EXPECT_TRUE(c.results[0]);
    ASSERT_EQ(2u, c.requests.size());
    EXPECT_EQ("HEAD", c.requests[0].method);

    // the body's length is reported but the body itself isn't sent, so the next response
    // follows straight after the first header block
    const std::size_t second = c.sent.find("HTTP/1.1 200 OK\r\n", 1);
    ASSERT_NE(std::string::npos, second);
    const std::string_view first{c.sent.data(), second};
    EXPECT_TRUE(contains(first, "\r\nContent-Length: 4\r\n"));
    EXPECT_EQ("\r\n\r\n", first.substr(first.size() - 4));
}

TEST(rpc_http_server, options)
{
    const auto c = feed("OPTIONS /echo HTTP/1.1\r\nHost: x\r\n\r\n");
    ASSERT_EQ(1u, c.results.size());
    EXPECT_TRUE(c.results[0]);
    EXPECT_TRUE(c.requests.empty());
    EXPECT_TRUE(starts_with(c.sent, "HTTP/1.1 200 OK\r\n"));
}

TEST(rpc_http_server, method_not_allowed)
{
    for (const std::string method : {"PUT", "DELETE", "TRACE", "FOO", "get", "Post"})
    {
        SCOPED_TRACE(method);
        const auto c = feed(method + " /echo HTTP/1.1\r\nHost: x\r\nContent-Length: 4\r\n\r\ntest");
        expect_rejected(c, "HTTP/1.1 405 Method Not Allowed\r\n");
        EXPECT_TRUE(contains(c.sent, "\r\nAllow: GET, HEAD, POST, OPTIONS\r\n"));
    }
}

TEST(rpc_http_server, expect_continue)
{
    const std::string header =
        "POST /echo HTTP/1.1\r\nHost: x\r\nExpect: 100-continue\r\nContent-Length: 4\r\n\r\n";

    // body not sent yet: the client is told to go ahead
    const auto waiting = feed_chunks({header, "test"});
    ASSERT_EQ(2u, waiting.results.size());
    EXPECT_TRUE(waiting.results[0]);
    EXPECT_TRUE(waiting.results[1]);
    ASSERT_EQ(1u, waiting.requests.size());
    EXPECT_TRUE(starts_with(waiting.sent, "HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 200 OK\r\n"));

    // body already here: no interim response
    const auto sent_together = feed(header + "test");
    EXPECT_TRUE(starts_with(sent_together.sent, "HTTP/1.1 200 OK\r\n"));

    // ignored for HTTP/1.0
    const auto http10 = feed_chunks(
        {"POST /echo HTTP/1.0\r\nExpect: 100-continue\r\nContent-Length: 4\r\n\r\n", "test"});
    EXPECT_TRUE(starts_with(http10.sent, "HTTP/1.1 200 OK\r\n"));

    expect_rejected(feed("POST /echo HTTP/1.1\r\nHost: x\r\nExpect: something\r\n\r\n"),
                    "HTTP/1.1 417 Expectation Failed\r\n");
}

TEST(rpc_http_server, handler_exception)
{
    const auto c = feed("GET /throw HTTP/1.1\r\nHost: x\r\n\r\n");
    ASSERT_EQ(1u, c.results.size());
    EXPECT_FALSE(c.results[0]);
    EXPECT_TRUE(starts_with(c.sent, "HTTP/1.1 500 Internal Server Error\r\n"));
    EXPECT_TRUE(contains(c.sent, "\r\nConnection: close\r\n"));
}

TEST(rpc_http_server, internal_error_closes)
{
    // as the old server did, any 500 closes, not only exceptions
    const auto c = feed("GET /fail HTTP/1.1\r\nHost: x\r\n\r\n" + get_echo);
    ASSERT_EQ(1u, c.results.size());
    EXPECT_FALSE(c.results[0]);
    EXPECT_TRUE(c.requests.empty());
    EXPECT_EQ(1u, count(c.sent, "HTTP/1.1 "));
    EXPECT_TRUE(contains(c.sent, "\r\nConnection: close\r\n"));
}

TEST(rpc_http_server, header_too_large)
{
    const std::string start = "GET /echo HTTP/1.1\r\nHost: x\r\nX: ";
    expect_rejected(feed_chunks({start + std::string(100'000, 'a'), "\r\n\r\n"}),
                    "HTTP/1.1 431 Request Header Fields Too Large\r\n");
    expect_rejected(feed(start + std::string(100'000, 'a') + "\r\n\r\n"),
                    "HTTP/1.1 431 Request Header Fields Too Large\r\n");
}

TEST(rpc_http_server, header_limit_without_line_end)
{
    // the limit also covers bytes not yet passed to Beast
    const std::string start = "GET /" + std::string(99'990, 'a');
    std::vector<std::string> chunks;
    for (std::size_t i = 0; i < start.size(); i += 1'000)
        chunks.push_back(start.substr(i, 1'000));
    chunks.push_back(std::string(20, 'a'));

    const auto c = feed_chunks(chunks);
    ASSERT_EQ(chunks.size(), c.results.size());
    EXPECT_FALSE(c.results.back());
    EXPECT_TRUE(c.requests.empty());
    EXPECT_TRUE(starts_with(c.sent, "HTTP/1.1 431 Request Header Fields Too Large\r\n")) << c.sent;
}

TEST(rpc_http_server, header_limit_across_fields)
{
    // many complete fields, each in its own read; Beast before 1.87 doesn't count
    // these against its own limit
    std::vector<std::string> chunks{"GET /echo HTTP/1.1\r\nHost: x\r\n"};
    const std::string field = "X: " + std::string(997, 'a') + "\r\n";
    for (std::size_t i = 0; i < 101; ++i)
        chunks.push_back(field);
    chunks.push_back("\r\n");

    const auto c = feed_chunks(chunks);
    ASSERT_GE(c.results.size(), 2u);
    EXPECT_LT(c.results.size(), chunks.size());
    EXPECT_FALSE(c.results.back());
    EXPECT_TRUE(c.requests.empty());
    EXPECT_TRUE(starts_with(c.sent, "HTTP/1.1 431 Request Header Fields Too Large\r\n")) << c.sent;
}

TEST(rpc_http_server, long_line_in_pieces)
{
    // a long line sent a few bytes at a time
    std::string field = "X: " + std::string(60'000, 'a');
    const std::string request = "POST /echo HTTP/1.1\r\nHost: x\r\n" + field +
                                "\r\nContent-Length: 4\r\n\r\ntest";
    std::vector<std::string> chunks;
    for (std::size_t i = 0; i < request.size(); i += 3)
        chunks.push_back(request.substr(i, 3));

    const auto c = feed_chunks(chunks);
    ASSERT_EQ(chunks.size(), c.results.size());
    for (const bool result : c.results)
        EXPECT_TRUE(result);
    ASSERT_EQ(1u, c.requests.size());
    EXPECT_EQ("test", c.requests[0].body);
}

TEST(rpc_http_server, folded_field_in_pieces)
{
    // a folded field sent line by line shouldn't be reparsed per line
    std::vector<std::string> chunks{"POST /echo HTTP/1.1\r\nHost: x\r\nX: a"};
    for (std::size_t i = 0; i < 30'000; ++i)
        chunks.push_back("\r\n ");
    chunks.push_back("\r\nContent-Length: 4\r\n\r\ntest");

    const auto c = feed_chunks(chunks);
    ASSERT_EQ(chunks.size(), c.results.size());
    for (const bool result : c.results)
        EXPECT_TRUE(result);
    ASSERT_EQ(1u, c.requests.size());
    EXPECT_EQ("test", c.requests[0].body);
}

TEST(rpc_http_server, field_too_large)
{
    // under the header limit, but over Beast's limit for one field value
    expect_rejected(
        feed("GET /echo HTTP/1.1\r\nHost: x\r\nX: " + std::string(70'000, 'a') + "\r\n\r\n"),
        "HTTP/1.1 431 Request Header Fields Too Large\r\n");
}

TEST(rpc_http_server, header_limit_with_split_terminator)
{
    // Beast limits each field value to 64 KiB, so two fields make up the size
    std::string header = "GET /echo HTTP/1.1\r\nHost: x\r\nX: ";
    header.append(50'000, 'a').append("\r\nY: ");
    header.append(100'000 - header.size(), 'a');

    // a maximum-size header is accepted however its terminator is split
    const std::string terminator = "\r\n\r\n";
    for (const std::size_t split : {0u, 1u, 2u, 3u})
    {
        const auto c =
            feed_chunks({header + terminator.substr(0, split), terminator.substr(split)});
        EXPECT_EQ(1u, c.requests.size()) << split;
    }

    // one byte over the limit, with the final read ending the header. Beast < 1.87 doesn't
    // count the request line, hence the long one.
    std::string long_line = "GET /echo?" + std::string(60'000, 'a') + " HTTP/1.1\r\nHost: x\r\nX: ";
    long_line.append(header.size() + 1 - long_line.size(), 'a');
    for (const std::string& over : {header + "a", long_line})
    {
        // (a split at 3 is rejected on the first read)
        ASSERT_EQ(header.size() + 1, over.size());
        for (const std::size_t split : {0u, 1u, 2u})
        {
            SCOPED_TRACE(split);
            const auto c =
                feed_chunks({over + terminator.substr(0, split), terminator.substr(split)});
            ASSERT_EQ(2u, c.results.size());
            EXPECT_TRUE(c.results[0]);
            EXPECT_FALSE(c.results[1]);
            EXPECT_TRUE(c.requests.empty());
            EXPECT_TRUE(starts_with(c.sent, "HTTP/1.1 431 Request Header Fields Too Large\r\n"))
                << c.sent.substr(0, 40);
        }
    }
}

TEST(rpc_http_server, content_too_large)
{
    const std::string request =
        "POST /echo HTTP/1.1\r\nHost: x\r\nContent-Length: 10\r\n\r\n0123456789";
    const auto max_content_length = [](const std::size_t max) -> setup_config
    {
        return [max](rpc::server_config& config)
        {
            config.max_content_length = max;
        };
    };
    expect_rejected(feed_chunks({request}, max_content_length(request.size() - 1)),
                    "HTTP/1.1 413 Payload Too Large\r\n");

    const auto accepted = feed_chunks({request}, max_content_length(request.size()));
    ASSERT_EQ(1u, accepted.results.size());
    EXPECT_TRUE(accepted.results[0]);
    EXPECT_EQ(1u, accepted.requests.size());
}

TEST(rpc_http_server, content_length_not_reserved)
{
    // reserving this much would fail on the first byte, yet it's within the default size limit
    const std::string length = std::to_string(std::numeric_limits<std::size_t>::max() - 1024);
    const auto c =
        feed("POST /echo HTTP/1.1\r\nHost: x\r\nContent-Length: " + length + "\r\n\r\nt");
    ASSERT_EQ(1u, c.results.size());
    EXPECT_TRUE(c.results[0]);
    EXPECT_TRUE(c.requests.empty());
    EXPECT_TRUE(c.sent.empty()) << c.sent;
}

TEST(rpc_http_server, unused_body_skipped)
{
    // OPTIONS and 404 skip the body, and the next request still follows it
    for (const std::string method : {"OPTIONS", "POST"})
    {
        SCOPED_TRACE(method);
        const auto c =
            feed(method + " /nope HTTP/1.1\r\nHost: x\r\nContent-Length: 4\r\n\r\ntest" + get_echo);
        ASSERT_EQ(1u, c.results.size());
        EXPECT_TRUE(c.results[0]);
        ASSERT_EQ(1u, c.requests.size());
        EXPECT_EQ("/echo", c.requests[0].target);
        EXPECT_EQ(2u, count(c.sent, "HTTP/1.1 ")) << c.sent;
    }
}

TEST(rpc_http_server, sends_per_response)
{
    // the header and body go in one send, however large the body
    for (const std::size_t size : {std::size_t{0}, std::size_t{1}, std::size_t{1024 * 1024}})
    {
        SCOPED_TRACE(size);
        const std::string body(size, 'x');
        const auto c = feed("POST /echo HTTP/1.1\r\nHost: x\r\nContent-Length: " +
                            std::to_string(size) + "\r\n\r\n" + body);
        ASSERT_EQ(1u, c.results.size());
        EXPECT_TRUE(c.results[0]);
        EXPECT_EQ(1u, c.sends);
        ASSERT_LE(4 + size, c.sent.size());
        EXPECT_EQ("\r\n\r\n" + body, c.sent.substr(c.sent.size() - 4 - size));
    }
}

TEST(rpc_http_server, send_failure_closes)
{
    // no body, empty body, nonempty body
    for (const std::string& request :
         {get_echo, std::string{"POST /echo HTTP/1.1\r\nHost: x\r\nContent-Length: 0\r\n\r\n"},
          std::string{"POST /echo HTTP/1.1\r\nHost: x\r\nContent-Length: 1\r\n\r\nx"}})
    {
        // alone and pipelined
        for (const std::string& input : {request, request + request})
        {
            for (const std::size_t successful_requests : {0u, 1u})
            {
                SCOPED_TRACE(input);
                SCOPED_TRACE(successful_requests);
                test_endpoint endpoint;
                epee::net_utils::connection_context_base context;
                rpc::server_config config;
                std::vector<captured_request> requests;
                config.routes = make_router(requests);
                rpc::http_connection connection{&endpoint, config, context};

                for (std::size_t i = 0; i < successful_requests; ++i)
                    ASSERT_TRUE(connection.handle_recv(request.data(), request.size()));

                endpoint.fail_send = true;
                EXPECT_FALSE(connection.handle_recv(input.data(), input.size()));
                EXPECT_EQ(successful_requests + 1, requests.size());
                EXPECT_EQ(successful_requests, endpoint.sends);
                EXPECT_EQ(1u, endpoint.failed_sends);
            }
        }
    }
}

TEST(rpc_http_server, connection_counts)
{
    test_endpoint endpoint;
    epee::net_utils::connection_context_base context{boost::uuids::uuid{}, make_ipv6("2001:db8::1"),
                                                     true, false};
    rpc::server_config config;
    const std::string key = rpc::connection_limit_key(context.m_remote_address);

    {
        rpc::http_connection first{&endpoint, config, context};
        ASSERT_TRUE(first.after_init_connection());
        {
            rpc::http_connection second{&endpoint, config, context};
            ASSERT_TRUE(second.after_init_connection());
            EXPECT_EQ(2u, config.connection_count);
            EXPECT_EQ(2u, config.connections[key]);
        }
        EXPECT_EQ(1u, config.connection_count);
        EXPECT_EQ(1u, config.connections[key]);

        rpc::http_connection never_initialized{&endpoint, config, context};
    }
    EXPECT_EQ(0u, config.connection_count);
    EXPECT_TRUE(config.connections.empty());
}

TEST(rpc_http_server, connection_limit_key)
{
    const auto a = make_ipv6("2001:db8:abcd:1234:1111:2222:3333:4444");
    const auto b = make_ipv6("2001:db8:abcd:1234:ffff:eeee:dddd:cccc");
    const auto c = make_ipv6("2001:db8:abcd:1235::1");
    EXPECT_EQ("2001:db8:abcd:1234::/64", rpc::connection_limit_key(a));
    EXPECT_EQ(rpc::connection_limit_key(a), rpc::connection_limit_key(b));
    EXPECT_NE(rpc::connection_limit_key(a), rpc::connection_limit_key(c));

    for (const char* const ungrouped :
         {"::1", "fe80::1", "fc00::1", "fd00::1", "::", "ff00::1", "fec0::1", "::ffff:203.0.113.1"})
    {
        const auto address = make_ipv6(ungrouped);
        EXPECT_EQ(address.host_str(), rpc::connection_limit_key(address)) << ungrouped;
    }

    std::uint32_t ip = 0;
    ASSERT_TRUE(epee::string_tools::get_ip_int32_from_string(ip, "203.0.113.1"));
    const epee::net_utils::network_address ipv4{epee::net_utils::ipv4_network_address{ip, 18081}};
    EXPECT_EQ(ipv4.host_str(), rpc::connection_limit_key(ipv4));
}

TEST(rpc_http_server, cors)
{
    const auto origins = [](std::vector<std::string> list) -> setup_config
    {
        return [list](rpc::server_config& config)
        {
            config.access_control_origins = list;
        };
    };
    const std::string from_a = "GET /echo HTTP/1.1\r\nHost: x\r\nOrigin: https://a\r\n\r\n";

    const auto allowed = feed_chunks({from_a}, origins({"https://a", "https://b"}));
    EXPECT_TRUE(contains(allowed.sent, "\r\nAccess-Control-Allow-Origin: https://a\r\n"))
        << allowed.sent;
    EXPECT_TRUE(contains(allowed.sent, "\r\nAccess-Control-Expose-Headers: www-authenticate\r\n"));
    EXPECT_TRUE(
        contains(allowed.sent, "\r\nAccess-Control-Allow-Methods: GET, HEAD, POST, OPTIONS\r\n"));
    EXPECT_FALSE(contains(allowed.sent, "Access-Control-Allow-Headers"));

    const auto any = feed_chunks({from_a}, origins({"*"}));
    EXPECT_TRUE(contains(any.sent, "\r\nAccess-Control-Allow-Origin: https://a\r\n")) << any.sent;

    const auto preflight = feed_chunks(
        {"OPTIONS /echo HTTP/1.1\r\nHost: x\r\nOrigin: https://a\r\n\r\n"}, origins({"https://a"}));
    EXPECT_TRUE(starts_with(preflight.sent, "HTTP/1.1 200 OK\r\n")) << preflight.sent;
    EXPECT_TRUE(contains(preflight.sent, "\r\nAccess-Control-Allow-Headers: Content-Type, "
                                         "Authorization, X-Requested-With\r\n"));

    for (const capture& c : {feed_chunks({from_a}, origins({"https://b"})), feed(from_a),
                             feed_chunks({get_echo}, origins({"*"}))})
        EXPECT_FALSE(contains(c.sent, "Access-Control")) << c.sent;
}

namespace
{
std::string trim(std::string_view s)
{
    const std::size_t first = s.find_first_not_of(" \t");
    if (first == std::string_view::npos) return {};
    return std::string{s.substr(first, s.find_last_not_of(" \t") - first + 1)};
}

// Reads a response header written by `http_connection` back into the form `http_client_auth` takes
epee::net_utils::http::http_response_info parse_response_header(const std::string_view response)
{
    epee::net_utils::http::http_response_info out{};
    out.m_response_code = std::stoi(std::string{response.substr(9, 3)});

    std::string_view fields = response.substr(0, response.find("\r\n\r\n") + 2);
    fields.remove_prefix(fields.find("\r\n") + 2);
    while (!fields.empty())
    {
        const std::string_view line = fields.substr(0, fields.find("\r\n"));
        fields.remove_prefix(line.size() + 2);
        const std::size_t colon = line.find(':');
        out.m_header_info.m_etc_fields.emplace_back(
            std::string{line.substr(0, colon)},
            trim(line.substr(colon + 1)));
    }
    return out;
}
} // namespace

TEST(rpc_http_server, digest_auth)
{
    test_endpoint endpoint;
    epee::net_utils::connection_context_base context;
    std::vector<captured_request> requests;
    rpc::server_config config;
    config.routes = make_router(requests);
    config.login.emplace("user", epee::wipeable_string{"pass"});
    config.rng = [](const std::size_t size, std::uint8_t* const out)
    {
        for (std::size_t i = 0; i < size; ++i)
            out[i] = std::uint8_t(i);
    };
    rpc::http_connection connection{&endpoint, config, context};

    const auto send = [&](const std::string& request)
    {
        endpoint.sent.clear();
        return connection.handle_recv(request.data(), request.size());
    };

    // challenged on any target, including unknown ones, and the connection stays open
    for (const std::string target : {"/echo", "/nope"})
    {
        ASSERT_TRUE(send("GET " + target + " HTTP/1.1\r\nHost: x\r\n\r\n"));
        EXPECT_TRUE(starts_with(endpoint.sent, "HTTP/1.1 401 Unauthorized\r\n")) << endpoint.sent;
        EXPECT_TRUE(contains(endpoint.sent, "\r\nWWW-authenticate: Digest ")) << endpoint.sent;
        EXPECT_TRUE(contains(endpoint.sent, "\r\nContent-Type: text/html\r\n")) << endpoint.sent;
        EXPECT_FALSE(contains(endpoint.sent, "Connection: close")) << endpoint.sent;
    }
    EXPECT_TRUE(requests.empty());

    // an unauthenticated body is dropped, without losing the next request
    ASSERT_TRUE(send("POST /echo HTTP/1.1\r\nHost: x\r\nContent-Length: 4\r\n\r\ntest" + get_echo));
    EXPECT_EQ(2u, count(endpoint.sent, "HTTP/1.1 401 Unauthorized\r\n")) << endpoint.sent;

    // still told to continue, though the body is then dropped
    ASSERT_TRUE(send(
        "POST /echo HTTP/1.1\r\nHost: x\r\nExpect: 100-continue\r\nContent-Length: 4\r\n\r\n"));
    EXPECT_EQ("HTTP/1.1 100 Continue\r\n\r\n", endpoint.sent);
    ASSERT_TRUE(send("test"));
    EXPECT_TRUE(starts_with(endpoint.sent, "HTTP/1.1 401 Unauthorized\r\n")) << endpoint.sent;
    EXPECT_TRUE(requests.empty());

    // preflights are answered without credentials
    ASSERT_TRUE(send("OPTIONS /echo HTTP/1.1\r\nHost: x\r\n\r\n"));
    EXPECT_TRUE(starts_with(endpoint.sent, "HTTP/1.1 200 OK\r\n")) << endpoint.sent;

    ASSERT_TRUE(send(get_echo));
    epee::net_utils::http::http_client_auth client{{"user", epee::wipeable_string{"pass"}}};
    ASSERT_EQ(epee::net_utils::http::http_client_auth::kSuccess,
              client.handle_401(parse_response_header(endpoint.sent)));

    const auto authorization = client.get_auth_field("GET", "/echo?a=1");
    ASSERT_TRUE(bool(authorization));
    ASSERT_TRUE(send("GET /echo?a=1 HTTP/1.1\r\nHost: x\r\n" + authorization->first + ": " +
                     authorization->second + "\r\n\r\n"));
    EXPECT_TRUE(starts_with(endpoint.sent, "HTTP/1.1 200 OK\r\n")) << endpoint.sent;
    ASSERT_EQ(1u, requests.size());
    EXPECT_EQ("/echo?a=1", requests[0].target);

    // the digest covers the target
    const auto other = client.get_auth_field("GET", "/echo");
    ASSERT_TRUE(bool(other));
    ASSERT_TRUE(send("GET /fail HTTP/1.1\r\nHost: x\r\n" + other->first + ": " + other->second +
                     "\r\n\r\n"));
    EXPECT_TRUE(starts_with(endpoint.sent, "HTTP/1.1 401 Unauthorized\r\n")) << endpoint.sent;
}

TEST(rpc_http_server, host_limit)
{
    rpc::server_config config;
    config.max_public_ip_connections = 1;
    config.max_private_ip_connections = 2;
    config.max_connections = 3;

    const auto public_a = make_ipv6("2001:db8::1");
    const auto public_b = make_ipv6("2001:db8::2"); // same /64 as `public_a`
    const auto loopback = make_ipv6("::1");

    EXPECT_FALSE(config.is_host_limit(public_a));
    config.connections[rpc::connection_limit_key(public_a)] = 1;
    config.connection_count = 1;
    EXPECT_TRUE(config.is_host_limit(public_a));
    EXPECT_TRUE(config.is_host_limit(public_b));

    config.connections[rpc::connection_limit_key(loopback)] = 1;
    config.connection_count = 2;
    EXPECT_FALSE(config.is_host_limit(loopback));
    config.connections[rpc::connection_limit_key(loopback)] = 2;
    EXPECT_TRUE(config.is_host_limit(loopback));

    config.connection_count = 3;
    EXPECT_TRUE(config.is_host_limit(make_ipv6("2001:db8:1::1")));
}

TEST(rpc_http_server, server_options_checked)
{
    rpc::server_options too_many_public{};
    too_many_public.max_connections = 1;
    too_many_public.max_public_ip_connections = 2;
    too_many_public.max_private_ip_connections = 1;
    EXPECT_THROW((void)rpc::http_server{}.init(rpc::router{}, too_many_public),
                 std::invalid_argument);

    rpc::server_options too_many_private{};
    too_many_private.max_connections = 1;
    too_many_private.max_public_ip_connections = 1;
    too_many_private.max_private_ip_connections = 2;
    EXPECT_THROW((void)rpc::http_server{}.init(rpc::router{}, too_many_private),
                 std::invalid_argument);

    rpc::server_options no_rng{};
    no_rng.login.emplace("user", epee::wipeable_string{"pass"});
    EXPECT_THROW((void)rpc::http_server{}.init(rpc::router{}, no_rng), std::invalid_argument);
}

TEST(rpc_http_server, serves_over_tcp)
{
    // the handler runs on the server's thread
    std::atomic<unsigned> requests{0};
    rpc::router routes;
    routes.add("/echo", [&requests](const rpc::http_request& q, const rpc::connection_context&)
    {
        ++requests;
        rpc::http_response r{};
        r.body = epee::byte_slice{std::string{q.body}};
        return r;
    });

    rpc::server_options options{};
    options.bind_ip = "127.0.0.1";
    options.ssl = epee::net_utils::ssl_support_t::e_ssl_support_disabled;

    rpc::http_server server;
    ASSERT_TRUE(server.init(std::move(routes), std::move(options)));
    ASSERT_NE(0, server.get_binded_port());
    ASSERT_TRUE(server.run(1, false));

    boost::asio::io_context io;
    boost::asio::ip::tcp::socket socket{io};
    socket.connect({boost::asio::ip::make_address("127.0.0.1"),
                    static_cast<unsigned short>(server.get_binded_port())});

    const std::string request = "POST /echo HTTP/1.1\r\nHost: x\r\nContent-Length: 5\r\n"
                                "Connection: close\r\n\r\nhello";
    boost::asio::write(socket, boost::asio::buffer(request));

    std::string response;
    boost::system::error_code error;
    boost::asio::read(socket, boost::asio::dynamic_buffer(response), error);
    EXPECT_EQ(boost::asio::error::eof, error) << error.message();

    EXPECT_TRUE(starts_with(response, "HTTP/1.1 200 OK\r\n")) << response;
    EXPECT_TRUE(contains(response, "\r\nConnection: close\r\n")) << response;
    EXPECT_TRUE(contains(response, "\r\n\r\nhello")) << response;
    EXPECT_EQ(1u, requests.load());

    server.send_stop_signal();
    EXPECT_TRUE(server.timed_wait_server_stop(5000));
}

// Cases carried over from the old server's tests in `http.cpp`
TEST(rpc_http_server, legacy_content_length_cases)
{
    const std::string start = "POST /echo HTTP/1.1\r\nHost: x\r\n";

    for (const char* const fields :
         {"Content-Length: 4\r\nContent-Length: 04\r\n", "Content-Length: 4, 04\r\n",
          "Content-Length: 4, 04\r\nContent-Length: 4\r\n"})
    {
        SCOPED_TRACE(fields);
        // repeated lengths are accepted from Boost 1.73 (RFC 9112 6.3 allows either)
#if BOOST_VERSION >= 107300
        const auto c = feed(start + fields + "\r\ntest");
        ASSERT_EQ(1u, c.requests.size());
        EXPECT_EQ("test", c.requests[0].body);
#else
        expect_rejected(feed(start + fields + "\r\ntest"), "HTTP/1.1 400 Bad Request\r\n");
#endif
    }

    for (const char* const fields :
         {"Content-Length: 5abc\r\n", "Content-Length: 0x10\r\n", "Content-Length: +10\r\n",
          "Content-Length: 1 0\r\n", "Content-Length: abc\r\n",
          "Content-Length: 0\r\nContent-Length: 4\r\n",
          "Content-Length: 4\r\nContent-Length: 0\r\n", "Content-Length: 0, 4\r\n",
          "Content-Length: 4, nope\r\n", "Content-Length: , 4\r\n", "Content-Length: 4,\r\n",
          "Content-Length: 999999999999999999999999999999999999\r\n"})
    {
        SCOPED_TRACE(fields);
        expect_rejected(feed(start + fields + "\r\ntest"), "HTTP/1.1 400 Bad Request\r\n");
    }
}

TEST(rpc_http_server, legacy_transfer_encoding_cases)
{
    for (const char* const fields : {"Transfer-Encoding:\r\n", "Transfer-Encoding: identity\r\n",
                                     "Transfer-Encoding: chunked\r\n",
                                     "Transfer-Encoding: chunked\r\nTransfer-Encoding: chunked\r\n",
                                     "Transfer-Encoding: gzip, chunked\r\n",
                                     "Content-Length: 4\r\nTransfer-Encoding: chunked\r\n",
                                     "Transfer-Encoding: chunked\r\nContent-Length: 4\r\n"})
    {
        SCOPED_TRACE(fields);
        expect_rejected(feed("POST /echo HTTP/1.1\r\nHost: x\r\n" + std::string{fields} +
                             "\r\n4\r\ntest\r\n0\r\n\r\n"),
                        "HTTP/1.1 400 Bad Request\r\n");
    }
}

TEST(rpc_http_server, legacy_header_line_cases)
{
    expect_rejected(feed("GET /echo HTTP/1.1\r\nBad Header Without Colon\r\nHost: x\r\n\r\n"),
                    "HTTP/1.1 400 Bad Request\r\n");
    expect_rejected(feed("GET /echo HTTP/1.1\r\nHost: x\r\nBad Header Without Colon\r\n\r\n"),
                    "HTTP/1.1 400 Bad Request\r\n");

    const auto unknown = feed("GET /echo HTTP/1.1\r\nX-Test: abc\r\nHost: x\r\n\r\n");
    EXPECT_EQ(1u, unknown.requests.size());
}

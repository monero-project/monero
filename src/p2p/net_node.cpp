// Copyright (c) 2014-2024, The Monero Project
//
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without modification, are
// permitted provided that the following conditions are met:
//
// 1. Redistributions of source code must retain the above copyright notice, this list of
//    conditions and the following disclaimer.
//
// 2. Redistributions in binary form must reproduce the above copyright notice, this list
//    of conditions and the following disclaimer in the documentation and/or other
//    materials provided with the distribution.
//
// 3. Neither the name of the copyright holder nor the names of its contributors may be
//    used to endorse or promote products derived from this software without specific
//    prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND ANY
// EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF
// MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL
// THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
// SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
// PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
// INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT,
// STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF
// THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
//
// Parts of this file are originally copyright (c) 2012-2013 The Cryptonote developers

#include <boost/algorithm/string/find_iterator.hpp>
#include <boost/algorithm/string/finder.hpp>
#include <boost/chrono/duration.hpp>
#include <boost/endian/conversion.hpp>
#include <boost/optional/optional.hpp>
#include <boost/thread/future.hpp>
#include <boost/utility/string_ref.hpp>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <utility>
#include <tuple>

#include "common/command_line.h"
#include "crypto/crypto.h"
#include "cryptonote_core/cryptonote_core.h"
#include "cryptonote_protocol/cryptonote_protocol_defs.h"
#include "net_node.h"
#include "net/net_utils_base.h"
#include "net/socks.h"
#include "net/parse.h"
#include "net/tor_address.h"
#include "net/i2p_address.h"
#include "p2p/p2p_protocol_defs.h"
#include "string_tools.h"

namespace
{
    constexpr const boost::chrono::milliseconds future_poll_interval{500};
    constexpr const std::chrono::seconds socks_connect_timeout{P2P_DEFAULT_SOCKS_CONNECT_TIMEOUT};
    constexpr const std::chrono::seconds sam_connect_timeout{P2P_DEFAULT_I2P_SAM_CONNECT_TIMEOUT};

    std::int64_t get_max_connections(const boost::iterator_range<boost::string_ref::const_iterator> value) noexcept
    {
        // -1 is default, 0 is error
        if (value.empty())
            return -1;

        std::uint32_t out = 0;
        if (epee::string_tools::get_xtype_from_string(out, std::string{value.begin(), value.end()}))
            return out;
        return 0;
    }

    boost::optional<std::int64_t> get_i2p_sam_max_connections(const boost::iterator_range<boost::string_ref::const_iterator> value)
    {
        if (value.empty())
            return std::int64_t{-1};

        std::uint32_t out = 0;
        if (!epee::string_tools::get_xtype_from_string(out, std::string{value.begin(), value.end()}))
            return boost::none;
        return std::int64_t{out};
    }

    bool start_socks(std::shared_ptr<net::socks::client> client, const net::socks::endpoint& proxy, const epee::net_utils::network_address& remote)
    {
        CHECK_AND_ASSERT_MES(client != nullptr, false, "Unexpected null client");

        bool set = false;
        switch (remote.get_type_id())
        {
        case net::tor_address::get_type_id():
            set = client->set_connect_command(remote.as<net::tor_address>(), std::addressof(proxy.userinfo));
            break;
        case net::i2p_address::get_type_id():
            set = client->set_connect_command(remote.as<net::i2p_address>(), std::addressof(proxy.userinfo));
            break;
        case epee::net_utils::ipv4_network_address::get_type_id():
            set = client->set_connect_command(remote.as<epee::net_utils::ipv4_network_address>(), std::addressof(proxy.userinfo));
            break;
        case epee::net_utils::ipv6_network_address::get_type_id():
            if (client->socks_version() == net::socks::version::v5)
            {
                set = client->set_connect_command(remote.as<epee::net_utils::ipv6_network_address>(), std::addressof(proxy.userinfo));
                break;
            }
            [[fallthrough]];
        default:
            MERROR("Unsupported network address in socks_connect. Try socks5://");
            return false;
        }

        const bool sent =
            set && net::socks::client::connect_and_send(std::move(client), proxy.address);
        CHECK_AND_ASSERT_MES(sent, false, "Unexpected failure to init socks client");
        return true;
    }

    [[nodiscard]] bool start_sam(std::shared_ptr<net::sam::client> client, const boost::asio::ip::tcp::endpoint& router, const net::i2p_address& remote)
    {
        CHECK_AND_ASSERT_MES(client != nullptr, false, "Unexpected null client");
        if (!client->set_connect_command(remote)) return false;
        return net::sam::client::connect_and_send(std::move(client), router);
    }
}

namespace nodetool
{
    const command_line::arg_descriptor<std::string> arg_p2p_bind_ip        = {"p2p-bind-ip", "Interface for p2p network protocol (IPv4)", "0.0.0.0"};
    const command_line::arg_descriptor<std::string> arg_p2p_bind_ipv6_address        = {"p2p-bind-ipv6-address", "Interface for p2p network protocol (IPv6)", "::"};
    const command_line::arg_descriptor<std::string, false, true, 2> arg_p2p_bind_port = {
        "p2p-bind-port"
      , "Port for p2p network protocol (IPv4)"
      , std::to_string(config::P2P_DEFAULT_PORT)
      , {{ &cryptonote::arg_testnet_on, &cryptonote::arg_stagenet_on }}
      , [](std::array<bool, 2> testnet_stagenet, bool defaulted, std::string val)->std::string {
          if (testnet_stagenet[0] && defaulted)
            return std::to_string(config::testnet::P2P_DEFAULT_PORT);
          else if (testnet_stagenet[1] && defaulted)
            return std::to_string(config::stagenet::P2P_DEFAULT_PORT);
          return val;
        }
      };
    const command_line::arg_descriptor<std::string, false, true, 2> arg_p2p_bind_port_ipv6 = {
        "p2p-bind-port-ipv6"
      , "Port for p2p network protocol (IPv6)"
      , std::to_string(config::P2P_DEFAULT_PORT)
      , {{ &cryptonote::arg_testnet_on, &cryptonote::arg_stagenet_on }}
      , [](std::array<bool, 2> testnet_stagenet, bool defaulted, std::string val)->std::string {
          if (testnet_stagenet[0] && defaulted)
            return std::to_string(config::testnet::P2P_DEFAULT_PORT);
          else if (testnet_stagenet[1] && defaulted)
            return std::to_string(config::stagenet::P2P_DEFAULT_PORT);
          return val;
        }
      };

    const command_line::arg_descriptor<uint32_t>    arg_p2p_external_port  = {"p2p-external-port", "External port for p2p network protocol (if port forwarding used with NAT)", 0};
    const command_line::arg_descriptor<bool>        arg_p2p_allow_local_ip = {"allow-local-ip", "Allow local ip add to peer list, mostly in debug purposes"};
    const command_line::arg_descriptor<std::vector<std::string> > arg_p2p_add_peer   = {"add-peer", "Manually add peer to local peerlist"};
    const command_line::arg_descriptor<std::vector<std::string> > arg_p2p_add_priority_node   = {"add-priority-node", "Specify list of peers to connect to and attempt to keep the connection open"};
    const command_line::arg_descriptor<std::vector<std::string> > arg_p2p_add_exclusive_node   = {"add-exclusive-node", "Specify list of peers to connect to only."
                                                                                                  " If this option is given the options add-priority-node and seed-node are ignored"};
    const command_line::arg_descriptor<std::vector<std::string> > arg_p2p_seed_node   = {"seed-node", "Connect to a node to retrieve peer addresses, and disconnect"};
    const command_line::arg_descriptor<std::vector<std::string> > arg_tx_proxy = {"tx-proxy", "Send local txes through proxy: <network-type>,[socks5://[user:pass@]]<socks-host:port>[,max_connections][,disable_noise] i.e. \"tor,127.0.0.1:9050,100,disable_noise\""};
    const command_line::arg_descriptor<bool> arg_enforce_tor_stream_isolation = {
      "enforce-tor-stream-isolation", "Mandate working Tor stream isolation for --proxy and --tx-proxy tor. Connections are refused if the SOCKS server does not support username/password authentication (e.g. it is configured for no-auth only). The program will fail to start if the proxy is not socks5 or is given user credentials", false
    };
    const command_line::arg_descriptor<std::vector<std::string> > arg_anonymous_inbound = {"anonymous-inbound", "<hidden-service-address>,<[bind-ip:]port>[,max_connections] i.e. \"x.onion,127.0.0.1:18083,100\""};
    const command_line::arg_descriptor<std::string> arg_i2p_sam = {"i2p-sam", "Use I2P router's SAM bridge for proxying network traffic: <router-ip:sam-port>[,max_out_connections[,max_in_connections]] i.e. \"127.0.0.1:7656,32,0\" (0 disables that direction). Inbound keeps a persistent I2P key in the data directory, and its address is announced to peers"};
    const command_line::arg_descriptor<std::string> arg_ban_list = {"ban-list", "Specify ban list file, one address or subnet per line"};
    const command_line::arg_descriptor<bool> arg_p2p_hide_my_port   =    {"hide-my-port", "Do not announce yourself as peerlist candidate", false, true};
    const command_line::arg_descriptor<bool> arg_no_sync = {"no-sync", "Don't synchronize the blockchain with other peers", false};
    const command_line::arg_descriptor<bool> arg_enable_dns_blocklist = {"enable-dns-blocklist", "Apply realtime blocklist from DNS", false};

    const command_line::arg_descriptor<bool>        arg_no_igd  = {"no-igd", "Disable UPnP port mapping"};
    const command_line::arg_descriptor<std::string> arg_igd = {"igd", "UPnP port mapping (disabled)", "disabled"};
    const command_line::arg_descriptor<bool>        arg_p2p_use_ipv6  = {"p2p-use-ipv6", "Enable IPv6 for p2p", false};
    const command_line::arg_descriptor<bool>        arg_p2p_ignore_ipv4  = {"p2p-ignore-ipv4", "Ignore unsuccessful IPv4 bind for p2p", false};
    const command_line::arg_descriptor<int64_t>     arg_out_peers = {"out-peers", "set max number of out peers", P2P_DEFAULT_CONNECTIONS_COUNT};
    const command_line::arg_descriptor<int64_t>     arg_in_peers = {"in-peers", "set max number of in peers", -1};
    const command_line::arg_descriptor<int> arg_tos_flag = {"tos-flag", "set TOS flag", -1};

    const command_line::arg_descriptor<int64_t> arg_limit_rate_up = {"limit-rate-up", "set P2P upload limit [kB/s] (does not apply to RPC traffic)", P2P_DEFAULT_LIMIT_RATE_UP};
    const command_line::arg_descriptor<int64_t> arg_limit_rate_down = {"limit-rate-down", "set P2P download limit [kB/s] (does not apply to RPC traffic)", P2P_DEFAULT_LIMIT_RATE_DOWN};
    const command_line::arg_descriptor<int64_t> arg_limit_rate = {"limit-rate", "set P2P upload and download limit [kB/s] (does not apply to RPC traffic)", -1};

    const command_line::arg_descriptor<bool> arg_pad_transactions = {
      "pad-transactions", "Pad relayed transactions to help defend against traffic volume analysis", false
    };
    const command_line::arg_descriptor<uint32_t> arg_max_connections_per_ip = {"max-connections-per-ip", "Maximum number of inbound p2p connections allowed from the same IPv4 address or shared across a public IPv6 /64 subnet", 1};

    bool set_tor_stream_isolation(net::socks::endpoint& proxy, const boost::string_ref uri, const char* option)
    {
        // Without a scheme the socks version was not chosen by the user
        const bool has_scheme = uri.find("://") != boost::string_ref::npos;
        if (has_scheme && proxy.ver != net::socks::version::v5)
            return false;
        if (!proxy.userinfo.user.empty() || !proxy.userinfo.pass.empty())
            return false;

        if (!has_scheme)
        {
            MCWARNING("global", "No socks version given to --" << option << ", defaulting to socks5 to enable Tor stream isolation");
            proxy.ver = net::socks::version::v5;
        }

        // Tor SOCKS authentication extension, format 0: the password is the
        // isolation token. Reusing it within a zone permits circuit sharing
        // there, while a different token prevents sharing between zones.
        proxy.userinfo.user = "<torS0X>0";
        proxy.userinfo.pass = epee::string_tools::pod_to_hex(crypto::rand<crypto::hash>());
        return true;
    }

    boost::optional<std::vector<proxy>> get_proxies(boost::program_options::variables_map const& vm)
    {
        namespace ip = boost::asio::ip;

        std::vector<proxy> proxies{};

        const std::vector<std::string> args = command_line::get_arg(vm, arg_tx_proxy);
        proxies.reserve(args.size());

        for (const boost::string_ref arg : args)
        {
            proxies.emplace_back();

            auto next = boost::algorithm::make_split_iterator(arg, boost::algorithm::first_finder(","));
            CHECK_AND_ASSERT_MES(!next.eof() && !next->empty(), boost::none, "No network type for --" << arg_tx_proxy.name);
            const boost::string_ref zone{next->begin(), next->size()};

            ++next;
            CHECK_AND_ASSERT_MES(!next.eof() && !next->empty(), boost::none, "No host:port given for --" << arg_tx_proxy.name);
            const boost::string_ref proxy{next->begin(), next->size()};

            ++next;
            for (unsigned count = 0; !next.eof(); ++count, ++next)
            {
                if (2 <= count)
                {
                    MERROR("Too many ',' characters given to --" << arg_tx_proxy.name);
                    return boost::none;
                }

                if (boost::string_ref{next->begin(), next->size()} == "disable_noise")
                    proxies.back().noise = false;
                else
                {
                    proxies.back().max_connections = get_max_connections(*next);
                    if (proxies.back().max_connections == 0)
                    {
                        MERROR("Invalid max connections given to --" << arg_tx_proxy.name);
                        return boost::none;
                    }
                }
            }

            switch (epee::net_utils::zone_from_string(zone))
            {
            case epee::net_utils::zone::tor:
                proxies.back().zone = epee::net_utils::zone::tor;
                break;
            case epee::net_utils::zone::i2p:
                proxies.back().zone = epee::net_utils::zone::i2p;
                break;
            default:
                MERROR("Invalid network for --" << arg_tx_proxy.name);
                return boost::none;
            }

            auto endpoint = net::socks::endpoint::get(proxy, true);
            if (!endpoint)
            {
                MERROR("Invalid --" << arg_tx_proxy.name << " value: " << endpoint.error().message());
                return boost::none;
            }

            if (std::any_of(endpoint->resolved_addresses.begin(), endpoint->resolved_addresses.end(),
                [&endpoint](const ip::tcp::endpoint& address) { return address != endpoint->address; }))
            {
                MCERROR("global", "Hostname for --" << arg_tx_proxy.name << " resolves to multiple addresses; use an IP address or a hostname with one address");
                return boost::none;
            }

            if (proxies.back().zone == epee::net_utils::zone::tor)
            {
                const bool enforce = command_line::get_arg(vm, arg_enforce_tor_stream_isolation);
                if (set_tor_stream_isolation(*endpoint, proxy, arg_tx_proxy.name))
                    proxies.back().isolation = enforce ? stream_isolation::enforced : stream_isolation::best_effort;
                else if (enforce)
                {
                    MCERROR("global", "--" << arg_enforce_tor_stream_isolation.name << " requires a socks5 --" << arg_tx_proxy.name << " without user credentials, i.e. --" << arg_tx_proxy.name << " tor,socks5://127.0.0.1:9050");
                    return boost::none;
                }
                else
                    MCWARNING("global", "Tor stream isolation is disabled for --" << arg_tx_proxy.name << " due to unsupported configuration: it requires a socks5 proxy without user credentials");
            }

            proxies.back().address = std::move(*endpoint);
        }

        return proxies;
    }

    boost::optional<std::vector<anonymous_inbound>> get_anonymous_inbounds(boost::program_options::variables_map const& vm)
    {
        std::vector<anonymous_inbound> inbounds{};

        const std::vector<std::string> args = command_line::get_arg(vm, arg_anonymous_inbound);
        inbounds.reserve(args.size());

        for (const boost::string_ref arg : args)
        {
            inbounds.emplace_back();

            auto next = boost::algorithm::make_split_iterator(arg, boost::algorithm::first_finder(","));
            CHECK_AND_ASSERT_MES(!next.eof() && !next->empty(), boost::none, "No inbound address for --" << arg_anonymous_inbound.name);
            const boost::string_ref address{next->begin(), next->size()};

            ++next;
            CHECK_AND_ASSERT_MES(!next.eof() && !next->empty(), boost::none, "No local port given for --" << arg_anonymous_inbound.name);
            const boost::string_ref bind{next->begin(), next->size()};
            const std::string local_bind = bind.find(':') == boost::string_ref::npos ? "127.0.0.1:" + std::string{bind} : std::string{bind};
            const std::size_t colon = local_bind.find(':');

            ++next;
            if (!next.eof())
            {
                inbounds.back().max_connections = get_max_connections(*next);
                if (inbounds.back().max_connections == 0)
                {
                    MERROR("Invalid max connections given to --" << arg_tx_proxy.name);
                    return boost::none;
                }
            }

            expect<epee::net_utils::network_address> our_address = net::get_network_address(address, 0);
            switch (our_address ? our_address->get_type_id() : epee::net_utils::address_type::invalid)
            {
            case net::tor_address::get_type_id():
                inbounds.back().our_address = std::move(*our_address);
                inbounds.back().default_remote = net::tor_address::unknown();
                break;
            case net::i2p_address::get_type_id():
                inbounds.back().our_address = std::move(*our_address);
                inbounds.back().default_remote = net::i2p_address::unknown();
                break;
            default:
                MERROR("Invalid inbound address (" << address << ") for --" << arg_anonymous_inbound.name << ": " << (our_address ? "invalid type" : our_address.error().message()));
                return boost::none;
            }

            if (inbounds.back().our_address == epee::net_utils::network_address{})
                return boost::none;

            std::uint32_t ip = 0;
            std::uint16_t port = 0;
            if (!epee::string_tools::parse_peer_from_string(ip, port, local_bind))
            {
                MERROR("Invalid ipv4:port given for --" << arg_anonymous_inbound.name);
                return boost::none;
            }
            inbounds.back().local_ip = local_bind.substr(0, colon);
            inbounds.back().local_port = local_bind.substr(colon + 1);
        }

        return inbounds;
    }

    boost::optional<i2p_sam_config> get_i2p_sam_config(const boost::program_options::variables_map& vm)
    {
        i2p_sam_config out{};

        const std::string arg = command_line::get_arg(vm, arg_i2p_sam);
        const boost::string_ref arg_ref{arg};

        auto next = boost::algorithm::make_split_iterator(arg_ref, boost::algorithm::first_finder(","));
        CHECK_AND_ASSERT_MES(!next.eof() && !next->empty(), boost::none, "No ip:port given for --" << arg_i2p_sam.name);
        out.endpoint = std::string{next->begin(), next->size()};

        ++next;
        for (unsigned int count = 0; !next.eof(); ++count, ++next)
        {
            if (2 <= count)
            {
                MERROR("Too many ',' characters given to --" << arg_i2p_sam.name);
                return boost::none;
            }

            const auto max_connections = get_i2p_sam_max_connections(*next);
            if (!max_connections)
            {
                MERROR("Invalid max connections given to --" << arg_i2p_sam.name);
                return boost::none;
            }

            (count == 0 ? out.max_out_connections : out.max_in_connections) = *max_connections;
        }

        return out;
    }

    bool is_filtered_command(const epee::net_utils::network_address& address, int command)
    {
        switch (command)
        {
        case nodetool::COMMAND_HANDSHAKE_T<cryptonote::CORE_SYNC_DATA>::ID:
        case nodetool::COMMAND_TIMED_SYNC_T<cryptonote::CORE_SYNC_DATA>::ID:
        case cryptonote::NOTIFY_NEW_TRANSACTIONS::ID:
            return false;
        default:
            break;
        }

        if (address.get_zone() == epee::net_utils::zone::public_)
            return false;

        MWARNING("Filtered command (#" << command << ") to/from " << address.str());
        return true;
    }

    boost::optional<boost::asio::ip::tcp::socket>
    socks_connect_internal(const std::atomic<bool>& stop_signal, boost::asio::io_context& service, const net::socks::endpoint& proxy, const epee::net_utils::network_address& remote, const stream_isolation isolation)
    {
        if (stop_signal)
            return boost::none;

        using socket_type = net::socks::client::stream_type::socket;
        using client_result = std::pair<boost::system::error_code, socket_type>;

        struct notify
        {
            boost::promise<client_result> socks_promise;

            void operator()(boost::system::error_code error, socket_type&& sock)
            {
                socks_promise.set_value(std::make_pair(error, std::move(sock)));
            }
        };

        net::socks::client::close_on_exit close_client{};
        boost::unique_future<client_result> socks_result{};
        {
            boost::promise<client_result> socks_promise{};
            socks_result = socks_promise.get_future();

            auto client = net::socks::make_connect_client(
                boost::asio::ip::tcp::socket{service}, proxy.ver, notify{std::move(socks_promise)}
             );
            close_client.self = client;
            if (isolation == stream_isolation::enforced)
                client->require_userpass();
            if (!start_socks(std::move(client), proxy, remote))
                return boost::none;
        }

        const auto start = std::chrono::steady_clock::now();
        while (socks_result.wait_for(future_poll_interval) == boost::future_status::timeout)
        {
            if (socks_connect_timeout < std::chrono::steady_clock::now() - start)
            {
                MERROR("Timeout on socks connect (" << proxy.address << " to " << remote.str() << ")");
                return boost::none;
            }

            if (stop_signal)
                return boost::none;
        }

        try
        {
            auto result = socks_result.get();
            if (!result.first)
            {
                if (isolation == stream_isolation::best_effort && !close_client.self->sent_userpass())
                {
                    static std::atomic<bool> warned{false};
                    if (!warned.exchange(true))
                        MCWARNING("global", "Tor stream isolation is not active: socks proxy " << proxy.address << " did not ask for the generated credentials");
                }
                close_client.self.reset();
                return {std::move(result.second)};
            }

            MERROR("Failed to make socks connection to " << remote.str() << " (via " << proxy.address << "): " << result.first.message());
            if (isolation == stream_isolation::enforced && result.first == net::socks::error::userpass_not_selected)
            {
                static std::atomic<bool> reported{false};
                if (!reported.exchange(true))
                    MCERROR("global", "Socks proxy " << proxy.address << " does not support username/password authentication, refusing connections through it because of --" << arg_enforce_tor_stream_isolation.name);
            }
        }
        catch (boost::broken_promise const&)
        {}

        return boost::none;
    }

    boost::optional<std::pair<boost::asio::ip::tcp::socket, std::string>>
    sam_connect_internal(const std::atomic<bool>& stop_signal, boost::asio::io_context& service, const boost::asio::ip::tcp::endpoint& router, const net::i2p_address& remote, const std::string& session_id)
    {
        using socket_type = net::sam::client::stream_type::socket;
        using client_result = std::tuple<boost::system::error_code, socket_type, std::string>;

        struct notify
        {
            boost::promise<client_result> sam_promise;

            void operator()(boost::system::error_code error, socket_type&& sock, std::string&& initial_data)
            {
                sam_promise.set_value(std::make_tuple(error, std::move(sock), std::move(initial_data)));
            }
        };

        net::sam::client::close_on_exit close_client{};
        boost::unique_future<client_result> sam_result{};
        {
            boost::promise<client_result> sam_promise{};
            sam_result = sam_promise.get_future();

            auto client = net::sam::make_connect_client(
                boost::asio::ip::tcp::socket{service}, notify{std::move(sam_promise)}
            );
            close_client.self = client;

            client->set_session_id(session_id);

            if (!start_sam(std::move(client), router, remote))
                return boost::none;
        }

        const auto start = std::chrono::steady_clock::now();
        while (sam_result.wait_for(future_poll_interval) == boost::future_status::timeout)
        {
            if (sam_connect_timeout < std::chrono::steady_clock::now() - start)
            {
                MERROR("Timeout on SAM connect (" << router << " to " << remote.str() << ")");
                return boost::none;
            }

            if (stop_signal) return boost::none;
        }

        try
        {
            auto result = sam_result.get();
            const auto& error = std::get<0>(result);
            if (!error)
            {
                close_client.self.reset();
                return {std::make_pair(std::move(std::get<1>(result)), std::move(std::get<2>(result)))};
            }

            MERROR("Failed to make SAM connection to " << remote.str() << " (via " << router << "): " << error.message());
        }
        catch (const boost::broken_promise&) {}

        return boost::none;
    }

}

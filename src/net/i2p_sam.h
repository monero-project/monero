// Copyright (c) 2018-2026, The Monero Project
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

#pragma once

#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/strand.hpp>
#include <boost/system/error_code.hpp>
#include <boost/asio/steady_timer.hpp>
#include <atomic>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <utility>
#include <cstdint>
#include <string>
#include <string_view>
#include <chrono>

#include "net/i2p_address.h"
#include "net/parse.h"
#include "net/net_utils_base.h"

namespace net
{
namespace sam
{
    /**
     * Possible SAM protocol errors. Defined here:
     * https://i2p.net/en/docs/api/samv3/
     */
    enum class error : int
    {
        cant_reach_peer = 1, ///< Peer exists, but cannot be reached
        i2p_error,           ///< A generic I2P error
        invalid_key,         ///< Specified key is not valid
        invalid_id,          ///< Invalid stream ID
        timeout,             ///< Timeout while waiting for an event
        duplicated_dest,     ///< Specified destination is already in use
        key_not_found,       ///< Naming system couldn't resolve the given name
        peer_not_found,      ///< Peer couldn't be found on the network
        leaseset_not_found,  ///< Leaseset couldn't be found
        duplicated_id,       ///< Session ID is already in use
        already_accepting,   ///< There is already a pending `STREAM ACCEPT` for this session
        noversion,           ///< I2P router does not support SAM version

        parse_failed,        ///< Parse failed (not a standard SAM error code)
        bad_peer_destination ///< Incoming peer's destination line is invalid (not a standard SAM error code)
    };

    //! @return boost::system::error_category for net::sam namespace
    const boost::system::error_category& error_category() noexcept;

    //! @return net::sam::error as a boost::system::error_code.
    inline boost::system::error_code make_error_code(error value) noexcept
    {
        return boost::system::error_code{int(value), sam::error_category()};
    }

    //! States of the SAM connection process.
    enum class state : std::uint8_t
    {
        hello_version,
        dest_generate,
        session_create,
        stream_accept,
        stream_connect
    };

    //! Base class for a connection to a network peer over I2P.
    class client : public std::enable_shared_from_this<client>
    {
    protected:
        boost::asio::ip::tcp::socket socket_;
        const boost::asio::strand<boost::asio::ip::tcp::socket::executor_type> strand_;

        //! Timeout for the pending read or write.
        boost::asio::steady_timer deadline_;

        //! Bumped on reconnect so a completion from an abandoned attempt can be ignored.
        std::uint64_t generation_{0};

        //! Bumped when a deadline is armed or its operation completes, so stale callbacks are ignored.
        std::uint64_t op_id_{0};

        /**
         * Set by an expired `deadline_`; `done()` is deferred to the operation's own completion
         * handler, since closing the socket doesn't guarantee the operation has stopped using its buffer.
         */
        bool timed_out_{false};

        /**
         * Held by `shared_ptr` so a reconnect can give the client a fresh buffer without
         * invalidating one a still in-flight (composed) read is holding onto.
         */
        std::shared_ptr<std::string> line_{std::make_shared<std::string>()};
        std::string write_buffer_;

        //! Buffer used for whatever string value the current `state_` parameter needs.
        std::string reply_buffer_;

        //! A randomly-generated global SAM session ID. Only changed under `session_id_lock_`.
        std::string session_id_;
        mutable std::mutex session_id_lock_;

        //! I2P network address of the remote peer (if applicable).
        net::i2p_address remote_peer_;

        bool stream_accept_listening_{false};

        //! Current state of the connection process.
        state state_;

        //! Reply timeouts: one for most commands, plus a longer one for `SESSION CREATE` (tunnel setup can take minutes).
        std::chrono::steady_clock::duration command_timeout_;
        std::chrono::steady_clock::duration session_create_timeout_;

    public:
        using stream_type = boost::asio::ip::tcp;

        //! Invoked after `send` function completes or fails.
        virtual void done(boost::system::error_code error) = 0;

        struct send_hello_version;

        /**
         * Socket ownership is passed into this.
         * Does not have to be in connected state.
         */
        explicit client(stream_type::socket&& socket);

        client(const client&) = delete;
        virtual ~client() = default;
        client& operator=(const client&) = delete;

        //! @return Ownership of the client socket object.
        [[nodiscard]] stream_type::socket take_socket() noexcept
        {
            return stream_type::socket{std::move(socket_)};
        }

        //! Only called from `done()`, when no read is in flight.
        [[nodiscard]] std::string take_buffered_data() noexcept
        {
            return std::exchange(*line_, std::string{});
        }

        //! @return Address of the remote I2P peer.
        const net::i2p_address& remote_address() const noexcept { return remote_peer_; }

        [[nodiscard]] bool set_connect_command(const net::i2p_address& address);

        //! Sets the SAM session ID used in later commands. Strips whitespace, since embedded
        //! spaces or newlines would otherwise let `id` inject extra SAM command parameters.
        void set_session_id(const std::string& id);

        //! @return The current SAM session ID. Thread-safe.
        std::string session_id() const;

        //! Sets the raw command sent by the next `async_write_command` call.
        void set_write_buffer(std::string in) noexcept { write_buffer_ = std::move(in); }

        //! Overrides the default command and `SESSION CREATE` timeouts. Call before `connect_and_send`.
        void set_timeouts(std::chrono::steady_clock::duration command, std::chrono::steady_clock::duration session_create) noexcept
        {
            command_timeout_ = command;
            session_create_timeout_ = session_create;
        }

        [[nodiscard]] static bool connect_and_send(std::shared_ptr<client> self_, const stream_type::endpoint& router);

        /*! Callback for closing socket. Thread-safe with `*send` functions;
            never blocks (uses strands). Only ever invoked via `close_on_exit`
            (NOP if `self_` is null), so it takes no arguments. */
        struct async_close
        {
            std::shared_ptr<client> self_;
            void operator()();
        };

        //! Calls `async_close` on `self` at destruction. NOP if `nullptr`.
        struct close_on_exit
        {
            std::shared_ptr<client> self;
            ~close_on_exit() { async_close{std::move(self)}(); }
        };

        static void async_write_command(const std::shared_ptr<client>& self);
        void handle_write(boost::system::error_code ec);
        void handle_read(boost::system::error_code ec, std::size_t bytes);

    protected:
        /**
         * The response to `STREAM ACCEPT` is unique in that the router will send the peer's
         * Base64 destination as a single line, and then start sending that peer's stream data
         * immediately after. This means that some of the P2P data can get pulled into the line
         * being parsed. The prior `STREAM STATUS` read can also over-read into `line_`, so
         * `line_` may already contain the destination line (or more) before any byte is read here.
         * `deadline_` is only armed once the destination line starts arriving.
         */
        void async_read_stream_accept(std::size_t start = 0, bool deadline_armed = false);

        //! Closes `socket_` if the current operation exceeds `timeout`.
        void arm_deadline(std::chrono::steady_clock::duration timeout);

    private:
        virtual void next_state(boost::system::error_code ec);

        //! Closes any sockets a derived class owns besides `socket_`. NOP here; called by `async_close`.
        virtual void close_extra_sockets() {}

        void async_read_line();

        //! Parses the STREAM ACCEPT reply line ending at index `newline` in `line_`, then erases it from `line_`.
        void handle_stream_accept_line(std::size_t newline);

        //! Logs the `MESSAGE` of an error reply, if it has one
        void log_router_message(std::string_view line, boost::system::error_code result) const;

        //! Parse response from router to get error code
        boost::system::error_code parse_result(std::string_view line);
    };

    //! A connection to an I2P router's SAM bridge.
    class control_socket : public client
    {
        //! Our private destination key; generated or retrieved from a file.
        std::string private_key_;

        //! Directory used to store the private destination key from `DEST GENERATE`.
        const std::string data_dir_;

        //! The local SAM bridge endpoint, stored so we can reconnect for `STREAM ACCEPT`.
        boost::asio::ip::tcp::endpoint router_endpoint_;

        //! Keeps the `SESSION CREATE` socket alive while we open a second connection.
        boost::asio::ip::tcp::socket session_socket_;

        /**
         * Shared by every `async_reconnect` call so that at most one reconnect chain is
         * ever in flight. Without this, a router restart can drop `socket_` and `session_socket_`
         * at nearly the same time, arming two independent timers that later race each other's
         * move-assignment into `socket_`.
         */
        boost::asio::steady_timer reconnect_timer_;

        std::uint8_t session_watch_byte_{0};

        //! Delay before each reconnect attempt.
        std::chrono::steady_clock::duration reconnect_delay_;

        //! Set by `async_stop`, or when retrying can't help (the key can't be saved or is rejected).
        bool stopped_{false};

        //! True after `SESSION CREATE` completes; read from outside the strand, so it's atomic.
        std::atomic<bool> session_established_{false};

        std::function<void(const net::i2p_address&)> destination_handler_;

        //! False for an outbound-only session; skips `STREAM ACCEPT` entirely.
        const bool accept_inbound_;

        void next_state(boost::system::error_code ec) override;

        //! Closes `session_socket_`, canceling the pending read of `watch_session_socket`.
        void close_extra_sockets() override;

        void watch_session_socket();

        /**
         * Recreates `socket_` and connects it to `router_endpoint_`, which starts the
         * connection over again using `HELLO VERSION`. SAM requires a new connection after
         * `SESSION CREATE` and after `STREAM ACCEPT` (when completed); the same is done after
         * `DEST GENERATE` for simplicity.
         */
        void connect_now();

    public:
        /**
         * Reconnects after a delay, unless marked as `immediate`; `keep_session` will only retry
         * the accept connection. Without this, an established outbound-only session receives a new
         * ID and the inbound one keeps its own.
         */
        void async_reconnect(bool keep_session, bool immediate = false);

        /**
         * Retries the accept connection if a session has already been created; otherwise, falls
         * back to a full async reconnect. Stops instead if the router rejected our saved key.
         */
        void reconnect_after_error(boost::system::error_code ec);

        /**
         * Closes every socket (ending the router's session) and stops reconnecting. Thread-safe.
         * The sockets are closed on the strand; keep the `io_context` running until the returned
         * future is ready. It's also ready, with `std::future_error`, if the `io_context` is
         * destroyed first.
         */
        std::future<void> async_stop();

        void set_destination_handler(std::function<void(const net::i2p_address&)> handler) noexcept { destination_handler_ = std::move(handler); }

        bool session_established() const noexcept { return session_established_; }

        //! Overrides the default reconnect delay. Call before `connect_and_send`.
        void set_reconnect_delay(std::chrono::steady_clock::duration delay) noexcept { reconnect_delay_ = delay; }

        /**
         * Socket ownership is passed into this. Does not have to be in connected state.
         * Starts with a random session ID.
         * `accept_inbound=false` ignores `private_key`/`data_dir`, uses `DESTINATION=TRANSIENT`,
         * and never sends `STREAM ACCEPT`.
         */
        explicit control_socket(std::string private_key, std::string data_dir, boost::asio::ip::tcp::socket&& socket, bool accept_inbound = true);

        [[nodiscard]] static bool connect_and_send(std::shared_ptr<control_socket> self_, const boost::asio::ip::tcp::endpoint& router);
    };

    /**
     * @brief Removes whitespace and newlines from a saved private key file.
     * @param key The raw key contents of the saved file.
     * @return The sanitized key.
     */
    [[nodiscard]] std::string sanitize_private_key(const std::string& key);

    /**
     * @brief Loads the private I2P destination key from a file, if one exists.
     * @param data_dir The directory to use for loading/storing the key file.
     * @param private_key Set to the loaded key, or left empty if none exists.
     * @return `false` if the key file exists but could not be read.
     */
    [[nodiscard]] bool private_key_from_file(const std::string& data_dir, std::string& private_key);

    /**
     * @brief Generates a random SAM session ID.
     * @return A string consisting of 10 random hex characters.
     */
    std::string random_session_id();

    /**
     * @brief Swaps between standard Base64 and I2P-style Base64.
     * @param in The string to convert between Base64 variants.
     * @return The converted string.
     */
    [[nodiscard]] std::string swap_base64(std::string_view in);

    /**
     * @brief Derives the public Base32 I2P address from a full Base64-encoded destination.
     * @param destination The destination string, encoded in I2P-style Base64.
     * @return The address derived from the destination.
     */
    net::i2p_address destination_to_address(std::string_view destination);

    /**
     * @brief Derives the public Base32 I2P address from a private destination.
     * @param private_destination The private destination, encoded in I2P-style Base64.
     * @return The address derived from the destination.
     */
    net::i2p_address session_destination_to_address(std::string_view private_destination);

    [[nodiscard]] boost::system::error_code get_value(std::string_view line, std::string_view key, std::string& out);

    //! @return The `MESSAGE` value of a reply, quoted or otherwise, or an empty string if there is none.
    [[nodiscard]] std::string get_message(std::string_view line);

    [[nodiscard]] boost::system::error_code parse_result_code(std::string_view line);

    [[nodiscard]] boost::system::error_code parse_hello_reply(std::string_view line);
    [[nodiscard]] boost::system::error_code parse_session_status(std::string_view line, std::string& destination);
    [[nodiscard]] boost::system::error_code parse_stream_status(std::string_view line);
    [[nodiscard]] boost::system::error_code parse_dest_reply(std::string_view line, std::string& private_key);

    [[nodiscard]] bool save_private_key(const std::string& data_dir, const std::string& private_key);

    template<typename Handler>
    class connect_client : public client
    {
        Handler handler_;

        virtual void done(boost::system::error_code error) override
        {
            handler_(error, take_socket(), take_buffered_data());
        }

    public:
        explicit connect_client(stream_type::socket&& router, Handler&& handler)
            : client(std::move(router))
            , handler_(std::move(handler))
        {}

        virtual ~connect_client() override {}
    };

    template<typename Handler>
    inline std::shared_ptr<client> make_connect_client(client::stream_type::socket&& router, Handler handler)
    {
        return std::make_shared<connect_client<Handler>>(std::move(router), std::move(handler));
    }
//----------------------------------------------------------------------------------------------------
    template<typename Handler>
    class control_client : public control_socket
    {
        Handler handler_;

        virtual void done(boost::system::error_code error) override
        {
            handler_(error, take_socket(), remote_address(), take_buffered_data());
            if (error) reconnect_after_error(error);
        }

    public:
        explicit control_client(std::string private_key, std::string data_dir, boost::asio::ip::tcp::socket&& router, Handler&& handler, bool accept_inbound = true)
            : control_socket(std::move(private_key), std::move(data_dir), std::move(router), accept_inbound)
            , handler_(std::move(handler))
        {}

        virtual ~control_client() override {}
    };

    template<typename Handler>
    inline std::shared_ptr<control_socket> make_control_client(std::string private_key, std::string data_dir, boost::asio::ip::tcp::socket&& router, Handler handler, bool accept_inbound = true)
    {
        return std::make_shared<control_client<Handler>>(std::move(private_key), std::move(data_dir), std::move(router), std::move(handler), accept_inbound);
    }
} // namespace sam
} // namespace net

namespace boost
{
namespace system
{
    template<>
    struct is_error_code_enum<net::sam::error>
        : true_type
    {};
} // namespace system
} // namespace boost

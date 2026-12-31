/// @file
/// @author rfree (current maintainer/user in monero.cc project - most of code is from CryptoNote)
/// @brief This is the original cryptonote protocol network-events handler, modified by us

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

// (may contain code and/or modifications by other developers)
// developer rfree: this code is caller of our new network code, and is modded; e.g. for rate limiting

#include <boost/optional/optional.hpp>
#include <boost/uuid/uuid.hpp>
#include <boost/uuid/uuid_generators.hpp>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <list>
#include <limits>
#include <ctime>

#include <cryptonote_core/cryptonote_core.h>
#include "cryptonote_protocol/cryptonote_protocol_handler.h"
#include "cryptonote_protocol/block_entry_utils.h"
#include "cryptonote_basic/cryptonote_format_utils.h"
#include "profile_tools.h"
#include "net/network_throttle-detail.hpp"
#include "common/pruning.h"
#include "common/util.h"
#include "misc_log_ex.h"
#include "scope_guard.h"

#undef MONERO_DEFAULT_LOG_CATEGORY
#define MONERO_DEFAULT_LOG_CATEGORY "net.cn"

#define MLOG_P2P_MESSAGE(x) MCINFO("net.p2p.msg", context << x)
#define MLOGIF_P2P_MESSAGE(init, test, x) \
  do { \
    const auto level = el::Level::Info; \
    const char *cat = "net.p2p.msg"; \
    if (ELPP->vRegistry()->allowed(level, cat)) { \
      init; \
      if (test) { \
        LOG_TO_STRING(x); \
        el::base::Writer(level, el::Color::Default, __FILE__, __LINE__, ELPP_FUNC, el::base::DispatchAction::NormalLog).construct(cat) << str; \
      } \
    } \
  } while(0)
#define MLOG_P2P_MESSAGE_DETAILS(x) MCTRACE("net.p2p.msg.dump", x)

#define MLOG_PEER_STATE(x) \
  MCINFO(MONERO_DEFAULT_LOG_CATEGORY, context << "[" << epee::string_tools::to_string_hex(context.m_pruning_seed) << "] state: " << x << " in state " << cryptonote::get_protocol_state_string(context.m_state))

#define BLOCK_QUEUE_NSPANS_MINIMUM             10  // minimum number of spans
#define BLOCK_QUEUE_SIZE_THRESHOLD (100*1024*1024) // MB
#define REQUEST_NEXT_SCHEDULED_SPAN_THRESHOLD_STANDBY (5 * 1000000) // microseconds
#define REQUEST_NEXT_SCHEDULED_SPAN_THRESHOLD (30 * 1000000) // microseconds
#define IDLE_PEER_KICK_TIME (240 * 1000000) // microseconds
#define NON_RESPONSIVE_PEER_KICK_TIME (20 * 1000000) // microseconds
#define DROP_ON_SYNC_WEDGE_THRESHOLD (30 * 1000000000ull) // nanoseconds
#define LAST_ACTIVITY_STALL_THRESHOLD (2.0f) // seconds
#define DROP_PEERS_ON_SCORE -2

namespace cryptonote
{
  //-----------------------------------------------------------------------------------------------------------------------
  static std::size_t max_n_txs_per_packet()
  {
    static const std::size_t MAX_N_TXS = get_command_max_bytes(NOTIFY_NEW_TRANSACTIONS::ID) / get_max_tx_size();
    CHECK_AND_ASSERT_MES(MAX_N_TXS > 0, 100/*sane default*/, "MAX_N_TXS is expected >0, something is wrong.");
    return MAX_N_TXS;
  }
  //-----------------------------------------------------------------------------------------------------------------------
  static void shrink_to_fit_hashes_container(std::vector<crypto::hash> &hashes_inout, int command)
  {
    const std::size_t max_n_hashes = max_n_tx_hashes_per_packet(command);
    if (max_n_hashes >= hashes_inout.size())
      return;

    // If this hits, it means we should look into updating the protocol for filling a node's empty txpool.
    // The pool complement protocol is not designed to handle refilling huge pools. We truncate to avoid the worst case
    // of connection drops, since missing pool txs is more desirable than dropped peers. But it would be better to have
    // a protocol capable of refilling an empty pool when the pool is large.
    MWARNING("Truncating " << (hashes_inout.size() - max_n_hashes) << " tx hashes for the pool complement");
    hashes_inout.resize(max_n_hashes);
  }
  //-----------------------------------------------------------------------------------------------------------------------
  template<class t_core>
    t_cryptonote_protocol_handler<t_core>::t_cryptonote_protocol_handler(t_core& rcore, nodetool::i_p2p_endpoint<connection_context>* p_net_layout, bool offline):m_core(rcore),
                                                                                                              m_p2p(p_net_layout),
                                                                                                              m_syncronized_connections_count(0),
                                                                                                              m_synchronized(offline),
                                                                                                              m_ask_for_txpool_complement(true),
                                                                                                              m_stopping(false),
                                                                                                              m_no_sync(false),
                                                                                                              m_block_sync_queue_time(0),
                                                                                                              m_block_queue_limit(0),
                                                                                                              m_request_manager(max_n_txs_per_packet(), P2P_DEFAULT_REQUEST_TIMEOUT, max_n_tx_hashes_per_packet(NOTIFY_TX_POOL_HASH::ID),
                                                                                                                  P2P_QUEUED_REQUEST_TIMEOUT)
  {
    if(!m_p2p)
      m_p2p = &m_p2p_stub;
  }
  //-----------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  bool t_cryptonote_protocol_handler<t_core>::init(const boost::program_options::variables_map& vm)
  {
    m_sync_timer.pause();
    m_sync_timer.reset();
    m_add_timer.pause();
    m_add_timer.reset();
    m_last_add_end_time = 0;
    m_sync_spans_downloaded = 0;
    m_sync_old_spans_downloaded = 0;
    m_sync_bad_spans_downloaded = 0;
    m_sync_download_chain_size = 0;
    m_sync_download_objects_size = 0;

    m_block_download_max_size = command_line::get_arg(vm, cryptonote::arg_block_download_max_size);
    m_sync_pruned_blocks = command_line::get_arg(vm, cryptonote::arg_sync_pruned_blocks);
    m_block_sync_queue_time = command_line::get_arg(vm, cryptonote::arg_block_sync_queue_time);

    return true;
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  void t_cryptonote_protocol_handler<t_core>::calculate_block_queue_limit(double blocks_per_second)
  {
    if (!(blocks_per_second > 0.0) || !std::isfinite(blocks_per_second))
    {
      MWARNING("Not updating block queue limit from invalid sync rate " << blocks_per_second);
      return;
    }

    // Multiply the duration first so a zero target stays zero even for very large rates.
    const long double requested_blocks = blocks_per_second * (60.0L * m_block_sync_queue_time);
    const long double max_block_queue_limit = static_cast<long double>(std::numeric_limits<uint64_t>::max());
    const uint64_t block_queue_limit = requested_blocks >= max_block_queue_limit
      ? std::numeric_limits<uint64_t>::max()
      : static_cast<uint64_t>(requested_blocks);
    m_block_queue_limit = block_queue_limit;
    MINFO("Calculated dynamic block queue limit: " << block_queue_limit << " blocks at "
        << blocks_per_second << " blocks per second");
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  bool t_cryptonote_protocol_handler<t_core>::deinit()
  {
    return true;
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  void t_cryptonote_protocol_handler<t_core>::set_p2p_endpoint(nodetool::i_p2p_endpoint<connection_context>* p2p)
  {
    if(p2p)
      m_p2p = p2p;
    else
      m_p2p = &m_p2p_stub;
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  void t_cryptonote_protocol_handler<t_core>::set_sync_state(cryptonote_connection_context& context, cryptonote_connection_context::state state)
  {
    assert(state == cryptonote_connection_context::state_synchronizing || state == cryptonote_connection_context::state_standby);
    const bool was_normal = context.m_state == cryptonote_connection_context::state_normal;
    context.m_state = state;
    // Pool responses are ignored while syncing.
    if (was_normal)
      m_request_manager.cancel_peer_requests(context.m_connection_id);
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  bool t_cryptonote_protocol_handler<t_core>::on_callback(cryptonote_connection_context& context)
  {
    LOG_PRINT_CCONTEXT_L2("callback fired");
    CHECK_AND_ASSERT_MES_CC( context.m_callback_request_count > 0, false, "false callback fired, but context.m_callback_request_count=" << context.m_callback_request_count);
    --context.m_callback_request_count;
    const bool request_txs = context.m_tx_request_notification.exchange(0);

    uint32_t notified = true;
    if (context.m_idle_peer_notification.compare_exchange_strong(notified, not notified))
    {
      if (context.m_state == cryptonote_connection_context::state_synchronizing && context.m_last_request_time != boost::date_time::not_a_date_time)
      {
        const boost::posix_time::ptime now = boost::posix_time::microsec_clock::universal_time();
        boost::posix_time::ptime timeout_start = context.m_last_request_time;
        if (context.m_last_request_timeout != boost::date_time::not_a_date_time)
          timeout_start = std::max(timeout_start, context.m_last_request_timeout);
        const boost::posix_time::time_duration dt = now - timeout_start;
        const auto ms = dt.total_microseconds();
        if (ms > IDLE_PEER_KICK_TIME || (context.m_expect_response && ms > NON_RESPONSIVE_PEER_KICK_TIME))
        {
          if (context.m_score >= 0 && context.m_last_request_timeout.is_not_a_date_time())
          {
            if (context.m_expect_response)
            {
              // Sync responses have no request ID, so keep the original request pending.
              context.m_last_request_timeout = now;
              MDEBUG(context << " extending wait for response " << context.m_expect_response);
              return true;
            }
            --context.m_score;
            MINFO(context << " kicking idle peer, last update " << (dt.total_microseconds() / 1.e6) << " seconds ago, expecting " << (int)context.m_expect_response);
            context.m_last_request_time = boost::date_time::not_a_date_time;
            context.m_expect_response = 0;
            context.m_refresh_for_next_span = false;
            context.m_expect_height = 0;
            context.m_requested_objects.clear();
            set_sync_state(context, cryptonote_connection_context::state_standby); // we'll go back to adding, then (if we can't), download
          }
          else
          {
            MINFO(context << " dropping idle peer after timeout");
            drop_connection_with_score(context, context.m_expect_response == 0 ? 1 : 5, false);
            return false;
          }
        }
      }
    }

    notified = true;
    if (context.m_new_stripe_notification.compare_exchange_strong(notified, not notified))
    {
      if (context.m_state == cryptonote_connection_context::state_normal)
        set_sync_state(context, cryptonote_connection_context::state_synchronizing);
    }

    if(context.m_state == cryptonote_connection_context::state_synchronizing && context.m_last_request_time == boost::posix_time::not_a_date_time)
      send_initial_chain_request(context);
    else if(context.m_state == cryptonote_connection_context::state_standby)
    {
      set_sync_state(context, cryptonote_connection_context::state_synchronizing);
      try_add_next_blocks(context);
    }

    // Check readiness and activate requests on this connection's strand, after
    // processing any sync transitions. Cancellation cannot race this work.
    if (request_txs &&
        context.m_state == cryptonote_connection_context::state_normal && is_synchronized())
    {
      auto tx_req = m_request_manager.fly_available_requests(context.m_connection_id);
      send_txs_request(context, std::move(tx_req));
    }

    return true;
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  void t_cryptonote_protocol_handler<t_core>::log_connections()
  {
    std::stringstream ss;
    ss.precision(1);

    double down_sum = 0.0;
    double down_curr_sum = 0.0;
    double up_sum = 0.0;
    double up_curr_sum = 0.0;

    ss << std::setw(30) << std::left << "Remote Host"
      << std::setw(20) << "Peer id"
      << std::setw(20) << "Support Flags"      
      << std::setw(30) << "Recv/Sent (inactive,sec)"
      << std::setw(25) << "State"
      << std::setw(20) << "Lifetime(sec)"
      << std::setw(12) << "Down (kB/s)"
      << std::setw(14) << "Down(now)"
      << std::setw(10) << "Up (kB/s)"
      << std::setw(13) << "Up(now)"
      << ENDL;

    m_p2p->for_each_connection([&](const connection_context& cntxt, nodetool::peerid_type peer_id, uint32_t support_flags)
    {
      bool local_ip = cntxt.m_remote_address.is_local();
      auto connection_time = time(NULL) - cntxt.m_started;
      ss << std::setw(30) << std::left << std::string(cntxt.m_is_income ? " [INC]":"[OUT]") +
        cntxt.m_remote_address.str()
        << std::setw(20) << nodetool::peerid_to_string(peer_id)
        << std::setw(20) << std::hex << support_flags
        << std::setw(30) << std::to_string(cntxt.m_recv_cnt)+ "(" + std::to_string(time(NULL) - cntxt.m_last_recv) + ")" + "/" + std::to_string(cntxt.m_send_cnt) + "(" + std::to_string(time(NULL) - cntxt.m_last_send) + ")"
        << std::setw(25) << get_protocol_state_string(cntxt.m_state)
        << std::setw(20) << std::to_string(time(NULL) - cntxt.m_started)
        << std::setw(12) << std::fixed << (connection_time == 0 ? 0.0 : cntxt.m_recv_cnt / connection_time / 1024)
        << std::setw(14) << std::fixed << cntxt.m_current_speed_down / 1024
        << std::setw(10) << std::fixed << (connection_time == 0 ? 0.0 : cntxt.m_send_cnt / connection_time / 1024)
        << std::setw(13) << std::fixed << cntxt.m_current_speed_up / 1024
        << (local_ip ? "[LAN]" : "")
        << std::left << (cntxt.m_remote_address.is_loopback() ? "[LOCALHOST]" : "") // 127.0.0.1
        << ENDL;

      if (connection_time > 1)
      {
        down_sum += (cntxt.m_recv_cnt / connection_time / 1024);
        up_sum += (cntxt.m_send_cnt / connection_time / 1024);
      }

      down_curr_sum += (cntxt.m_current_speed_down / 1024);
      up_curr_sum += (cntxt.m_current_speed_up / 1024);

      return true;
    });
    ss << ENDL
      << std::setw(125) << " "
      << std::setw(12) << down_sum
      << std::setw(14) << down_curr_sum
      << std::setw(10) << up_sum
      << std::setw(13) << up_curr_sum
      << ENDL;
    LOG_PRINT_L0("Connections: " << ENDL << ss.str());
  }
  //------------------------------------------------------------------------------------------------------------------------
  // Returns a list of connection_info objects describing each open p2p connection
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  std::list<connection_info> t_cryptonote_protocol_handler<t_core>::get_connections()
  {
    std::list<connection_info> connections;

    m_p2p->for_each_connection([&](const connection_context& cntxt, nodetool::peerid_type peer_id, uint32_t support_flags)
    {
      connection_info cnx;
      auto timestamp = time(NULL);

      cnx.incoming = cntxt.m_is_income ? true : false;

      cnx.address = cntxt.m_remote_address.str();
      cnx.host = cntxt.m_remote_address.host_str();
      cnx.ip = "";
      cnx.port = "";
      if (cntxt.m_remote_address.get_type_id() == epee::net_utils::ipv4_network_address::get_type_id())
      {
        cnx.ip = cnx.host;
        cnx.port = std::to_string(cntxt.m_remote_address.as<epee::net_utils::ipv4_network_address>().port());
      }
      else if (cntxt.m_remote_address.get_type_id() == epee::net_utils::ipv6_network_address::get_type_id())
      {
        cnx.ip = cnx.host;
        cnx.port = std::to_string(cntxt.m_remote_address.as<epee::net_utils::ipv6_network_address>().port());
      }
      cnx.rpc_port = cntxt.m_rpc_port;
      cnx.rpc_credits_per_hash = cntxt.m_rpc_credits_per_hash;

      cnx.peer_id = nodetool::peerid_to_string(peer_id);
      
      cnx.support_flags = support_flags;

      cnx.recv_count = cntxt.m_recv_cnt;
      cnx.recv_idle_time = timestamp - std::max(cntxt.m_started, cntxt.m_last_recv);

      cnx.send_count = cntxt.m_send_cnt;
      cnx.send_idle_time = timestamp - std::max(cntxt.m_started, cntxt.m_last_send);

      cnx.state = get_protocol_state_string(cntxt.m_state);

      cnx.live_time = timestamp - cntxt.m_started;

      cnx.localhost = cntxt.m_remote_address.is_loopback();
      cnx.local_ip = cntxt.m_remote_address.is_local();

      auto connection_time = time(NULL) - cntxt.m_started;
      if (connection_time == 0)
      {
        cnx.avg_download = 0;
        cnx.avg_upload = 0;
      }

      else
      {
        cnx.avg_download = cntxt.m_recv_cnt / connection_time / 1024;
        cnx.avg_upload = cntxt.m_send_cnt / connection_time / 1024;
      }

      cnx.current_download = cntxt.m_current_speed_down / 1024;
      cnx.current_upload = cntxt.m_current_speed_up / 1024;

      cnx.connection_id = epee::string_tools::pod_to_hex(cntxt.m_connection_id);
      cnx.ssl = cntxt.m_ssl;

      cnx.height = cntxt.m_remote_blockchain_height;
      cnx.pruning_seed = cntxt.m_pruning_seed;
      cnx.address_type = (uint8_t)cntxt.m_remote_address.get_type_id();

      connections.push_back(cnx);

      return true;
    });

    return connections;
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  bool t_cryptonote_protocol_handler<t_core>::process_payload_sync_data(const CORE_SYNC_DATA& hshd, cryptonote_connection_context& context, bool is_inital)
  {
    if (hshd.current_height >= CRYPTONOTE_MAX_BLOCK_NUMBER)
    {
      MWARNING(context << " peer claims an invalid height of " << hshd.current_height << ", disconnecting");
      return false;
    }

    if(context.m_state == cryptonote_connection_context::state_before_handshake && !is_inital)
      return true;

    if(context.m_state == cryptonote_connection_context::state_synchronizing)
      return true;

    // from v6, if the peer advertises a top block version, reject if it's not what it should be (will only work if no voting)
    if (hshd.current_height > 0)
    {
      const uint8_t version = m_core.get_ideal_hard_fork_version(hshd.current_height - 1);
      if (version >= 6 && version != hshd.top_version)
      {
        if (version < hshd.top_version && version == m_core.get_ideal_hard_fork_version())
          MDEBUG(context << " peer claims higher version than we think (" <<
              (unsigned)hshd.top_version << " for " << (hshd.current_height - 1) << " instead of " << (unsigned)version <<
              ") - we may be forked from the network and a software upgrade may be needed, or that peer is broken or malicious");
        return false;
      }
    }

    // reject weird pruning schemes
    if (hshd.pruning_seed)
    {
      const uint32_t log_stripes = tools::get_pruning_log_stripes(hshd.pruning_seed);
      if (log_stripes != CRYPTONOTE_PRUNING_LOG_STRIPES || tools::get_pruning_stripe(hshd.pruning_seed) > (1u << log_stripes))
      {
        MWARNING(context << " peer claim unexpected pruning seed " << epee::string_tools::to_string_hex(hshd.pruning_seed) << ", disconnecting");
        return false;
      }
    }

    if (hshd.current_height < context.m_remote_blockchain_height)
    {
      MINFO(context << "Claims " << hshd.current_height << ", claimed " << context.m_remote_blockchain_height << " before");
      hit_score(context, 1);
    }
    context.m_remote_blockchain_height = hshd.current_height;
    context.m_pruning_seed = hshd.pruning_seed;

    uint64_t target = m_core.get_target_blockchain_height();
    if (target == 0)
      target = m_core.get_current_blockchain_height();

    int where;
    bool have_top = m_core.have_block(hshd.top_id, &where);
    if (have_top && context.m_remote_address.get_zone() == epee::net_utils::zone::public_)
    {
      if (where == HAVE_BLOCK_INVALID)
      {
        m_p2p->add_host_fail(context.m_remote_address, 1);
        return false;
      }

      // A matching main-chain hash proves the height without loading the block.
      const bool main_height_matches = where == HAVE_BLOCK_MAIN_CHAIN && hshd.current_height != 0 &&
        hshd.current_height <= m_core.get_current_blockchain_height() &&
        m_core.get_block_id_by_height(hshd.current_height - 1) == hshd.top_id;
      if (!main_height_matches)
      {
        block top_block;
        // A known block may disappear between the two lookups.
        if (!m_core.get_block_by_hash(hshd.top_id, top_block))
          have_top = false;
        else if (hshd.current_height != get_block_height(top_block) + 1)
        {
          MDEBUG(context << " sent a height that does not match its known top block");
          m_p2p->add_host_fail(context.m_remote_address, 5);
          return false;
        }
      }
    }
    if (have_top)
    {
      context.set_state_normal();
      if (is_inital)
      {
        uint64_t local_top_height;
        crypto::hash local_top_id;
        m_core.get_blockchain_top(local_top_height, local_top_id);
        const uint64_t local_height = local_top_height + 1;
        if (target == local_height && hshd.current_height == local_height)
        {
          block top_block;
          if (hshd.top_id == local_top_id ||
              (m_core.get_block_by_hash(hshd.top_id, top_block) && get_block_height(top_block) == local_top_height))
            on_connection_synchronized();
        }
      }
      return true;
    }

    // No chain synchronization over hidden networks (tor, i2p, etc.)
    if(context.m_remote_address.get_zone() != epee::net_utils::zone::public_)
    {
      context.set_state_normal();
      return true;
    }

    if (hshd.current_height > target)
    {
    /* As I don't know if accessing hshd from core could be a good practice,
    I prefer pushing target height to the core at the same time it is pushed to the user.
    Nz. */
    int64_t diff = static_cast<int64_t>(hshd.current_height) - static_cast<int64_t>(m_core.get_current_blockchain_height());
    uint64_t abs_diff = std::abs(diff);
    uint64_t max_block_height = std::max(hshd.current_height,m_core.get_current_blockchain_height());
    uint64_t last_block_v1 = m_core.get_nettype() == TESTNET ? 624633 : m_core.get_nettype() == MAINNET ? 1009826 : (uint64_t)-1;
    uint64_t diff_v2 = max_block_height > last_block_v1 ? std::min(abs_diff, max_block_height - last_block_v1) : 0;
    MCLOG(is_inital && abs_diff > 1 ? el::Level::Info : el::Level::Debug, "global", el::Color::Yellow, context <<  "Sync data returned a new top block candidate: " << m_core.get_current_blockchain_height() << " -> " << hshd.current_height
      << " [Your node is " << abs_diff << " blocks (" << tools::get_human_readable_timespan((abs_diff - diff_v2) * DIFFICULTY_TARGET_V1 + diff_v2 * DIFFICULTY_TARGET_V2) << ") "
      << (0 <= diff ? std::string("behind") : std::string("ahead"))
      << "] " << ENDL << "SYNCHRONIZATION started");
      if (hshd.current_height >= m_core.get_current_blockchain_height() + 5) // don't switch to unsafe mode just for a few blocks
      {
        m_core.safesyncmode(false);
      }
      if (m_core.get_target_blockchain_height() == 0) // only when sync starts
      {
        m_sync_timer.resume();
        m_sync_timer.reset();
        m_add_timer.pause();
        m_add_timer.reset();
        m_last_add_end_time = 0;
        m_sync_spans_downloaded = 0;
        m_sync_old_spans_downloaded = 0;
        m_sync_bad_spans_downloaded = 0;
        m_sync_download_chain_size = 0;
        m_sync_download_objects_size = 0;
      }
    m_core.set_target_blockchain_height((hshd.current_height));
    }
    MINFO(context << "Remote blockchain height: " << hshd.current_height << ", id: " << hshd.top_id);

    if (m_no_sync)
    {
      context.set_state_normal();
      return true;
    }

    set_sync_state(context, cryptonote_connection_context::state_synchronizing);
    //let the socket to send response to handshake, but request callback, to let send request data after response
    LOG_PRINT_CCONTEXT_L2("requesting callback");
    ++context.m_callback_request_count;
    m_p2p->request_callback(context);
    MLOG_PEER_STATE("requesting callback");
    context.m_num_requested = 0;
    return true;
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  bool t_cryptonote_protocol_handler<t_core>::get_payload_sync_data(CORE_SYNC_DATA& hshd)
  {
    m_core.get_blockchain_top(hshd.current_height, hshd.top_id);
    hshd.top_version = m_core.get_ideal_hard_fork_version(hshd.current_height);
    difficulty_type wide_cumulative_difficulty = m_core.get_block_cumulative_difficulty(hshd.current_height);
    hshd.cumulative_difficulty = (wide_cumulative_difficulty & 0xffffffffffffffff).convert_to<uint64_t>();
    hshd.cumulative_difficulty_top64 = ((wide_cumulative_difficulty >> 64) & 0xffffffffffffffff).convert_to<uint64_t>();
    hshd.current_height +=1;
    hshd.pruning_seed = m_core.get_blockchain_pruning_seed();
    return true;
  }
  //------------------------------------------------------------------------------------------------------------------------
    template<class t_core>
    bool t_cryptonote_protocol_handler<t_core>::get_payload_sync_data(epee::byte_slice& data)
  {
    CORE_SYNC_DATA hsd = {};
    get_payload_sync_data(hsd);
    epee::serialization::store_t_to_binary(hsd, data);
    return true;
  }
  //------------------------------------------------------------------------------------------------------------------------
    template<class t_core>
    int t_cryptonote_protocol_handler<t_core>::handle_notify_new_block(int command, NOTIFY_NEW_BLOCK::request& arg, cryptonote_connection_context& context)
  {
    // @TODO: Eventually drop support for this endpoint

    MLOGIF_P2P_MESSAGE(crypto::hash hash; cryptonote::block b; bool ret = cryptonote::parse_and_validate_block_from_blob(arg.b.block, b, &hash);, ret, context << "Received NOTIFY_NEW_BLOCK " << hash << " (height " << arg.current_blockchain_height << ", " << arg.b.txs.size() << " txes)");

    // Redirect this request form to fluffy block handling
    NOTIFY_NEW_FLUFFY_BLOCK::request fluffy_arg;
    fluffy_arg.b = std::move(arg.b);
    fluffy_arg.current_blockchain_height = arg.current_blockchain_height;
    return handle_notify_new_fluffy_block(command, fluffy_arg, context);
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  int t_cryptonote_protocol_handler<t_core>::handle_notify_new_fluffy_block(int command, NOTIFY_NEW_FLUFFY_BLOCK::request& arg, cryptonote_connection_context& context)
  {
    // If we are synchronizing the node or setting up this connection, then do nothing
    if(context.m_state != cryptonote_connection_context::state_normal)
      return 1;
    if(!is_synchronized()) // can happen if a peer connection goes to normal but another thread still hasn't finished adding queued blocks
    {
      LOG_DEBUG_CC(context, "Received new block while syncing, ignored");
      return 1;
    }

    // sanity check block blob size
    const uint64_t size_limit = m_core.get_incoming_block_size_limit();
    if (arg.b.block.size() > size_limit)
    {
      LOG_PRINT_L1("WRONG BLOCK BLOB, sanity check failed on size " << arg.b.block.size() << ", rejected");
      drop_connection(context, false, false);
      return LEVIN_ERROR_CONNECTION;
    }

    // Block weight includes the transactions, but not the header's list of transaction hashes.
    uint64_t remaining = size_limit;
    for (const auto& tx : arg.b.txs)
    {
      if (tx.blob.size() > remaining)
      {
        // Another branch may have a higher weight limit. Ignore this announcement without penalizing the peer.
        LOG_DEBUG_CC(context, "Ignoring block announcement with more than " << size_limit << " transaction bytes");
        return 1;
      }
      remaining -= tx.blob.size();
    }

    // Parse and quick hash incoming block, dropping the connection on failure
    block new_block;
    crypto::hash new_block_hash;
    if (!parse_and_validate_block_from_blob(arg.b.block, new_block, &new_block_hash))
    {
      LOG_ERROR_CCONTEXT
      (
        "sent wrong block: failed to parse and validate block: blob_size=" << arg.b.block.size()
        << ", current_blockchain_height=" << arg.current_blockchain_height
        << ", supplied_txs=" << arg.b.txs.size()
        << ", dropping connection"
      );
      MLOG_P2P_MESSAGE_DETAILS(context << "Malformed fluffy block blob: "
        << epee::string_tools::buff_to_hex_nodelimer(arg.b.block));

      drop_connection(context, false, false);
      return LEVIN_ERROR_CONNECTION;
    }

    // Log block info
    const uint64_t new_block_height = get_block_height(new_block);
    const uint64_t peer_height = arg.current_blockchain_height;
    MLOG_P2P_MESSAGE(context << "Received NOTIFY_NEW_FLUFFY_BLOCK " << new_block_hash << " (height "
      << new_block_height << ", " << arg.b.txs.size() << " txes, peer's height: " << peer_height << ")");

    // Pause mining while verifying an unknown block to avoid wasted mining cycles.
    const bool pause_mining = !m_core.have_block(new_block_hash);
    if (pause_mining)
      m_core.pause_mine();
    const epee::scope_guard resume_mine_on_leave([this, pause_mining](){ if (pause_mining) m_core.resume_mine(); });

    // This set allows us to quickly sanity check that the block binds all txs contained in this
    // fluffy payload, which means that no extra stowaway txs can be harbored. In the case of a
    // deterministic block verification failure, the peer will be punished accordingly. For other
    // cases, *once* valid PoW will be required to perform expensive consensus checks for the txs
    // inside the block.
    std::unordered_map<crypto::hash, uint64_t> blk_txids_set;
    for (size_t tx_idx = 0; tx_idx < new_block.tx_hashes.size(); ++tx_idx)
      blk_txids_set.emplace(new_block.tx_hashes[tx_idx], tx_idx);

    // Check for duplicate txids in parsed block blob
    if (blk_txids_set.size() != new_block.tx_hashes.size())
    {
      MERROR("sent bad block entry: there are duplicate tx hashes in parsed block: block_hash="
        << new_block_hash << ", blob_size=" << arg.b.block.size()
        << ", tx_hashes=" << new_block.tx_hashes.size() << ", unique_tx_hashes=" << blk_txids_set.size());
      MLOG_P2P_MESSAGE_DETAILS(context << "Fluffy block blob with duplicate transaction hashes: "
        << epee::string_tools::buff_to_hex_nodelimer(arg.b.block));
      drop_connection(context, false, false);
      return LEVIN_ERROR_CONNECTION;
    }

    // Keeping a map of the full transactions provided in this payload allows us to pass them
    // directly to core::handle_single_incoming_block() -> Blockchain::add_block(), which means we
    // can skip the mempool for faster block propagation. Later in the function, we will erase all
    // transactions from the relayed block.
    pool_supplement extra_block_txs;
    if (!make_pool_supplement_from_block_entry(arg.b.txs, blk_txids_set, /*allow_pruned=*/false, extra_block_txs))
    {
      LOG_ERROR_CCONTEXT
      (
        "Failed to parse one or more transactions in fluffy block with ID " << new_block_hash <<
        ", dropping connection"
      );

      drop_connection(context, false, false);
      return LEVIN_ERROR_CONNECTION;
    }

    // try adding block to the blockchain
    block_verification_context bvc = {}; 
    const bool handle_block_res = m_core.handle_single_incoming_block(arg.b.block,
      &new_block,
      bvc,
      extra_block_txs);

    // handle result of attempted block add
    if (!handle_block_res || bvc.m_verifivation_failed)
    {
      if (bvc.m_missing_txs)
      {
        // Block verification failed b/c of missing transactions, so request fluffy block again with
        // missing transactions (including the ones newly discovered in this fluffy block). Note that
        // PoW checking happens before missing transactions checks, so if bvc.m_missing_txs is true,
        // then that means that we passed PoW checking, so a peer can't get us to re-request fluffy
        // blocks for free.

        // Instead of requesting missing transactions by hash like BTC,
        // we do it by index (thanks to a suggestion from moneromooo) because
        // we're way cooler .. and also because they're smaller than hashes.
        std::vector<uint64_t> need_tx_indices;
        need_tx_indices.reserve(new_block.tx_hashes.size());

        // Collect need_tx_indices by polling blockchain storage and mempool storage
        for (size_t tx_idx = 0; tx_idx < new_block.tx_hashes.size(); ++tx_idx)
        {
          const crypto::hash &tx_hash = new_block.tx_hashes[tx_idx];

          std::vector<cryptonote::blobdata> tx_blobs;
          std::vector<crypto::hash> missed_txs;

          bool need_tx = !m_core.pool_has_tx(tx_hash);
          need_tx = need_tx && (!m_core.get_transactions({tx_hash}, tx_blobs, missed_txs, /*pruned=*/true)
            || !missed_txs.empty());

          if (need_tx)
            need_tx_indices.push_back(tx_idx);
        }

        // Make request form
        MDEBUG("We are missing " << need_tx_indices.size() << " txes for this fluffy block");
        for (auto txidx: need_tx_indices)
          MDEBUG("  tx " << new_block.tx_hashes[txidx]);
        NOTIFY_REQUEST_FLUFFY_MISSING_TX::request missing_tx_req;
        missing_tx_req.block_hash = new_block_hash;
        missing_tx_req.current_blockchain_height = new_block_height + 1;
        missing_tx_req.missing_tx_indices = std::move(need_tx_indices);

        // Post NOTIFY_REQUEST_FLUFFY_MISSING_TX request to peer
        MLOG_P2P_MESSAGE("-->>NOTIFY_REQUEST_FLUFFY_MISSING_TX: missing_tx_indices.size()=" << missing_tx_req.missing_tx_indices.size() );
        post_notify<NOTIFY_REQUEST_FLUFFY_MISSING_TX>(missing_tx_req, context);
      }
      else // failure for some other reason besides missing txs...
      {
        // drop connection and punish peer
        LOG_PRINT_CCONTEXT_L0("Block verification failed, dropping connection");
        drop_connection_with_score(context, bvc.m_bad_pow ? P2P_IP_FAILS_BEFORE_BLOCK : 1, false);
        return LEVIN_ERROR_CONNECTION;
      }
    }
    else if( bvc.m_added_to_main_chain )
    {
      arg.current_blockchain_height = new_block_height + 1;
      // Relay an empty block
      arg.b.txs.clear();
      relay_block(arg, context);
      bool req_removed = false;
      for (const auto &tx_hash : new_block.tx_hashes)
        req_removed = m_request_manager.remove_request(tx_hash) || req_removed;
      if (req_removed)
        this->fly_available_requests_in_queue();
    }
    else if( bvc.m_marked_as_orphaned )
    {
      set_sync_state(context, cryptonote_connection_context::state_synchronizing);
      send_initial_chain_request(context);
    }

    if (bvc.m_added_to_main_chain || bvc.m_already_exists)
    {
      // Update peer's sync height using this block we just validated
      // Note: peer_height is not guaranteed to be the height of the block we just validated + 1.
      // See https://github.com/monero-project/monero/pull/11048#discussion_r3720736824
      if (peer_height == (new_block_height + 1))
        context.m_remote_blockchain_height = peer_height;
    }

    // load json & DNS checkpoints every 10min/hour respectively,
    // and verify them with respect to what blocks we already have
    CHECK_AND_ASSERT_MES(m_core.update_checkpoints(), 1, "One or more checkpoints loaded from json or dns conflicted with existing checkpoints.");

    return 1;
  }  
  //------------------------------------------------------------------------------------------------------------------------  
  template<class t_core>
  int t_cryptonote_protocol_handler<t_core>::handle_request_fluffy_missing_tx(int command, NOTIFY_REQUEST_FLUFFY_MISSING_TX::request& arg, cryptonote_connection_context& context)
  {
    MLOG_P2P_MESSAGE("Received NOTIFY_REQUEST_FLUFFY_MISSING_TX (" << arg.missing_tx_indices.size() << " txes), block hash " << arg.block_hash);
    if (context.m_state == cryptonote_connection_context::state_before_handshake)
    {
      LOG_ERROR_CCONTEXT("Requested fluffy tx before handshake, dropping connection");
      drop_connection(context, false, false);
      return LEVIN_ERROR_CONNECTION;
    }
    
    std::vector<std::pair<cryptonote::blobdata, block>> local_blocks;
    std::vector<cryptonote::blobdata> local_txs;

    block b;
    if (!m_core.get_block_by_hash(arg.block_hash, b))
    {
      LOG_ERROR_CCONTEXT("failed to find block: " << arg.block_hash << ", dropping connection");
      drop_connection(context, false, false);
      return LEVIN_ERROR_CONNECTION;
    }

    std::vector<crypto::hash> txids;
    txids.reserve(b.tx_hashes.size());
    NOTIFY_NEW_FLUFFY_BLOCK::request fluffy_response;
    fluffy_response.b.block = t_serializable_object_to_blob(b);
    fluffy_response.current_blockchain_height = arg.current_blockchain_height;
    std::vector<bool> seen(b.tx_hashes.size(), false);
    for(auto& tx_idx: arg.missing_tx_indices)
    {
      if(tx_idx < b.tx_hashes.size())
      {
        MDEBUG("  tx " << b.tx_hashes[tx_idx]);
        if (seen[tx_idx])
        {
          LOG_ERROR_CCONTEXT
          (
            "Failed to handle request NOTIFY_REQUEST_FLUFFY_MISSING_TX"
            << ", request is asking for duplicate tx "
            << ", tx index = " << tx_idx << ", block tx count " << b.tx_hashes.size()
            << ", block_height = " << arg.current_blockchain_height
            << ", dropping connection"
          );
          drop_connection(context, true, false);
          return LEVIN_ERROR_CONNECTION;
        }
        txids.push_back(b.tx_hashes[tx_idx]);
        seen[tx_idx] = true;
      }
      else
      {
        LOG_ERROR_CCONTEXT
        (
          "Failed to handle request NOTIFY_REQUEST_FLUFFY_MISSING_TX"
          << ", request is asking for a tx whose index is out of bounds "
          << ", tx index = " << tx_idx << ", block tx count " << b.tx_hashes.size()
          << ", block_height = " << arg.current_blockchain_height
          << ", dropping connection"
        );
        
        drop_connection(context, false, false);
        return LEVIN_ERROR_CONNECTION;
      }
    }    

    std::vector<cryptonote::transaction> txs;
    std::vector<crypto::hash> missed;
    if (!m_core.get_transactions(txids, txs, missed))
    {
      LOG_ERROR_CCONTEXT("Failed to handle request NOTIFY_REQUEST_FLUFFY_MISSING_TX, "
        << "failed to get requested transactions");
      drop_connection(context, false, false);
      return LEVIN_ERROR_CONNECTION;
    }
    if (!missed.empty() || txs.size() != txids.size())
    {
      LOG_ERROR_CCONTEXT("Failed to handle request NOTIFY_REQUEST_FLUFFY_MISSING_TX, "
        << missed.size() << " requested transactions not found" << ", dropping connection");
      drop_connection(context, false, false);
      return LEVIN_ERROR_CONNECTION;
    }

    for(auto& tx: txs)
    {
      fluffy_response.b.txs.push_back({t_serializable_object_to_blob(tx), crypto::null_hash});
    }

    MLOG_P2P_MESSAGE
    (
        "-->>NOTIFY_RESPONSE_FLUFFY_MISSING_TX: " 
        << ", txs.size()=" << fluffy_response.b.txs.size()
        << ", rsp.current_blockchain_height=" << fluffy_response.current_blockchain_height
    );
           
    post_notify<NOTIFY_NEW_FLUFFY_BLOCK>(fluffy_response, context);    
    return 1;        
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  int t_cryptonote_protocol_handler<t_core>::handle_notify_get_txpool_complement(int command, NOTIFY_GET_TXPOOL_COMPLEMENT::request& arg, cryptonote_connection_context& context)
  {
    MLOG_P2P_MESSAGE("Received NOTIFY_GET_TXPOOL_COMPLEMENT (" << arg.hashes.size() << " txes)");
    if(context.m_state != cryptonote_connection_context::state_normal)
      return 1;

    bool tx_relay_v2 = false;
    if (!m_p2p->for_connection(context.m_connection_id,
      [&tx_relay_v2](cryptonote_connection_context&, nodetool::peerid_type, uint32_t support_flags) {
        tx_relay_v2 = (support_flags & P2P_SUPPORT_FLAG_TX_RELAY_V2) != 0;
        return true;
      }) || !tx_relay_v2)
      return 1;

    NOTIFY_TX_POOL_HASH::request inv_txes_req;
    if (!m_core.get_txpool_complement(std::move(arg.hashes), inv_txes_req.t))
    {
      LOG_ERROR_CCONTEXT("failed to get txpool complement");
      return 1;
    }

    shrink_to_fit_hashes_container(inv_txes_req.t, NOTIFY_TX_POOL_HASH::ID);

    MLOG_P2P_MESSAGE("-->>NOTIFY_TX_POOL_HASH:" << " txs.size()=" << inv_txes_req.t.size());
    post_notify<NOTIFY_TX_POOL_HASH>(inv_txes_req, context);
    return 1;
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  int t_cryptonote_protocol_handler<t_core>::handle_notify_tx_pool_hash(int command, NOTIFY_TX_POOL_HASH::request& arg, cryptonote_connection_context& context)
  {
    MLOG_P2P_MESSAGE("Received NOTIFY_TX_POOL_HASH (" << arg.t.size() << " txes)");

    if (context.m_state == cryptonote_connection_context::state_before_handshake || !is_synchronized())
    {
      LOG_DEBUG_CC(context, "Received new tx hash while syncing, ignored");
      return 1;
    }

    // If the peer's chain is too far ahead of us, then we ignore its reported pool txs.
    // We don't need pool txs until we're synced. Uses a 2 block window in case we're in the process of adding blocks,
    // and we should be able to capture the pool txs once synced.
    if (context.m_remote_blockchain_height > (m_core.get_current_blockchain_height() + 2))
    {
      LOG_DEBUG_CC(context, "Received new tx hash from peer that is too far ahead of us, ignored");
      return 1;
    }

    // Create a list to hold transaction hashes missing in our local tx pool.
    std::vector<crypto::hash> missing_tx_hashes;
    missing_tx_hashes.reserve(arg.t.size());

    // Iterate over each advertised transaction hash and check our pool and our requested tracker.
    bool req_removed = false;
    for (const auto &tx_hash : arg.t)
    {
      // Do not reveal privately held transactions by declining to request them.
      // Warning: the db read can potentially be expensive if someone is sending us many txs already in the db.
      // We can mitigate by keeping tack of how many chain txs someone sends us, and dropping after exceeding a threshold.
      if (m_core.pool_has_tx(tx_hash, relay_category::broadcasted) || m_core.get_blockchain_storage().have_tx(tx_hash))
      {
        // Remove it if it's in the request queue already since we already have it
        req_removed = m_request_manager.remove_request(tx_hash) || req_removed;
        continue;
      }
      missing_tx_hashes.push_back(tx_hash);
    }

    // Queue missing hashes and request them when the connection is ready.
    auto txs_req = m_request_manager.enqueue_requests(missing_tx_hashes, context.m_connection_id,
        context.m_state == cryptonote_connection_context::state_normal);
    this->send_txs_request(context, std::move(txs_req));
    if (req_removed)
      this->fly_available_requests_in_queue();

    return 1;
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  int t_cryptonote_protocol_handler<t_core>::handle_request_tx_pool_txs(int command, NOTIFY_REQUEST_TX_POOL_TXS::request& arg, cryptonote_connection_context& context)
  {
    MLOG_P2P_MESSAGE("Received NOTIFY_REQUEST_TX_POOL_TXS (" << arg.t.size() << " txes)");

    if (context.m_state == cryptonote_connection_context::state_before_handshake)
      return 1;

    std::vector<blobdata> txs;

    if (arg.t.size() > max_n_txs_per_packet())
    {
      LOG_ERROR_CCONTEXT("Too many txs, cannot accept request to send " << arg.t.size() << " txs to " << context.m_connection_id);
      return 1;
    }

    std::unordered_set<crypto::hash> seen;
    for (const auto &tx_hash : arg.t)
    {
      if (!seen.insert(tx_hash).second)
        continue;

      // Attempt to get the transaction blob from the mempool;
      cryptonote::blobdata tx_blob;
      if (m_core.get_pool_transaction(tx_hash, tx_blob, cryptonote::relay_category::broadcasted))
      {
        txs.push_back(std::move(tx_blob));
      }
      else
      {
        // If tx is not in the pool, then ignore it (do not penalize peer)
        MLOG_P2P_MESSAGE("Requested tx " << tx_hash << " not found in pool");
      }
    }

    MLOG_P2P_MESSAGE("Sending " << txs.size() << " back to peer (nonce=" << arg.n << ")");

    // Send response including the nonce that was requested, even if no txs included in resp
    NOTIFY_NEW_TRANSACTIONS::request request = {};
    request.txs = std::move(txs);
    request.dandelionpp_fluff = true;
    request.nonce = arg.n;
    pad_tx_request(request);
    post_notify<NOTIFY_NEW_TRANSACTIONS>(request, context);

    return 1;
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  int t_cryptonote_protocol_handler<t_core>::handle_notify_new_transactions(int command, NOTIFY_NEW_TRANSACTIONS::request& arg, cryptonote_connection_context& context)
  {
    MLOG_P2P_MESSAGE("Received NOTIFY_NEW_TRANSACTIONS (" << arg.txs.size() << " txes)");

    if(context.m_state != cryptonote_connection_context::state_normal)
      return 1;

    const epee::net_utils::zone zone = context.m_remote_address.get_zone();
    if ((zone == epee::net_utils::zone::tor || zone == epee::net_utils::zone::i2p) && !context.m_is_income)
    {
      // Anonymity peers send transactions only on their outbound connections.
      LOG_DEBUG_CC(context, "Received tx on outbound anonymity connection, ignored");
      return 1;
    }

    // while syncing, core will lock for a long time, so we ignore
    // those txes as they aren't really needed anyway, and avoid a
    // long block before replying
    if(!is_synchronized())
    {
      LOG_DEBUG_CC(context, "Received new tx while syncing, ignored");
      return 1;
    }

    const bool processing = m_request_manager.start_processing_txs(context.m_connection_id, arg.nonce, arg.txs.size());
    bool req_removed = false;
    epee::unique_scope_guard finish_processing = [&] {
      if (processing && m_request_manager.finish_processing_txs(context.m_connection_id, arg.nonce))
        req_removed = true;
      if (req_removed && !m_stopping)
        this->fly_available_requests_in_queue();
    };

    {
      std::unordered_set<crypto::hash> seen;
      seen.reserve(arg.txs.size());
      for (const auto& tx_blob : arg.txs)
      {
        crypto::hash digest{};
        if (!tx_blob.empty())
          tools::sha256sum(reinterpret_cast<const uint8_t*>(tx_blob.data()), tx_blob.size(), digest);
        if (!seen.insert(digest).second)
        {
          LOG_PRINT_CCONTEXT_L1("Duplicate transaction in notification, dropping connection");
          drop_connection(context, false, false);
          return LEVIN_ERROR_CONNECTION;
        }
      }
    }

    /* Always forward txes received over i2p/tor after a randomized delay,
       then use public Dandelion++ relay. Ignore the sender's fluff flag on
       these connections so it cannot bypass the forwarding delay or stem
       processing, including when a locally submitted tx returns over i2p/tor. */

    const auto tx_relay = zone != epee::net_utils::zone::public_
      ? relay_method::forward
      : (arg.dandelionpp_fluff ? relay_method::fluff : relay_method::stem);

    std::vector<blobdata> stem_txs{};
    std::vector<blobdata> fluff_txs{};
    std::vector<crypto::hash> stem_hashes{};
    std::vector<crypto::hash> fluff_hashes{};
    if (tx_relay == relay_method::fluff)
      fluff_txs.reserve(arg.txs.size());
    else if (tx_relay == relay_method::stem)
      stem_txs.reserve(arg.txs.size());

    bool valid = true;
    // Bound decoded memory by validating each transaction before parsing the next.
    for (auto& tx_blob : arg.txs)
    {
      cryptonote::transaction tx;
      crypto::hash tx_hash;
      if (!cryptonote::parse_and_validate_tx_from_blob(tx_blob, tx, tx_hash, true))
      {
        LOG_PRINT_CCONTEXT_L1("Failed to parse incoming tx, dropping connection");
        drop_connection(context, false, false);
        valid = false;
        break;
      }
      MLOG_P2P_MESSAGE("Including tx " << tx_hash);

      tx_verification_context tvc{};
      const bool accepted = m_core.handle_incoming_tx(tx_blob, tx, tx_hash, tvc, tx_relay, true);
      if (!accepted && !tvc.m_no_drop_offense)
      {
        LOG_PRINT_CCONTEXT_L1("Tx verification failed, dropping connection");
        drop_connection(context, false, false);
        valid = false;
        break;
      }

      // A private delivery must not cancel requests from peers that announced the hash publicly.
      if (accepted && (tx_relay == relay_method::fluff || tvc.m_relay == relay_method::fluff)
          && m_request_manager.remove_request(tx_hash))
        req_removed = true;

      switch (tvc.m_relay)
      {
        case relay_method::local:
        case relay_method::stem:
          stem_txs.push_back(std::move(tx_blob));
          stem_hashes.push_back(std::move(tx_hash));
          break;
        case relay_method::block:
        case relay_method::fluff:
          fluff_txs.push_back(std::move(tx_blob));
          fluff_hashes.push_back(std::move(tx_hash));
          break;
        default:
        case relay_method::forward: // not supposed to happen here
        case relay_method::none:
          break;
      }
    }

    finish_processing.reset();

    if (!stem_txs.empty())
    {
      //TODO: add announce usage here
      arg.dandelionpp_fluff = false;
      arg.txs = std::move(stem_txs);
      relay_transactions(arg, std::move(stem_hashes), context.m_connection_id, zone, relay_method::stem);
    }
    if (!fluff_txs.empty())
    {
      //TODO: add announce usage here
      arg.dandelionpp_fluff = true;
      arg.txs = std::move(fluff_txs);
      relay_transactions(arg, std::move(fluff_hashes), context.m_connection_id, zone, relay_method::fluff);
    }

    if (!valid)
      return LEVIN_ERROR_CONNECTION;

    return 1;
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  int t_cryptonote_protocol_handler<t_core>::handle_request_get_objects(int command, NOTIFY_REQUEST_GET_OBJECTS::request& arg, cryptonote_connection_context& context)
  {
    if (context.m_state == cryptonote_connection_context::state_before_handshake)
    {
      LOG_ERROR_CCONTEXT("Requested objects before handshake, dropping connection");
      drop_connection(context, false, false);
      return LEVIN_ERROR_CONNECTION;
    }
    MLOG_P2P_MESSAGE("Received NOTIFY_REQUEST_GET_OBJECTS (" << arg.blocks.size() << " blocks)");
    if (arg.blocks.size() > CURRENCY_PROTOCOL_MAX_OBJECT_REQUEST_COUNT)
      {
        LOG_ERROR_CCONTEXT(
            "Requested objects count is too big ("
            << arg.blocks.size() << ") expected not more then "
            << CURRENCY_PROTOCOL_MAX_OBJECT_REQUEST_COUNT);
        drop_connection(context, false, false);
        return LEVIN_ERROR_CONNECTION;
      }

    NOTIFY_RESPONSE_GET_OBJECTS::request rsp;
    if(!m_core.handle_get_objects(arg, rsp, context))
    {
      LOG_ERROR_CCONTEXT("failed to handle request NOTIFY_REQUEST_GET_OBJECTS, dropping connection");
      drop_connection(context, false, false);
      return LEVIN_ERROR_CONNECTION;
    }
    MLOG_P2P_MESSAGE("-->>NOTIFY_RESPONSE_GET_OBJECTS: blocks.size()="
                     << rsp.blocks.size() << ", rsp.m_current_blockchain_height=" << rsp.current_blockchain_height
                     << ", missed_ids.size()=" << rsp.missed_ids.size());
    post_notify<NOTIFY_RESPONSE_GET_OBJECTS>(rsp, context);
    //handler_response_blocks_now(sizeof(rsp)); // XXX
    //handler_response_blocks_now(200);
    return 1;
  }
  //------------------------------------------------------------------------------------------------------------------------


  template<class t_core>
  double t_cryptonote_protocol_handler<t_core>::get_avg_block_size()
  {
    CRITICAL_REGION_LOCAL(m_buffer_mutex);
    if (m_avg_buffer.empty()) {
      MWARNING("m_avg_buffer.size() == 0");
      return 500;
    }
    double avg = 0;
    for (const auto &element : m_avg_buffer) avg += element;
    return avg / m_avg_buffer.size();
  }

  template<class t_core>
  int t_cryptonote_protocol_handler<t_core>::handle_response_get_objects(int command, NOTIFY_RESPONSE_GET_OBJECTS::request& arg, cryptonote_connection_context& context)
  {
    MLOG_P2P_MESSAGE("Received NOTIFY_RESPONSE_GET_OBJECTS (" << arg.blocks.size() << " blocks)");
    MLOG_PEER_STATE("received objects");

    boost::posix_time::ptime request_time = context.m_last_request_time;
    context.m_last_request_time = boost::date_time::not_a_date_time;

    if (context.m_expect_response != NOTIFY_RESPONSE_GET_OBJECTS::ID)
    {
      LOG_ERROR_CCONTEXT("Got NOTIFY_RESPONSE_GET_OBJECTS out of the blue, dropping connection");
      drop_connection(context, true, false);
      return LEVIN_ERROR_CONNECTION;
    }
    context.m_expect_response = 0;

    // calculate size of request
    size_t size = 0;
    size_t blocks_size = 0;
    uint64_t blocks_sync_size = 0;
    for (const auto &element : arg.blocks) {
      uint64_t block_size = element.block.size();
      for (const auto &tx : element.txs)
        block_size += tx.blob.size();
      blocks_size += block_size;
      if (element.pruned)
        block_size = std::max(block_size, element.block_weight);
      blocks_sync_size += std::min(block_size, std::numeric_limits<uint64_t>::max() - blocks_sync_size);
    }
    size += blocks_size;

    for (const auto &element : arg.missed_ids)
      size += sizeof(element.data);

    size += sizeof(arg.current_blockchain_height);
    {
      CRITICAL_REGION_LOCAL(m_buffer_mutex);
      m_avg_buffer.push_back(size);
    }
    ++m_sync_spans_downloaded;
    m_sync_download_objects_size += size;
    MDEBUG(context << " downloaded " << size << " bytes worth of blocks");

    if(arg.blocks.empty())
    {
      LOG_ERROR_CCONTEXT("sent wrong NOTIFY_RESPONSE_GET_OBJECTS: no blocks");
      drop_connection(context, true, false);
      ++m_sync_bad_spans_downloaded;
      return LEVIN_ERROR_CONNECTION;
    }
    if (arg.current_blockchain_height >= CRYPTONOTE_MAX_BLOCK_NUMBER)
    {
      LOG_ERROR_CCONTEXT("sent wrong NOTIFY_HAVE_OBJECTS: invalid current_blockchain_height=" << arg.current_blockchain_height);
      drop_connection(context, false, false);
      ++m_sync_bad_spans_downloaded;
      return LEVIN_ERROR_CONNECTION;
    }
    if(context.m_last_response_height > arg.current_blockchain_height)
    {
      LOG_ERROR_CCONTEXT("sent wrong NOTIFY_RESPONSE_GET_OBJECTS: arg.m_current_blockchain_height=" << arg.current_blockchain_height
        << " < m_last_response_height=" << context.m_last_response_height << ", dropping connection");
      drop_connection(context, false, false);
      ++m_sync_bad_spans_downloaded;
      return LEVIN_ERROR_CONNECTION;
    }

    if (arg.current_blockchain_height < context.m_remote_blockchain_height)
    {
      MINFO(context << "Claims " << arg.current_blockchain_height << ", claimed " << context.m_remote_blockchain_height << " before");
      hit_score(context, 1);
      if (context.m_score <= DROP_PEERS_ON_SCORE)
        return LEVIN_ERROR_CONNECTION;
    }
    context.m_remote_blockchain_height = arg.current_blockchain_height;
    if (context.m_remote_blockchain_height > m_core.get_target_blockchain_height())
      m_core.set_target_blockchain_height(context.m_remote_blockchain_height);

    std::vector<crypto::hash> block_hashes;
    block_hashes.reserve(arg.blocks.size());
    const boost::posix_time::ptime now = boost::posix_time::microsec_clock::universal_time();
    uint64_t start_height = std::numeric_limits<uint64_t>::max();
    crypto::hash span_parent{};
    crypto::hash previous{};
    cryptonote::block b;
    for(std::size_t i = 0; i < arg.blocks.size(); ++i)
    {
      if (m_stopping)
      {
        return 1;
      }

      crypto::hash block_hash;
      if(!parse_and_validate_block_from_blob(arg.blocks[i].block, b, block_hash))
      {
        LOG_ERROR_CCONTEXT("sent wrong block: failed to parse and validate block: blob_size="
          << arg.blocks[i].block.size() << ", response_index=" << i
          << ", expected_height=" << context.m_expect_height
          << ", peer_tip=" << arg.current_blockchain_height << ", dropping connection");
        MLOG_P2P_MESSAGE_DETAILS(context << "Malformed sync response block blob: "
          << epee::string_tools::buff_to_hex_nodelimer(arg.blocks[i].block));
        drop_connection(context, false, false);
        ++m_sync_bad_spans_downloaded;
        return LEVIN_ERROR_CONNECTION;
      }
      if (b.miner_tx.vin.size() != 1 || b.miner_tx.vin.front().type() != typeid(txin_gen))
      {
        LOG_ERROR_CCONTEXT("sent wrong block: miner tx does not have exactly one txin_gen input: block_hash="
          << block_hash << ", blob_size=" << arg.blocks[i].block.size()
          << ", tx_hashes=" << b.tx_hashes.size() << ", tx_blobs=" << arg.blocks[i].txs.size()
          << ", response_index=" << i << ", dropping connection");
        MLOG_P2P_MESSAGE_DETAILS(context << "Sync response block blob with invalid miner tx: "
          << epee::string_tools::buff_to_hex_nodelimer(arg.blocks[i].block));
        drop_connection(context, false, false);
        ++m_sync_bad_spans_downloaded;
        return LEVIN_ERROR_CONNECTION;
      }

      const auto this_height = boost::get<txin_gen>(b.miner_tx.vin[0]).height;
      if (context.get_expected_hash(this_height) != block_hash)
      {
        LOG_ERROR_CCONTEXT("Sent invalid chain");
        drop_connection(context, false, false);
        ++m_sync_bad_spans_downloaded;
        return LEVIN_ERROR_CONNECTION;
      }

      // if first block
      if (start_height == std::numeric_limits<uint64_t>::max())
      {
        start_height = this_height;
        if (start_height > context.m_expect_height)
        {
          LOG_ERROR_CCONTEXT("sent block ahead of expected height, dropping connection");
          drop_connection(context, false, false);
          ++m_sync_bad_spans_downloaded;
          return LEVIN_ERROR_CONNECTION;
        }

        if (this_height == 0 || context.get_expected_hash(this_height - 1) != b.prev_id)
        {
          LOG_ERROR_CCONTEXT("Sent invalid chain");
          drop_connection(context, false, false);
          ++m_sync_bad_spans_downloaded;
          return LEVIN_ERROR_CONNECTION;
        }
        span_parent = b.prev_id;
      }
      else if (b.prev_id != previous)
      {
        LOG_ERROR_CCONTEXT("Sent invalid chain");
        drop_connection(context, false, false);
        ++m_sync_bad_spans_downloaded;
        return LEVIN_ERROR_CONNECTION;
      }
      previous = block_hash;

      if (start_height + i != this_height)
      {
        LOG_ERROR_CCONTEXT("Sent invalid chain");
        drop_connection(context, false, false);
        ++m_sync_bad_spans_downloaded;
        return LEVIN_ERROR_CONNECTION;
      }

      auto req_it = context.m_requested_objects.find(block_hash);
      if(req_it == context.m_requested_objects.end())
      {
        LOG_ERROR_CCONTEXT("sent wrong NOTIFY_RESPONSE_GET_OBJECTS: block with id=" << epee::string_tools::pod_to_hex(get_blob_hash(arg.blocks[i].block))
          << " wasn't requested, dropping connection");
        drop_connection(context, false, false);
        ++m_sync_bad_spans_downloaded;
        return LEVIN_ERROR_CONNECTION;
      }
      if(b.tx_hashes.size() != arg.blocks[i].txs.size())
      {
        LOG_ERROR_CCONTEXT("sent wrong NOTIFY_RESPONSE_GET_OBJECTS: block with id=" << epee::string_tools::pod_to_hex(get_blob_hash(arg.blocks[i].block))
          << ", tx_hashes.size()=" << b.tx_hashes.size() << " mismatch with block_complete_entry.m_txs.size()=" << arg.blocks[i].txs.size() << ", dropping connection");
        drop_connection(context, false, false);
        ++m_sync_bad_spans_downloaded;
        return LEVIN_ERROR_CONNECTION;
      }

      context.m_requested_objects.erase(req_it);
      block_hashes.push_back(block_hash);
    }

    if(!context.m_requested_objects.empty())
    {
      MERROR(context << "returned not all requested objects (context.m_requested_objects.size()="
        << context.m_requested_objects.size() << "), dropping connection");
      drop_connection(context, false, false);
      ++m_sync_bad_spans_downloaded;
      return LEVIN_ERROR_CONNECTION;
    }

    const bool pruned_ok = should_ask_for_pruned_data(start_height, arg.blocks.size());
    if (!pruned_ok)
    {
      // if we don't want pruned data, check we did not get any
      for (block_complete_entry& block_entry: arg.blocks)
      {
        if (block_entry.pruned)
        {
          MERROR(context << "returned a pruned block, dropping connection");
          drop_connection(context, false, false);
          ++m_sync_bad_spans_downloaded;
          return LEVIN_ERROR_CONNECTION;
        }
        if (block_entry.block_weight)
        {
          MERROR(context << "returned a block weight for a non pruned block, dropping connection");
          drop_connection(context, false, false);
          ++m_sync_bad_spans_downloaded;
          return LEVIN_ERROR_CONNECTION;
        }
        for (const tx_blob_entry &tx_entry: block_entry.txs)
        {
          if (tx_entry.prunable_hash != crypto::null_hash)
          {
            MERROR(context << "returned at least one pruned object which we did not expect, dropping connection");
            drop_connection(context, false, false);
            ++m_sync_bad_spans_downloaded;
            return LEVIN_ERROR_CONNECTION;
          }
        }
      }
    }
    else if (!m_core.check_block_weights(start_height, arg.blocks))
    {
      // Weights used for adaptive sync sizing must match the prevalidated chain data.
      MERROR(context << "returned an incorrect weight for a pruned block in span starting at height " << start_height << ", dropping connection");
      drop_connection(context, false, false);
      ++m_sync_bad_spans_downloaded;
      return LEVIN_ERROR_CONNECTION;
    }

    {
      MLOG_YELLOW(el::Level::Debug, context << " Got NEW BLOCKS inside of " << __FUNCTION__ << ": size: " << arg.blocks.size()
          << ", blocks: " << start_height << " - " << (start_height + arg.blocks.size() - 1) <<
          " (pruning seed " << epee::string_tools::to_string_hex(context.m_pruning_seed) << ")");

      // add that new span to the block queue
      const boost::posix_time::time_duration dt = now - request_time;
      const float rate = size * 1e6 / (dt.total_microseconds() + 1);
      MDEBUG(context << " adding span: " << arg.blocks.size() << " at height " << start_height << ", " << dt.total_microseconds()/1e6 << " seconds, " << (rate/1024) << " kB/s, size now " << (m_block_queue.get_usage().bytes + blocks_size) / 1048576.f << " MB");
      m_block_queue.add_blocks(start_height, std::move(arg.blocks), std::move(block_hashes), context.m_connection_id, context.m_remote_address, rate, blocks_size, blocks_sync_size, span_parent);

      context.m_last_known_hash = previous;
    }

    try_add_next_blocks(context);
    return 1;
  }

  // Get an estimate for the remaining sync time from given current to target blockchain height, in seconds
  template<class t_core>
  uint64_t t_cryptonote_protocol_handler<t_core>::get_estimated_remaining_sync_seconds(uint64_t current_blockchain_height, uint64_t target_blockchain_height)
  {
    // The average sync speed varies so much, even averaged over quite long time periods like 10 minutes,
    // that using some sliding window would be difficult to implement without often leading to bad estimates.
    // The simplest strategy - always average sync speed over the maximum available interval i.e. since sync
    // started at all (from "m_sync_start_time" and "m_sync_start_height") - gives already useful results
    // and seems to be quite robust. Some quite special cases like "Internet connection suddenly becoming
    // much faster after syncing already a long time, and staying fast" are not well supported however.

    if (target_blockchain_height <= current_blockchain_height)
    {
      // Syncing stuck, or other special circumstance: Avoid errors, simply give back 0
      return 0;
    }

    const boost::posix_time::ptime now = boost::posix_time::microsec_clock::universal_time();
    const boost::posix_time::time_duration sync_time = now - m_sync_start_time;
    cryptonote::network_type nettype = m_core.get_nettype();

    // Don't simply use remaining number of blocks for the estimate but "sync weight" as provided by
    // "cumulative_block_sync_weight" which knows about strongly varying Monero mainnet block sizes
    uint64_t synced_weight = tools::cumulative_block_sync_weight(nettype, m_sync_start_height, current_blockchain_height - m_sync_start_height);
    float us_per_weight = (float)sync_time.total_microseconds() / (float)synced_weight;
    uint64_t remaining_weight = tools::cumulative_block_sync_weight(nettype, current_blockchain_height, target_blockchain_height - current_blockchain_height);
    float remaining_us = us_per_weight * (float)remaining_weight;
    return (uint64_t)(remaining_us / 1e6);
  }

  // Return a textual remaining sync time estimate, or the empty string if waiting period not yet over
  template<class t_core>
  std::string t_cryptonote_protocol_handler<t_core>::get_periodic_sync_estimate(uint64_t current_blockchain_height, uint64_t target_blockchain_height)
  {
    std::string text = "";
    const boost::posix_time::ptime now = boost::posix_time::microsec_clock::universal_time();
    boost::posix_time::time_duration period_sync_time = now - m_period_start_time;
    if (period_sync_time > boost::posix_time::minutes(2))
    {
      // Period is over, time to report another estimate
      uint64_t remaining_seconds = get_estimated_remaining_sync_seconds(current_blockchain_height, target_blockchain_height);
      text = tools::get_human_readable_timespan(remaining_seconds);

      // Start the new period
      m_period_start_time = now;
    }
    return text;
  }

  template<class t_core>
  int t_cryptonote_protocol_handler<t_core>::try_add_next_blocks(cryptonote_connection_context& context)
  {
    bool force_next_span = false;
    peer_rotation rotation = peer_rotation::none;

    {
      // We try to lock the sync lock. If we can, it means no other thread is
      // currently adding blocks, so we do that for as long as we can from the
      // block queue. Then, we go back to download.
      const boost::unique_lock<boost::mutex> sync{m_sync_lock, boost::try_to_lock};
      if (!sync.owns_lock())
      {
        MINFO(context << "Failed to lock m_sync_lock, going back to download");
        goto skip;
      }
      MDEBUG(context << " lock m_sync_lock, adding blocks to chain...");
      MLOG_PEER_STATE("adding blocks");

      {
        m_core.pause_mine();
        m_add_timer.resume();
        bool starting = true;
        const epee::scope_guard scope_exit_handler([this, &starting]() {
          m_add_timer.pause();
          m_core.resume_mine();
          if (!starting)
            m_last_add_end_time = tools::get_tick_count();
        });
        if (m_sync_start_time.is_not_a_date_time())
        {
          m_sync_start_time = boost::posix_time::microsec_clock::universal_time();
          m_sync_start_height = m_core.get_current_blockchain_height();
          m_period_start_time = m_sync_start_time;
        }

        std::unordered_set<crypto::hash> waiting_parents;
        bool unrequested_parent = false;
        while (1)
        {
          if (m_stopping)
            return 1;
          const uint64_t previous_height = m_core.get_current_blockchain_height();
          uint64_t front_height;
          const auto next = m_block_queue.get_next_span(waiting_parents, front_height, [this](const crypto::hash &hash) {
            int where;
            return m_core.have_block(hash, &where) && where != HAVE_BLOCK_INVALID;
          });
          if (!next)
          {
            if (unrequested_parent)
            {
              rotation = peer_rotation::flush_spans;
              goto skip;
            }
            MDEBUG(context << " no next span found, going back to download");
            break;
          }

          const auto start_height = next->start_block_height;
          const auto &blocks = next->blocks;
          const auto &span_connection_id = next->connection_id;
          const auto &span_origin = next->origin;
          const auto remove_span = [&](size_t accepted = 0) {
            int where;
            // A failed batch may have rolled back its processed prefix.
            if (accepted && accepted < blocks.size() && (!m_core.have_block(next->hashes[accepted - 1], &where) || where == HAVE_BLOCK_INVALID))
              accepted = 0;
            m_block_queue.remove_span(start_height, span_connection_id, next->hashes, accepted);
          };

          MDEBUG(context << " next span in the queue has blocks " << start_height << "-" << (start_height + blocks.size() - 1)
              << ", we need " << previous_height);

          int where;
          if (m_core.have_block(next->hashes.back(), &where))
          {
            const uint64_t subchain_height = start_height + blocks.size();
            LOG_DEBUG_CC(context, "These are old blocks, ignoring: blocks " << start_height << " - " << (subchain_height-1) << ", blockchain height " << m_core.get_current_blockchain_height());
            remove_span(where == HAVE_BLOCK_INVALID ? 0 : blocks.size());
            ++m_sync_old_spans_downloaded;
            continue;
          }
          if (!m_core.have_block(next->parent, &where) || (start_height != front_height && where == HAVE_BLOCK_INVALID))
          {
            if (start_height != front_height)
            {
              waiting_parents.insert(next->parent);
              continue;
            }
            const std::uint64_t confirmed_height = m_block_queue.have_height(next->parent);
            if (confirmed_height != std::numeric_limits<std::uint64_t>::max() && confirmed_height + 1 != start_height)
            {
              MERROR(context << "Found incorrect height for " << next->parent << " provided by " << span_connection_id);
              drop_connection(span_connection_id, true);
              if (span_connection_id == context.m_connection_id)
                return 1;
              continue;
            }

            const bool parent_requested = start_height != 0 && m_block_queue.requested(next->parent, start_height - 1);
            if (!parent_requested && start_height <= previous_height)
            {
              // this can happen if a connection was sicced onto a late span, if it did not have those blocks,
              // since we don't know that at the sic time
              LOG_ERROR_CCONTEXT("Got block with unknown parent which was not requested - querying block hashes");
              remove_span();
              if (span_connection_id != context.m_connection_id)
                continue;
              context.clear_needed_objects();
              context.m_last_known_hash = crypto::null_hash;
              context.m_last_response_height = 0;
              goto skip;
            }

            waiting_parents.insert(next->parent);
            unrequested_parent |= !parent_requested;
            continue;
          }

          const boost::posix_time::ptime start = boost::posix_time::microsec_clock::universal_time();

          if (starting)
          {
            starting = false;
            if (m_last_add_end_time)
            {
              const uint64_t tnow = tools::get_tick_count();
              const uint64_t ns = tools::ticks_to_ns(tnow - m_last_add_end_time);
              MINFO("Restarting adding block after idle for " << ns/1e9 << " seconds");
            }
          }

          std::vector<block> pblocks;
          if (!m_core.prepare_handle_incoming_blocks(blocks, pblocks))
          {
            LOG_ERROR_CCONTEXT("Failure in prepare_handle_incoming_blocks");
            m_block_queue.flush_spans(span_connection_id, true);
            drop_connections(span_origin);
            if (span_origin.is_same_host(context.m_remote_address))
              return 1;
            continue;
          }
          if (!pblocks.empty() && pblocks.size() != blocks.size())
          {
            m_core.cleanup_handle_incoming_blocks();
            LOG_ERROR_CCONTEXT("Internal error: blocks.size() != block_entry.txs.size()");
            return 1;
          }

          boost::unique_lock<boost::mutex> check_span_lock{m_check_span_queue_mutex, boost::defer_lock};
          bool stopped = false;
          size_t blockidx = 0;
          epee::unique_scope_guard cleanup_on_exit = [this, &check_span_lock, &stopped, &context, &remove_span, &blockidx]() {
            // Grab the span queue check lock so that we make sure we finish writing the block to the db before checking
            // the span queue again. Otherwise it's possible for the span queue check to read the db height at n-1 in
            // thread1, then wait for block n to be added and its span removed from the queue in this thread2, then check
            // the span queue in thread1 and incorrectly think the span starting at block n is missing.
            // TODO: a better sync protocol.
            check_span_lock.lock();

            if (!m_core.cleanup_handle_incoming_blocks())
            {
              LOG_PRINT_CCONTEXT_L0("Failure in cleanup_handle_incoming_blocks");
              stopped = true;
              return;
            }

            if (stopped)
              return;

            remove_span(blockidx);
          };

          uint64_t block_process_time_full = 0, transactions_process_time_full = 0;
          size_t num_txs = 0;
          for(const block_complete_entry& block_entry: blocks)
          {
            if (m_stopping)
            {
              stopped = true;
              return 1;
            }

            // process transactions
            TIME_MEASURE_START(transactions_process_time);
            num_txs += block_entry.txs.size();

            pool_supplement block_txs;
            if (!make_full_pool_supplement_from_block_entry(block_entry, block_txs))
            {
                drop_connections(span_origin);
                if (!m_p2p->for_connection(span_connection_id, [&](cryptonote_connection_context& context, nodetool::peerid_type peer_id, uint32_t f)->bool{
                  LOG_ERROR_CCONTEXT("transaction parsing failed for 1 or more txs in NOTIFY_RESPONSE_GET_OBJECTS,"
                    "dropping connections");
                  drop_connection(context, false, true);
                  return 1;
                }))
                  LOG_ERROR_CCONTEXT("span connection id not found");

                break;
            }
            TIME_MEASURE_FINISH(transactions_process_time);
            transactions_process_time_full += transactions_process_time;

            // process block

            TIME_MEASURE_START(block_process_time);
            block_verification_context bvc = {};

            m_core.handle_incoming_block(block_entry.block,
              pblocks.empty() ? NULL : &pblocks[blockidx],
              bvc,
              block_txs,
              false); // <--- process block

            if(bvc.m_verifivation_failed)
            {
              drop_connections(span_origin);
              if (!m_p2p->for_connection(span_connection_id, [&](cryptonote_connection_context& context, nodetool::peerid_type peer_id, uint32_t f)->bool{
                LOG_PRINT_CCONTEXT_L1("Block verification failed, dropping connection");
                drop_connection_with_score(context, bvc.m_bad_pow ? P2P_IP_FAILS_BEFORE_BLOCK : 1, true);
                return 1;
              }))
                LOG_ERROR_CCONTEXT("span connection id not found");

              break;
            }
            if(bvc.m_marked_as_orphaned)
            {
              drop_connections(span_origin);
              if (!m_p2p->for_connection(span_connection_id, [&](cryptonote_connection_context& context, nodetool::peerid_type peer_id, uint32_t f)->bool{
                LOG_PRINT_CCONTEXT_L1("Block received at sync phase was marked as orphaned, dropping connection");
                drop_connection(context, true, true);
                return 1;
              }))
                LOG_ERROR_CCONTEXT("span connection id not found");

              break;
            }
            // No transaction requests are queued before initial synchronization.
            else if (bvc.m_added_to_main_chain && m_synchronized)
            {
              block tmp;
              const std::vector<crypto::hash>* tx_hashes_ptr = nullptr;
              if (!pblocks.empty())
              {
                tx_hashes_ptr = &pblocks[blockidx].tx_hashes;
              }
              else
              {
                if (parse_and_validate_block_from_blob(block_entry.block, tmp))
                  tx_hashes_ptr = &tmp.tx_hashes;
              }
              if (tx_hashes_ptr)
              {
                bool req_removed = false;
                for (const auto &h : *tx_hashes_ptr)
                  req_removed = m_request_manager.remove_request(h) || req_removed;
                if (req_removed)
                  this->fly_available_requests_in_queue();
              }
            }

            TIME_MEASURE_FINISH(block_process_time);
            block_process_time_full += block_process_time;
            ++blockidx;

          } // each download block

          cleanup_on_exit.reset();
          const bool rejected = blockidx != blocks.size();
          if (m_stopping || (rejected && span_origin.is_same_host(context.m_remote_address)))
            return 1;
          if (stopped)
          {
            // Retry the retained span on the next callback.
            set_sync_state(context, cryptonote_connection_context::state_standby);
            return 1;
          }
          if (rejected)
            continue;
          waiting_parents.clear();
          unrequested_parent = false;

          MDEBUG(context << "Block process time (" << blocks.size() << " blocks, " << num_txs << " txs): " << block_process_time_full + transactions_process_time_full << " (" << transactions_process_time_full << "/" << block_process_time_full << ") ms");

          const uint64_t current_blockchain_height = m_core.get_current_blockchain_height();
          if (current_blockchain_height > previous_height)
          {
            const uint64_t target_blockchain_height = m_core.get_target_blockchain_height();
            const boost::posix_time::time_duration dt = boost::posix_time::microsec_clock::universal_time() - start;
            const int64_t elapsed_us = dt.total_microseconds();
            const double blocks_per_seconds = elapsed_us > 0
              ? ((current_blockchain_height - previous_height) * 1e6) / elapsed_us
              : 0.0;
            calculate_block_queue_limit(blocks_per_seconds);
            std::string progress_message = "";
            if (current_blockchain_height < target_blockchain_height)
            {
              uint64_t completion_percent = (current_blockchain_height * 100 / target_blockchain_height);
              if (completion_percent == 100) // never show 100% if not actually up to date
                completion_percent = 99;
              progress_message = " (" + std::to_string(completion_percent) + "%, "
                  + std::to_string(target_blockchain_height - current_blockchain_height) + " left";
              std::string time_message = get_periodic_sync_estimate(current_blockchain_height, target_blockchain_height);
              if (!time_message.empty())
              {
                uint64_t total_blocks_to_sync = target_blockchain_height - m_sync_start_height;
                uint64_t total_blocks_synced = current_blockchain_height - m_sync_start_height;
                progress_message += ", " + std::to_string(total_blocks_synced * 100 / total_blocks_to_sync) + "% of total synced";
                progress_message += ", estimated " + time_message + " left";
              }
              progress_message += ")";
            }
            const uint32_t previous_stripe = tools::get_pruning_stripe(previous_height, target_blockchain_height, CRYPTONOTE_PRUNING_LOG_STRIPES);
            const uint32_t current_stripe = tools::get_pruning_stripe(current_blockchain_height, target_blockchain_height, CRYPTONOTE_PRUNING_LOG_STRIPES);
            std::string timing_message = "";
            if (ELPP->vRegistry()->allowed(el::Level::Info, "sync-info"))
            {
              const auto usage = m_block_queue.get_usage();
              timing_message = std::string(" (") + std::to_string(dt.total_microseconds()/1e6) + " sec, "
                + std::to_string(blocks_per_seconds)
                + " blocks/sec), " + std::to_string(usage.bytes / 1048576.f) + " MB queued in "
                + std::to_string(usage.filled_spans) + " spans, stripe "
                + std::to_string(previous_stripe) + " -> " + std::to_string(current_stripe);
            }
            if (ELPP->vRegistry()->allowed(el::Level::Debug, "sync-info"))
              timing_message += std::string(": ") + m_block_queue.get_overview(current_blockchain_height);
            MGINFO_YELLOW("Synced " << current_blockchain_height << "/" << target_blockchain_height
                << progress_message << timing_message);
            if (previous_stripe != current_stripe)
            {
              check_span_lock.unlock();
              notify_new_stripe(context, current_stripe);
            }
          }
        }
      }

      MLOG_PEER_STATE("stopping adding blocks");

      if (should_download_next_span(context, false))
        force_next_span = true;
      else
        rotation = peer_rotation::outgoing;
    }

skip:
    if (!request_missing_objects(context, force_next_span, rotation))
    {
      LOG_ERROR_CCONTEXT("Failed to request missing objects, dropping connection");
      drop_connection(context, false, false);
      return 1;
    }
    return 1;
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  void t_cryptonote_protocol_handler<t_core>::notify_new_stripe(cryptonote_connection_context& cntxt, uint32_t stripe)
  {
    m_p2p->for_each_connection([&](cryptonote_connection_context& context, nodetool::peerid_type peer_id, uint32_t support_flags)->bool
    {
      if (cntxt.m_connection_id == context.m_connection_id)
        return true;
      if (context.m_remote_address.get_zone() != epee::net_utils::zone::public_)
        return true;
      if (context.m_state == cryptonote_connection_context::state_normal)
      {
        const uint32_t peer_stripe = tools::get_pruning_stripe(context.m_pruning_seed);
        if (stripe && peer_stripe && peer_stripe != stripe)
          return true;
        context.m_new_stripe_notification = true;
        LOG_PRINT_CCONTEXT_L2("requesting callback");
        ++context.m_callback_request_count;
        m_p2p->request_callback(context);
        MLOG_PEER_STATE("requesting callback");
      }
      return true;
    });
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  bool t_cryptonote_protocol_handler<t_core>::on_idle()
  {
    m_idle_peer_kicker.do_call(boost::bind(&t_cryptonote_protocol_handler<t_core>::kick_idle_peers, this));
    m_standby_checker.do_call(boost::bind(&t_cryptonote_protocol_handler<t_core>::check_standby_peers, this));
    m_sync_search_checker.do_call(boost::bind(&t_cryptonote_protocol_handler<t_core>::update_sync_search, this));
    m_peer_tx_request_checker.do_call(boost::bind(&t_cryptonote_protocol_handler<t_core>::check_tx_request_queue, this));
    return m_core.on_idle();
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  bool t_cryptonote_protocol_handler<t_core>::kick_idle_peers()
  {
    MTRACE("Checking for idle peers...");
    m_p2p->for_each_connection([&](cryptonote_connection_context& context, nodetool::peerid_type peer_id, uint32_t support_flags)->bool
    {
      if (context.m_state == cryptonote_connection_context::state_synchronizing && context.m_last_request_time != boost::date_time::not_a_date_time)
      {
        const boost::posix_time::ptime now = boost::posix_time::microsec_clock::universal_time();
        const boost::posix_time::time_duration dt = now - context.m_last_request_time;
        const auto ms = dt.total_microseconds();
        if (ms > IDLE_PEER_KICK_TIME || (context.m_expect_response && ms > NON_RESPONSIVE_PEER_KICK_TIME))
        {
          context.m_idle_peer_notification = true;
          LOG_PRINT_CCONTEXT_L2("requesting callback");
          ++context.m_callback_request_count;
          m_p2p->request_callback(context);
          MLOG_PEER_STATE("requesting callback");
        }
      }
      return true;
    });

    return true;
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  bool t_cryptonote_protocol_handler<t_core>::update_sync_search()
  {
    const uint64_t target = m_core.get_target_blockchain_height();
    const uint64_t height = m_core.get_current_blockchain_height();
    if (target > height) // if we're not synced yet, don't do it
      return true;

    MTRACE("Checking for outgoing syncing peers...");
    std::unordered_map<epee::net_utils::zone, unsigned> n_syncing, n_synced;
    std::unordered_map<epee::net_utils::zone, boost::uuids::uuid> last_synced_peer_id;
    std::vector<epee::net_utils::zone> zones;
    m_p2p->for_each_connection([&](cryptonote_connection_context& context, nodetool::peerid_type peer_id, uint32_t support_flags)->bool
    {
      if (!peer_id || context.m_is_income) // only consider connected outgoing peers
        return true;

      const epee::net_utils::zone zone = context.m_remote_address.get_zone();
      if (n_syncing.find(zone) == n_syncing.end())
      {
        n_syncing[zone] = 0;
        n_synced[zone] = 0;
        last_synced_peer_id[zone] = boost::uuids::nil_uuid();
        zones.push_back(zone);
      }

      if (context.m_state == cryptonote_connection_context::state_synchronizing)
        ++n_syncing[zone];
      if (context.m_state == cryptonote_connection_context::state_normal)
      {
        ++n_synced[zone];
        if (!context.m_anchor)
          last_synced_peer_id[zone] = context.m_connection_id;
      }
      return true;
    });

    for (const auto& zone : zones)
    {
      const unsigned int max_out_peers = get_max_out_peers(zone);
      MTRACE("[" << epee::net_utils::zone_to_string(zone) << "] " << n_syncing[zone] << " syncing, " << n_synced[zone] << " synced, " << max_out_peers << " max out peers");

      // if we're at max out peers, and not enough are syncing, drop the last sync'd non-anchor
      if (n_synced[zone] + n_syncing[zone] >= max_out_peers && n_syncing[zone] < P2P_DEFAULT_SYNC_SEARCH_CONNECTIONS_COUNT && last_synced_peer_id[zone] != boost::uuids::nil_uuid())
      {
        if (!m_p2p->for_connection(last_synced_peer_id[zone], [&](cryptonote_connection_context& ctx, nodetool::peerid_type peer_id, uint32_t f)->bool{
          MINFO(ctx << "dropping synced peer, " << n_syncing[zone] << " syncing, " << n_synced[zone] << " synced, " << max_out_peers << " max out peers");
          drop_connection(ctx, false, false);
          return true;
        }))
          MDEBUG("Failed to find peer we wanted to drop");
      }
    }

    return true;
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  void t_cryptonote_protocol_handler<t_core>::send_txs_request(cryptonote_connection_context& context, request_manager::tx_request_t &&tx_req)
  {
    auto &&tx_hashes = std::move(tx_req.tx_hashes);
    if (tx_hashes.empty())
      return;

    // We *never* expect to call this with more txs than can be sent in a packet
    CHECK_AND_ASSERT_MES(tx_hashes.size() <= max_n_txs_per_packet(),, "Too many txs in NOTIFY_REQUEST_TX_POOL_TXS");

    NOTIFY_REQUEST_TX_POOL_TXS::request req;
    req.n = tx_req.nonce;
    req.t = std::move(tx_hashes);
    MLOG_P2P_MESSAGE("Requesting " << req.t.size() << " transactions via NOTIFY_REQUEST_TX_POOL_TXS (nonce=" << req.n << ")");
    post_notify<NOTIFY_REQUEST_TX_POOL_TXS>(req, context);
  }
  //-----------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  bool t_cryptonote_protocol_handler<t_core>::check_tx_request_queue()
  {
    // If we're not synchronized, we shouldn't be requesting any txs. Syncing might end up removing many tx requests
    // because the txs enter the chain.
    if (!is_synchronized())
    {
      MDEBUG("Skipping tx request queue check, not yet synced");
      return true;
    }

    MCTRACE("net.p2p.msg", "on_idle :: check_tx_request_queue, starting ...");

    // We drop connections that exceed the threshold for allowed missed txs
    const auto drop_peers = m_request_manager.remove_stale_requests();
    for (const auto &peer_id : drop_peers)
    {
      MCINFO("net.p2p.msg", "Missed tx request more than threshold of the time, dropping peer : " << epee::string_tools::pod_to_hex(peer_id));
      // Don't want to ban peers at least for now, since we've observed honest peers get banned due to long response
      // times on stressnet. We can revisit this decision if we observe close to zero honest dropped conns under stress.
      drop_connection(peer_id, false);
    }

    this->fly_available_requests_in_queue(drop_peers);
    return true;
  }
  //-----------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  void t_cryptonote_protocol_handler<t_core>::fly_available_requests_in_queue(const std::unordered_set<boost::uuids::uuid> &ignore_peers)
  {
    // Wake each connection's strand to check for queued requests. Reading its
    // state and activating requests here would race sync cancellation.
    m_p2p->for_each_connection([&](cryptonote_connection_context& context, nodetool::peerid_type _unused, uint32_t _unused2)->bool
    {
      if (ignore_peers.count(context.m_connection_id))
      {
        MDEBUG(context << "connection is set to be dropped, not sending more tx requests");
        return true;
      }

      uint32_t notified = 0;
      if (context.m_tx_request_notification.compare_exchange_strong(notified, 1))
      {
        ++context.m_callback_request_count;
        m_p2p->request_callback(context);
      }

      return true;
    });
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  bool t_cryptonote_protocol_handler<t_core>::check_standby_peers()
  {
    m_p2p->for_each_connection([&](cryptonote_connection_context& context, nodetool::peerid_type peer_id, uint32_t support_flags)->bool
    {
      if (context.m_state == cryptonote_connection_context::state_standby)
      {
        LOG_PRINT_CCONTEXT_L2("requesting callback");
        ++context.m_callback_request_count;
        m_p2p->request_callback(context);
      }
      return true;
    });
    return true;
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  int t_cryptonote_protocol_handler<t_core>::handle_request_chain(int command, NOTIFY_REQUEST_CHAIN::request& arg, cryptonote_connection_context& context)
  {
    MLOG_P2P_MESSAGE("Received NOTIFY_REQUEST_CHAIN (" << arg.block_ids.size() << " blocks");
    if (context.m_state == cryptonote_connection_context::state_before_handshake)
    {
      LOG_ERROR_CCONTEXT("Requested chain before handshake, dropping connection");
      drop_connection(context, false, false);
      return LEVIN_ERROR_CONNECTION;
    }
    NOTIFY_RESPONSE_CHAIN_ENTRY::request r;
    if(!m_core.find_blockchain_supplement(arg.block_ids, !arg.prune, r))
    {
      LOG_ERROR_CCONTEXT("Failed to handle NOTIFY_REQUEST_CHAIN.");
      return 1;
    }
    if (r.m_block_ids.size() >= 2)
    {
      cryptonote::block b;
      if (!m_core.get_block_by_hash(r.m_block_ids[1], b))
      {
        LOG_ERROR_CCONTEXT("Failed to handle NOTIFY_REQUEST_CHAIN: first block not found");
        return 1;
      }
      r.first_block = cryptonote::block_to_blob(b);
    }
    MLOG_P2P_MESSAGE("-->>NOTIFY_RESPONSE_CHAIN_ENTRY: m_start_height=" << r.start_height << ", m_total_height=" << r.total_height << ", m_block_ids.size()=" << r.m_block_ids.size());
    post_notify<NOTIFY_RESPONSE_CHAIN_ENTRY>(r, context);
    return 1;
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  bool t_cryptonote_protocol_handler<t_core>::can_serve_block(cryptonote_connection_context& context, uint64_t height) const
  {
    return height < context.m_remote_blockchain_height &&
        (tools::has_unpruned_block(height, context.m_remote_blockchain_height, context.m_pruning_seed) ||
         should_ask_for_pruned_data(height, 1));
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  boost::optional<typename t_cryptonote_protocol_handler<t_core>::span_request> t_cryptonote_protocol_handler<t_core>::get_span_request(cryptonote_connection_context& context, size_t max_blocks) const
  {
    const uint64_t chain_height = m_core.get_current_blockchain_height();
    const uint64_t page_start = context.m_expected_heights_start;
    const auto &page = context.m_expected_heights;
    const auto skip_stored = [this](const std::vector<crypto::hash> &hashes, size_t &offset) {
      int where;
      while (offset < hashes.size() && m_core.have_block_unlocked(hashes[offset], &where))
      {
        if (where == HAVE_BLOCK_INVALID)
          return false;
        ++offset;
      }
      return true;
    };
    const size_t prefix = chain_height > page_start ? std::min<uint64_t>(chain_height - page_start, page.size()) : 0;
    int where;
    size_t offset = 0;
    if (prefix && m_core.have_block_unlocked(page[prefix - 1], &where) && where != HAVE_BLOCK_INVALID)
      offset = prefix;
    if (!skip_stored(page, offset))
      return boost::none;

    const uint64_t height = page_start + offset;
    if (offset && offset < page.size() && can_serve_block(context, height))
    {
      epee::span<const crypto::hash> hashes{page.data() + offset, page.size() - offset};
      size_t count = 0;
      if (const auto scheduled = m_block_queue.get_span_request(height, hashes, height <= chain_height, count))
      {
        count = std::min(count, max_blocks);
        count = std::min<uint64_t>(count, context.m_remote_blockchain_height - height);
        if (count > 1 && !should_ask_for_pruned_data(height, count))
        {
          // A retry can switch peers. Avoid relying on the new peer's tip when we can ask for pruned data.
          const uint64_t next_pruned = tools::get_next_pruned_block_height(height, CRYPTONOTE_MAX_BLOCK_NUMBER, context.m_pruning_seed);
          if (next_pruned < height + count && (context.m_remote_blockchain_height - next_pruned > CRYPTONOTE_PRUNING_TIP_BLOCKS
              || should_ask_for_pruned_data(next_pruned, 1)))
            count = next_pruned > height ? next_pruned - height : 1;
        }
        if (count)
        {
          const auto last = m_block_queue.get_last_request(*scheduled, height, hashes.data());
          return span_request{*scheduled, last, height, count};
        }
      }
    }

    // A continuation can omit the reservation or its predecessor. Refresh once from this tip.
    if (context.m_expect_height != chain_height)
    {
      const auto anchor = !offset && !page.empty() ? &page.front() : nullptr;
      std::vector<crypto::hash> ancestor_hashes;
      if (auto scheduled = m_block_queue.get_next_span_if_scheduled(chain_height, page_start, anchor, &ancestor_hashes))
      {
        const uint64_t start = scheduled->start_block_height;
        uint64_t needed = chain_height >= start && chain_height - start < scheduled->nblocks ? chain_height : start;
        if (!ancestor_hashes.empty())
        {
          size_t pos = 0;
          if (!skip_stored(ancestor_hashes, pos) || pos == ancestor_hashes.size())
            return boost::none;
          needed = start + pos;
          size_t count;
          scheduled = m_block_queue.get_span_request(needed, {&ancestor_hashes[pos], 1}, false, count);
          if (!scheduled)
            return boost::none;
        }
        else if (offset == page.size() && height > needed && height - start < scheduled->nblocks)
          needed = height;
        if (start && can_serve_block(context, needed) && (needed <= page_start || needed >= page_start + page.size()))
        {
          const auto last = m_block_queue.get_last_request(*scheduled, needed, nullptr);
          return span_request{*scheduled, last, needed, 0};
        }
      }
    }
    return boost::none;
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  bool t_cryptonote_protocol_handler<t_core>::should_download_next_span(cryptonote_connection_context& context, bool standby)
  {
    const auto request = get_span_request(context, 1);
    if (request && should_retry_span(context, standby, request->last_request))
      return true;
    const uint64_t height = m_core.get_current_blockchain_height();
    return m_block_queue.get_next_needed_height(height) == height && can_serve_block(context, height);
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  bool t_cryptonote_protocol_handler<t_core>::should_retry_span(cryptonote_connection_context& context, bool standby, const block_queue::scheduled_span &scheduled)
  {
    const uint64_t start = scheduled.start_block_height;
    const auto now = boost::posix_time::microsec_clock::universal_time();
    const auto dt = (now - scheduled.time).total_microseconds();
    if (dt >= REQUEST_NEXT_SCHEDULED_SPAN_THRESHOLD)
    {
      MDEBUG(context << " retrying span at " << start << " after " << dt/1e6 << " seconds");
      return true;
    }

    if (!standby || dt < REQUEST_NEXT_SCHEDULED_SPAN_THRESHOLD_STANDBY || context.m_max_speed_down <= 0)
      return false;

    bool download = false;
    if (!m_p2p->for_connection(scheduled.connection_id, [&](cryptonote_connection_context& owner, nodetool::peerid_type, uint32_t) {
      const float last_activity = std::min(float(time(NULL) - owner.m_last_recv), dt/1e6f);
      if (last_activity > LAST_ACTIVITY_STALL_THRESHOLD)
      {
        MDEBUG(context << " retrying span at " << start << " after owner stalled for " << last_activity << " seconds");
        download = true;
        return true;
      }

      const float progress = float(dt - REQUEST_NEXT_SCHEDULED_SPAN_THRESHOLD_STANDBY) /
          (REQUEST_NEXT_SCHEDULED_SPAN_THRESHOLD - REQUEST_NEXT_SCHEDULED_SPAN_THRESHOLD_STANDBY);
      const float multiplier = 10.f - progress * (10.f - 1.25f);
      download = context.m_max_speed_down * .8f > owner.m_current_speed_down * multiplier;
      if (download)
        MDEBUG(context << " retrying span at " << start << " with faster peer after " << dt/1e6 << " seconds");
      return true;
    }))
    {
      MWARNING(context << " retrying span at " << start << " because the owner disconnected");
      return true;
    }
    return download;
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  bool t_cryptonote_protocol_handler<t_core>::should_drop_connection(cryptonote_connection_context& context, uint32_t next_stripe, uint64_t needed_height)
  {
    if (context.m_anchor)
    {
      MDEBUG(context << "This is an anchor peer, not dropping");
      return false;
    }
    if (context.m_pruning_seed == 0)
    {
      MDEBUG(context << "This peer is not striped, not dropping");
      return false;
    }

    const uint32_t peer_stripe = tools::get_pruning_stripe(context.m_pruning_seed);
    if (next_stripe == peer_stripe)
    {
      MDEBUG(context << "This peer has needed stripe " << peer_stripe << ", not dropping");
      return false;
    }
    const bool have_hashes = !context.needed_objects().empty();
    const uint64_t next_available_block_height = have_hashes
      ? context.next_needed_height()
      : m_block_queue.get_next_needed_height(m_core.get_current_blockchain_height());
    const uint32_t local_stripe = tools::get_pruning_stripe(m_core.get_blockchain_pruning_seed());
    // Once the page is exhausted, the next chain entry can supply the missing weights.
    if (next_available_block_height < context.m_remote_blockchain_height && next_stripe != local_stripe &&
        should_ask_for_pruned_data(next_available_block_height, 1, have_hashes))
    {
      MDEBUG(context << "We can sync pruned blocks off this peer, not dropping");
      return false;
    }

    if (have_hashes && tools::has_unpruned_block(next_available_block_height, context.m_remote_blockchain_height, context.m_pruning_seed))
    {
      MDEBUG(context << "This peer has unpruned next block at height " << next_available_block_height << ", not dropping");
      return false;
    }

    if (next_stripe > 0)
    {
      unsigned int n_out_peers = 0, n_peers_on_next_stripe = 0;
      m_p2p->for_each_connection([&](cryptonote_connection_context& ctx, nodetool::peerid_type peer_id, uint32_t support_flags)->bool{
        if (ctx.m_remote_address.get_zone() != epee::net_utils::zone::public_)
          return true;
        if (!ctx.m_is_income)
          ++n_out_peers;
        if (ctx.m_state >= cryptonote_connection_context::state_synchronizing &&
            ctx.m_remote_blockchain_height > needed_height &&
            (ctx.m_pruning_seed == 0 || tools::get_pruning_stripe(ctx.m_pruning_seed) == next_stripe))
          ++n_peers_on_next_stripe;
        return true;
      });
      const unsigned int max_out_peers = get_max_out_peers(epee::net_utils::zone::public_);
      const uint32_t distance = (peer_stripe + (1<<CRYPTONOTE_PRUNING_LOG_STRIPES) - next_stripe) % (1<<CRYPTONOTE_PRUNING_LOG_STRIPES);
      if ((n_out_peers >= max_out_peers && n_peers_on_next_stripe == 0) || (distance > 1 && n_peers_on_next_stripe <= 2) || distance > 2)
      {
        MDEBUG(context << "we want seed " << next_stripe << ", and either " << n_out_peers << " is at max out peers ("
            << max_out_peers << ") or distance " << distance << " from " << next_stripe << " to " << peer_stripe <<
            " is too large and we have only " << n_peers_on_next_stripe << " peers on next seed, dropping connection to make space");
        return true;
      }
    }
    MDEBUG(context << "End of checks, not dropping");
    return false;
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  size_t t_cryptonote_protocol_handler<t_core>::skip_unneeded_hashes(cryptonote_connection_context& context, bool check_block_queue) const
  {
    const auto needed = context.needed_objects();
    size_t skip = 0;
    while (skip < needed.size() && (m_core.have_block_unlocked(needed[skip]) || (check_block_queue && m_block_queue.have(needed[skip]))))
      ++skip;
    if (skip > 0)
    {
      // Keep the last known hash so the peer can continue a fully consumed page.
      if (skip == needed.size())
        context.m_last_known_hash = needed[skip - 1];
      MDEBUG(context << "skipping " << skip << "/" << needed.size() << " blocks");
      context.m_next_needed_offset += skip;
    }
    return skip;
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  bool t_cryptonote_protocol_handler<t_core>::can_sync_pruned_blocks(uint64_t first_block_height, uint64_t nblocks, bool check_block_weights) const
  {
    if (!m_sync_pruned_blocks || nblocks == 0 || nblocks - 1 > std::numeric_limits<uint64_t>::max() - first_block_height)
      return false;
    // Keep the last CRYPTONOTE_PRUNING_TIP_BLOCKS of the compiled range in full regardless of peer height.
    const uint64_t last_block_height = first_block_height + (nblocks - 1);
    if (last_block_height > std::numeric_limits<uint64_t>::max() - CRYPTONOTE_PRUNING_TIP_BLOCKS ||
        !m_core.is_within_compiled_block_hash_area(last_block_height + CRYPTONOTE_PRUNING_TIP_BLOCKS))
      return false;
    if (m_core.get_blockchain_pruning_seed() == 0)
      return false;
    // v1 txes are sent in full, so pruned sync is only useful once RingCT txes can occur
    const uint64_t rct_fork_height = m_core.get_earliest_ideal_height_for_version(HF_VERSION_DYNAMIC_FEE);
    if (first_block_height < rct_fork_height)
      return false;
    if (check_block_weights && !m_core.has_block_weights(first_block_height, nblocks))
      return false;
    return true;
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  bool t_cryptonote_protocol_handler<t_core>::should_ask_for_pruned_data(uint64_t first_block_height, uint64_t nblocks, bool check_block_weights) const
  {
    if (!can_sync_pruned_blocks(first_block_height, nblocks, check_block_weights))
      return false;
    const uint32_t local_pruning_seed = m_core.get_blockchain_pruning_seed();
    // The compiled cutoff already protects our tip. A syncing peer may have pruned its own tip.
    return tools::get_next_unpruned_block_height(first_block_height, CRYPTONOTE_MAX_BLOCK_NUMBER,
        local_pruning_seed) > first_block_height + nblocks - 1;
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  void t_cryptonote_protocol_handler<t_core>::send_initial_chain_request(cryptonote_connection_context& context)
  {
    context.clear_needed_objects();
    context.m_last_known_hash = crypto::null_hash;
    NOTIFY_REQUEST_CHAIN::request request = {};
    m_core.get_short_chain_history(request.block_ids, context.m_expect_height);
    request.prune = m_sync_pruned_blocks;
    send_chain_request(context, request);
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  void t_cryptonote_protocol_handler<t_core>::send_chain_request(cryptonote_connection_context& context, NOTIFY_REQUEST_CHAIN::request& request)
  {
    handler_request_blocks_history(request.block_ids);
    context.m_last_request_time = boost::posix_time::microsec_clock::universal_time();
    context.m_last_request_timeout = boost::date_time::not_a_date_time;
    context.m_expect_response = NOTIFY_RESPONSE_CHAIN_ENTRY::ID;
    MLOG_P2P_MESSAGE("-->>NOTIFY_REQUEST_CHAIN: m_block_ids.size()=" << request.block_ids.size());
    post_notify<NOTIFY_REQUEST_CHAIN>(request, context);
    MLOG_PEER_STATE("requesting chain");
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  bool t_cryptonote_protocol_handler<t_core>::request_missing_objects(cryptonote_connection_context& context, bool force_next_span, peer_rotation rotation)
  {
    // flush stale spans
    std::set<boost::uuids::uuid> live_connections;
    m_p2p->for_each_connection([&](cryptonote_connection_context& context, nodetool::peerid_type peer_id, uint32_t support_flags)->bool{
      live_connections.insert(context.m_connection_id);
      return true;
    });
    m_block_queue.flush_stale_spans(live_connections);

    const auto peer_can_serve_span = [this, &context](uint64_t start_height, uint64_t nblocks) {
      if (nblocks == 0 || start_height >= context.m_remote_blockchain_height
          || nblocks > context.m_remote_blockchain_height - start_height)
        return false;
      if (should_ask_for_pruned_data(start_height, nblocks))
        return true;
      const uint64_t next_pruned_height = tools::get_next_pruned_block_height(start_height,
          context.m_remote_blockchain_height, context.m_pruning_seed);
      // The helper may return the start of the always-unpruned tip.
      return next_pruned_height >= start_height + nblocks
          || context.m_remote_blockchain_height - next_pruned_height <= CRYPTONOTE_PRUNING_TIP_BLOCKS;
    };

    const auto request_chain = [this, &context](bool refresh) {
      if (refresh)
      {
        // Refresh history from the committed chain.
        context.clear_needed_objects();
        context.m_last_known_hash = crypto::null_hash;
      }

      NOTIFY_REQUEST_CHAIN::request r = {};
      m_core.get_short_chain_history(r.block_ids, context.m_expect_height);
      CHECK_AND_ASSERT_MES(!r.block_ids.empty(), false, "Short chain history is empty");

      // The peer's last downloaded block may have left the queue.
      if (context.m_last_known_hash != crypto::null_hash)
      {
        int where;
        const bool in_chain = m_core.have_block_unlocked(context.m_last_known_hash, &where);
        if (in_chain ? where != HAVE_BLOCK_ALT_CHAIN : !m_block_queue.have(context.m_last_known_hash))
          context.m_last_known_hash = crypto::null_hash;
      }
      if (context.m_last_known_hash != crypto::null_hash && r.block_ids.front() != context.m_last_known_hash)
      {
        context.m_expect_height = std::numeric_limits<uint64_t>::max();
        r.block_ids.push_front(context.m_last_known_hash);
      }

      // Recovery needs the hashes even when the peer has pruned the common block.
      r.prune = refresh || m_sync_pruned_blocks;
      context.m_refresh_for_next_span = refresh;
      send_chain_request(context, r);
      return true;
    };

    // a span this peer reserved but did not deliver, as after an idle kick
    const auto holds_span = [this, &context]() {
      bool holds = false;
      m_block_queue.foreach([&context, &holds](const block_queue::span &s) {
        holds = s.connection_id == context.m_connection_id && s.blocks.empty();
        return !holds;
      });
      return holds;
    };

    const auto standby_for_queued_blocks = [this, &context](uint64_t blockchain_height) {
      if (!m_block_queue.has_filled_span(blockchain_height))
        return false;
      set_sync_state(context, cryptonote_connection_context::state_standby);
      return true;
    };

    // other connections may have queued or added this peer's whole chain entry
    const auto chain_entry_known = [this, &context, &holds_span]() {
      const uint64_t first_height = context.m_expected_heights_start;
      const uint64_t last_height = context.m_last_response_height;
      const auto known_at_height = [this](const crypto::hash &hash, uint64_t height) {
        return m_block_queue.have_height(hash) == height || m_core.get_block_id_by_height(height) == hash;
      };
      // a full entry from where we asked, with both ends at the given heights
      return context.m_chain_entry_from_requested_hash
        && context.m_expected_heights.size() + HASH_OF_HASHES_STEP > BLOCKS_IDS_SYNCHRONIZING_DEFAULT_COUNT
        && known_at_height(context.m_expected_heights.front(), first_height)
        && known_at_height(context.m_last_known_hash, last_height)
        && !holds_span();
    };

    const auto finish_known_page = [&](boost::unique_lock<boost::mutex> check_span_lock) {
      const uint64_t height = m_core.get_current_blockchain_height();
      if (context.m_remote_blockchain_height > m_block_queue.get_next_needed_height(height))
      {
        if (!chain_entry_known())
        {
          MERROR(context << "Nothing we can request from this peer, and we did not request anything previously");
          return false;
        }
        MDEBUG(context << "All hashes up to " << context.m_last_response_height << " are known, asking for the next chain entry");
        check_span_lock.unlock();
        return request_chain(false);
      }
      if (standby_for_queued_blocks(height))
        return true;
      context.set_state_normal();
      check_span_lock.unlock();
      if (m_core.get_current_blockchain_height() >= m_core.get_target_blockchain_height())
        on_connection_synchronized();
      return true;
    };

    // if we don't need to get next span, and the block queue is full enough, wait a bit
    boost::optional<block_queue::download_limit> limit;
    {
      do
      {
        // Enforce synchronization when checking the span queue. This is a simple solution to prevent unexpected races
        // when checking the span queue. It's not ideal and doesn't fully solve all possible races.
        // This section largely needs to be reworked.
        // Warning: make sure to unlock this to avoid deadlocks if necessary
        // If any of the functions below acquire the txpool lock (m_transactions_lock) or m_incoming_tx_lock, we can
        // deadlock, since m_core.prepare_handle_incoming_blocks acquires both and does not release until
        // m_core.cleanup_handle_incoming_blocks.
        boost::unique_lock<boost::mutex> check_span_lock{m_check_span_queue_mutex};

        const auto [nspans, nblocks, size] = m_block_queue.get_usage();
        const uint64_t bc_height = m_core.get_current_blockchain_height();
        const uint64_t next_needed_height = m_block_queue.get_next_needed_height(bc_height);
        const auto next_needed_pruning_stripe = get_needed_pruning_stripes(bc_height, next_needed_height);
        const uint32_t add_stripe = tools::get_pruning_stripe(bc_height, context.m_remote_blockchain_height, CRYPTONOTE_PRUNING_LOG_STRIPES);
        const uint32_t peer_stripe = tools::get_pruning_stripe(context.m_pruning_seed);
        const uint32_t local_stripe = tools::get_pruning_stripe(m_core.get_blockchain_pruning_seed());
        const size_t block_queue_size_threshold = m_block_download_max_size ? m_block_download_max_size : BLOCK_QUEUE_SIZE_THRESHOLD;
        const bool queue_proceed_init = (nspans < BLOCK_QUEUE_NSPANS_MINIMUM || nblocks < m_block_queue_limit.load()) &&
            size < block_queue_size_threshold;
        const bool skipped = !force_next_span && skip_unneeded_hashes(context, true);
        const auto needed = context.needed_objects();
        const auto have_valid_block = [this](const crypto::hash &hash) {
          int where;
          return m_core.have_block_unlocked(hash, &where) && where != HAVE_BLOCK_INVALID;
        };
        uint64_t missing_height = bc_height;
        const uint64_t gap_end = next_needed_height == bc_height ? m_block_queue.get_front_height_if_any_filled() : 0;
        const uint64_t page_start = context.m_expected_heights_start;
        const uint64_t start = std::max(bc_height, page_start);
        const auto &page = context.m_expected_heights;
        if (start < gap_end)
        {
          const uint64_t consumed = std::min<uint64_t>(context.m_next_needed_offset, gap_end - page_start);
          const uint64_t offset = start - page_start;
          int where;
          if (offset < consumed && m_core.have_block_unlocked(page[offset], &where) && where == HAVE_BLOCK_ALT_CHAIN)
          {
            // A lower-work fork can already have stored blocks above the main tip.
            const auto missing = std::find_if_not(page.begin() + offset + 1, page.begin() + consumed, have_valid_block);
            const uint64_t height = page_start + (missing - page.begin());
            if (missing != page.end() && height < gap_end)
              missing_height = height;
          }
        }
        const bool can_serve_missing_tip = next_needed_height == bc_height && can_serve_block(context, missing_height);
        const bool wait_for_fork_stripe = missing_height != bc_height && !can_serve_missing_tip;
        // A continuation anchored in the queue can omit the fork's missing stripe.
        const bool page_after_gap = gap_end > bc_height && page_start >= gap_end && !page.empty() &&
            context.m_expect_height != bc_height && m_block_queue.have_height(page.front()) == page_start;
        if (can_serve_missing_tip || page_after_gap)
        {
          const uint64_t last = context.m_last_response_height;
          bool refresh = false;
          if (missing_height <= last && (needed.empty() || missing_height < context.next_needed_height()))
          {
            const auto hash = context.get_expected_hash(missing_height);
            refresh = hash ? !have_valid_block(*hash) && !m_block_queue.requested(*hash, missing_height)
                : context.m_expected_heights.empty() || !have_valid_block(context.m_expected_heights.front());
          }
          else if (last < bc_height && !queue_proceed_init && context.m_expect_height != bc_height)
          {
            // Other peers may already have committed this entire page.
            const auto hash = context.get_expected_hash(last);
            refresh = hash && *hash == m_core.get_block_id_by_height(last);
          }
          if (refresh)
          {
            MDEBUG(context << "Refreshing chain to recover skipped blocks from height " << missing_height);
            check_span_lock.unlock();
            return request_chain(true);
          }
        }
        const uint32_t stripe = missing_height == bc_height ? next_needed_pruning_stripe.first :
            tools::get_pruning_stripe(missing_height, context.m_remote_blockchain_height, CRYPTONOTE_PRUNING_LOG_STRIPES);
        const uint64_t rotation_height = missing_height == bc_height ? next_needed_height : missing_height;
        if (rotation != peer_rotation::none && should_drop_connection(context, stripe, rotation_height))
        {
          check_span_lock.unlock();
          if (!context.m_is_income)
            m_p2p->add_used_stripe_peer(context);
          if (rotation == peer_rotation::flush_spans || !context.m_is_income)
            drop_connection(context, false, rotation == peer_rotation::flush_spans);
          return true;
        }
        if (!queue_proceed_init)
          limit = block_queue::download_limit{bc_height, false};
        if (wait_for_fork_stripe)
          force_next_span = false;
        if (force_next_span)
          break;

        if (skipped && needed.empty() && context.m_num_requested == 0)
          return finish_known_page(std::move(check_span_lock));
        const uint64_t next_block_height = needed.empty()
          ? next_needed_height
          : context.next_needed_height();
        const bool next_height_proceed = next_needed_height < std::max(next_block_height, bc_height + 1);
        const bool stripe_proceed_main = next_height_proceed && (should_ask_for_pruned_data(bc_height, 1, !needed.empty())
            || add_stripe == 0 || peer_stripe == 0 || add_stripe == peer_stripe);
        const bool stripe_proceed_secondary = tools::has_unpruned_block(next_block_height, context.m_remote_blockchain_height, context.m_pruning_seed);
        // override queue_proceed_init if we need the immediate block(s)
        const auto tip_hash = context.get_expected_hash(bc_height);
        const bool tip_on_page = tip_hash && (!needed.empty() || !m_block_queue.requested(*tip_hash, bc_height));
        const bool queue_proceed = next_block_height < bc_height || (next_needed_height == bc_height
            ? can_serve_missing_tip || needed.empty()
            : queue_proceed_init || context.m_expected_heights_start >= bc_height || tip_on_page);
        const bool proceed = !wait_for_fork_stripe && queue_proceed && (stripe_proceed_main || stripe_proceed_secondary);

        MDEBUG(context
               << "add_stripe : " << add_stripe
               << ", peer_stripe : " << peer_stripe
               << ", local_stripe : " << local_stripe
               << ", next_needed_pruning_stripe first-second : " << next_needed_pruning_stripe.first << "-" << next_needed_pruning_stripe.second << " needed"
               << ", seed " << epee::string_tools::to_string_hex(context.m_pruning_seed)
               << ", last_response_height " << context.m_last_response_height << ", remaining objects " << needed.size()
               << ", proceed : " << proceed
               << ", queue_proceed : " << queue_proceed
               << ", stripe_proceed_main : " << stripe_proceed_main
               << ", stripe_proceed_secondary : " << stripe_proceed_secondary
               << ", next_height_proceed : " << next_height_proceed
               << ", next_block_height/next_needed_height/bc_height : " << next_block_height << "/" << next_needed_height << "/" << bc_height
               << ", nspans/minimum : " << nspans << "/" << BLOCK_QUEUE_NSPANS_MINIMUM
               << ", nblocks/block_queue_limit : " << nblocks << "/" << m_block_queue_limit
               << ", queue size/size_limit : " << size << "/" << block_queue_size_threshold);

        // if we're waiting for next span, try to get it before unblocking threads below,
        // or a runaway downloading of future spans might happen
        if (!wait_for_fork_stripe && (stripe_proceed_main || limit || !proceed) && should_download_next_span(context, true))
        {
          MDEBUG(context << "Trying the next span before downloading more blocks");
          force_next_span = true;
          MLOG_PEER_STATE("resuming");
          break;
        }

        if (!stripe_proceed_main && !stripe_proceed_secondary && should_drop_connection(context,
            tools::get_pruning_stripe(next_block_height, context.m_remote_blockchain_height, CRYPTONOTE_PRUNING_LOG_STRIPES), next_block_height))
        {
          if (!context.m_is_income)
            m_p2p->add_used_stripe_peer(context);
          return false;
        }

        if (proceed)
        {
          if (context.m_state != cryptonote_connection_context::state_standby)
          {
            LOG_DEBUG_CC(context, "Block queue is " << nspans << " and " << size << ", resuming");
            MLOG_PEER_STATE("resuming");
          }
          break;
        }

        // this one triggers if all threads are in standby, which should not happen,
        // but happened at least once, so we unblock at least one thread if so
        boost::unique_lock<boost::mutex> sync{m_sync_lock, boost::try_to_lock};
        if (sync.owns_lock())
        {
          if (m_block_queue.next_span_is_filled(m_core.get_current_blockchain_height()))
          {
            LOG_DEBUG_CC(context, "No other thread is adding blocks, and next span needed is ready, resuming");
            MLOG_PEER_STATE("resuming");
            set_sync_state(context, cryptonote_connection_context::state_standby);
            ++context.m_callback_request_count;
            check_span_lock.unlock();
            m_p2p->request_callback(context);
            return true;
          }
          else
          {
            sync.unlock();

            // if this has gone on for too long, drop incoming connection to guard against some wedge state
            if (!context.m_is_income)
            {
              const uint64_t now = tools::get_tick_count();
              const uint64_t dt = now - m_last_add_end_time;
              if (m_last_add_end_time && tools::ticks_to_ns(dt) >= DROP_ON_SYNC_WEDGE_THRESHOLD)
              {
                MDEBUG(context << "ns " << tools::ticks_to_ns(dt) << " from " << m_last_add_end_time << " and " << now);
                MDEBUG(context << "Block addition seems to have wedged, dropping connection");
                return false;
              }
            }
          }
        }

        if (context.m_state != cryptonote_connection_context::state_standby)
        {
          if (!queue_proceed)
            LOG_DEBUG_CC(context, "Block queue is " << nspans << " and " << size << ", pausing");
          else if (!stripe_proceed_main && !stripe_proceed_secondary)
            LOG_DEBUG_CC(context, "We do not have the stripe required to download another block, pausing");
          set_sync_state(context, cryptonote_connection_context::state_standby);
          MLOG_PEER_STATE("pausing");
        }

        return true;
      } while(0);
      set_sync_state(context, cryptonote_connection_context::state_synchronizing);
    }

    MDEBUG(context << " request_missing_objects: force_next_span " << force_next_span
        << ", remaining objects " << context.needed_objects().size() << " lrh " << context.m_last_response_height << ", chain "
        << m_core.get_current_blockchain_height() << ", pruning seed " << epee::string_tools::to_string_hex(context.m_pruning_seed));
    if (!context.needed_objects().empty() || force_next_span)
    {
      //we know objects that we need, request this objects
      NOTIFY_REQUEST_GET_OBJECTS::request req;
      const uint64_t max_average = m_core.is_block_sync_size_adaptive() ? max_average_of_blocksize_in_queue() : 0;
      const size_t l_m_bss = m_core.get_block_sync_size(m_core.get_current_blockchain_height(), max_average);
      std::pair<uint64_t, uint64_t> span = std::make_pair(0, 0);
      enum class retry_result { no_candidate, wait_for_span, refresh_now, refresh_before_drop, claimed };
      const auto try_scheduled_span = [&] {
        const auto request = get_span_request(context, l_m_bss);
        if (!request)
          return retry_result::no_candidate;
        const bool retryable = should_retry_span(context, true, request->last_request);
        if (!request->nblocks)
          return retryable ? retry_result::refresh_now : retry_result::refresh_before_drop;
        if (!retryable)
          return retry_result::wait_for_span;
        const auto first = context.m_expected_heights.begin() + (request->height - context.m_expected_heights_start);
        std::vector<crypto::hash> hashes(first, first + request->nblocks);
        if (!m_block_queue.claim_span(request->scheduled, request->last_request, request->height, hashes, *(first - 1), context.m_connection_id, context.m_remote_address, request->height > m_core.get_current_blockchain_height()))
          return retry_result::wait_for_span;
        req.blocks = std::move(hashes);
        span = std::make_pair(request->height, request->nblocks);
        return retry_result::claimed;
      };
      retry_result retry = force_next_span ? try_scheduled_span() : retry_result::no_candidate;
      if (retry == retry_result::refresh_now)
        return request_chain(true);
      if (retry != retry_result::claimed)
      {
        MDEBUG(context << " span size is 0");
        if (skip_unneeded_hashes(context, false) && context.needed_objects().empty() && context.m_num_requested == 0)
          return finish_known_page(boost::unique_lock<boost::mutex>{m_check_span_queue_mutex});

        if (context.needed_objects().empty() && retry != retry_result::wait_for_span)
          goto page_done;

        const uint64_t first_block_height = context.next_needed_height();
        const auto needed = context.needed_objects();
        const auto first_parent = first_block_height ? context.get_expected_hash(first_block_height - 1) : boost::none;
        if (limit && first_parent && first_block_height != limit->chain_height)
        {
          int where;
          limit->first_block_connects = m_core.have_block(*first_parent, &where) &&
              (where == HAVE_BLOCK_ALT_CHAIN || (first_block_height < limit->chain_height && where == HAVE_BLOCK_MAIN_CHAIN));
        }
        const auto reserve = [&](size_t count, bool pruned) {
          return m_block_queue.reserve_span(first_block_height, l_m_bss, context.m_connection_id, context.m_remote_address,
              pruned, m_core.get_blockchain_pruning_seed(), context.m_pruning_seed, context.m_remote_blockchain_height,
              {needed.data(), count}, boost::posix_time::microsec_clock::universal_time(), limit, first_parent);
        };
        // Check every candidate: reserve_span may skip an already-requested prefix.
        const bool page_eligible = can_sync_pruned_blocks(first_block_height, needed.size());
        // A full reservation could skip to the peer's next stripe or assume its tip is unpruned.
        // Try the eligible prefix first if any part of the page lies outside the peer's stripe.
        if (!page_eligible && needed.size() > 1 && can_sync_pruned_blocks(first_block_height, 1) &&
            tools::get_next_pruned_block_height(first_block_height, CRYPTONOTE_MAX_BLOCK_NUMBER,
                context.m_pruning_seed) < first_block_height + needed.size())
        {
          // Check only the additional blocks to avoid rescanning weights for the known prefix.
          size_t eligible = 1, ineligible = needed.size();
          while (ineligible - eligible > 1)
          {
            const size_t extra = (ineligible - eligible) / 2;
            if (can_sync_pruned_blocks(first_block_height + eligible, extra))
              eligible += extra;
            else
              ineligible = eligible + extra;
          }
          span = reserve(eligible, true);
        }
        if (!span.second)
          span = reserve(needed.size(), page_eligible);
        MDEBUG(context << " span from " << first_block_height << ": " << span.first << "/" << span.second);
        if (span.second > 0)
        {
          const uint32_t stripe = tools::get_pruning_stripe(span.first, context.m_remote_blockchain_height, CRYPTONOTE_PRUNING_LOG_STRIPES);
          if (context.m_pruning_seed && stripe != tools::get_pruning_stripe(context.m_pruning_seed))
          {
            MDEBUG(context << " starting early on next seed (" << span.first << "  with stripe " << stripe <<
                ", context seed " << epee::string_tools::to_string_hex(context.m_pruning_seed) << ")");
          }
        }
      }
      if (span.second == 0 && !force_next_span)
      {
        retry = try_scheduled_span();
        if (retry == retry_result::refresh_now)
          return request_chain(true);
      }
      if (span.second == 0 && (limit || retry == retry_result::wait_for_span))
      {
        set_sync_state(context, cryptonote_connection_context::state_standby);
        MLOG_PEER_STATE("Waiting for the next block");
        return true;
      }
      MDEBUG(context << " span: " << span.first << "/" << span.second << " (" << span.first << " - " << (span.first + span.second - 1) << ")");
      if (span.second > 0)
      {
        CHECK_AND_ASSERT_MES(peer_can_serve_span(span.first, span.second), false, "Peer cannot serve selected span");
        if (retry != retry_result::claimed)
        {
          const auto needed = context.needed_objects();
          const uint64_t skip = span.first - context.next_needed_height();
          CHECK_AND_ASSERT_MES(skip <= needed.size() && span.second <= needed.size() - skip, false,
              "Reserved span " << span.first << "/" << span.second << " is outside the remaining chain entry");
          const auto first = needed.begin() + skip;
          req.blocks.assign(first, first + span.second);
          context.m_next_needed_offset += skip + span.second;
        }
        context.m_requested_objects.insert(req.blocks.begin(), req.blocks.end());

        req.prune = should_ask_for_pruned_data(span.first, span.second);

        context.m_last_request_time = boost::posix_time::microsec_clock::universal_time();
        context.m_last_request_timeout = boost::date_time::not_a_date_time;
        context.m_expect_height = span.first;
        context.m_expect_response = NOTIFY_RESPONSE_GET_OBJECTS::ID;
        MLOG_P2P_MESSAGE("-->>NOTIFY_REQUEST_GET_OBJECTS: blocks.size()=" << req.blocks.size()
            << " / " << l_m_bss << " from " << span.first << ", first hash " << req.blocks.front());
        //epee::net_utils::network_throttle_manager::get_global_throttle_inreq().logger_handle_net("log/dr-monero/net/req-all.data", sec, get_avg_block_size());

        MDEBUG("Asking for " << (req.prune ? "pruned" : "full") << " data, start/end "
          << tools::get_pruning_stripe(span.first, context.m_remote_blockchain_height, CRYPTONOTE_PRUNING_LOG_STRIPES)
          << "/" << tools::get_pruning_stripe(span.first + span.second - 1, context.m_remote_blockchain_height, CRYPTONOTE_PRUNING_LOG_STRIPES)
          << ", ours " << tools::get_pruning_stripe(m_core.get_blockchain_pruning_seed()) << ", peer stripe " << tools::get_pruning_stripe(context.m_pruning_seed));

        context.m_num_requested += req.blocks.size();
        post_notify<NOTIFY_REQUEST_GET_OBJECTS>(req, context);
        MLOG_PEER_STATE("requesting objects");
        return true;
      }

      // we can do nothing, so drop this peer to make room for others unless we think we've downloaded all we need
      const uint64_t blockchain_height = m_core.get_current_blockchain_height();
      if (standby_for_queued_blocks(blockchain_height))
        return true;
      if (std::max(blockchain_height, m_block_queue.get_next_needed_height(blockchain_height)) >= m_core.get_target_blockchain_height())
      {
        context.set_state_normal();
        MLOG_PEER_STATE("Nothing to do for now, switching to normal state");
        return true;
      }
      // other connections are still downloading the rest of this peer's chain entry, wait for them
      const auto remaining = context.needed_objects();
      if (!remaining.empty() && !holds_span() && m_block_queue.requested_prefix(remaining, context.next_needed_height()) == remaining.size())
      {
        set_sync_state(context, cryptonote_connection_context::state_standby);
        MLOG_PEER_STATE("Rest of the chain entry is requested from other peers, waiting");
        return true;
      }
      if (retry == retry_result::refresh_before_drop)
        return request_chain(true);
      MLOG_PEER_STATE("We can download nothing from this peer, dropping");
      return false;
    }

    // we might have been called from the "received chain entry" handler, and end up
    // here because we can't use any of those blocks (maybe because all of them are
    // actually already requested). In this case, if we can add blocks instead, do so
    if (m_core.get_current_blockchain_height() < m_core.get_target_blockchain_height())
    {
      const boost::unique_lock<boost::mutex> sync{m_sync_lock, boost::try_to_lock};
      if (sync.owns_lock())
      {
        if (m_block_queue.has_filled_span())
        {
          LOG_DEBUG_CC(context, "No other thread is adding blocks, resuming");
          MLOG_PEER_STATE("will try to add blocks next");
          set_sync_state(context, cryptonote_connection_context::state_standby);
          ++context.m_callback_request_count;
          m_p2p->request_callback(context);
          return true;
        }
      }
    }

page_done:
    if (context.m_last_response_height < context.m_remote_blockchain_height-1)
      return request_chain(false);
    else
    {
      CHECK_AND_ASSERT_MES(context.m_last_response_height == context.m_remote_blockchain_height-1
                           && context.needed_objects().empty()
                           && !context.m_requested_objects.size(), false, "request_missing_blocks final condition failed!"
                           << "\r\nm_last_response_height=" << context.m_last_response_height
                           << "\r\nm_remote_blockchain_height=" << context.m_remote_blockchain_height
                           << "\r\nremaining objects=" << context.needed_objects().size()
                           << "\r\nm_requested_objects.size()=" << context.m_requested_objects.size()
                           << "\r\non connection [" << epee::net_utils::print_connection_context_short(context)<< "]");

      if (standby_for_queued_blocks(m_core.get_current_blockchain_height()))
        return true;
      context.set_state_normal();
      if (context.m_remote_blockchain_height >= m_core.get_target_blockchain_height())
      {
        if (m_core.get_current_blockchain_height() >= m_core.get_target_blockchain_height())
          on_connection_synchronized();
      }
      else
      {
        MINFO(context << " we've reached this peer's blockchain height (theirs " << context.m_remote_blockchain_height << ", our target " << m_core.get_target_blockchain_height());
      }
    }
    return true;
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  bool t_cryptonote_protocol_handler<t_core>::on_connection_synchronized()
  {
    bool val_expected = false;
    uint64_t current_blockchain_height = m_core.get_current_blockchain_height();
    if(!m_core.is_within_compiled_block_hash_area(current_blockchain_height) && m_synchronized.compare_exchange_strong(val_expected, true))
    {
      if ((current_blockchain_height > m_sync_start_height) && (m_sync_spans_downloaded > 0))
      {
        uint64_t synced_blocks = current_blockchain_height - m_sync_start_height;
        // Report only after syncing an "interesting" number of blocks:
        if (synced_blocks > 20)
        {
          const boost::posix_time::ptime now = boost::posix_time::microsec_clock::universal_time();
          uint64_t synced_seconds = (now - m_sync_start_time).total_seconds();
          if (synced_seconds == 0)
          {
            synced_seconds = 1;
          }
          const float blocks_per_second = (1000 * synced_blocks / synced_seconds) / 1000.0f;
          MGINFO_YELLOW("Synced " << synced_blocks << " blocks in "
            << tools::get_human_readable_timespan(synced_seconds) << " (" << blocks_per_second << " blocks per second)");
        }
      }
      MGINFO_YELLOW(ENDL << "**********************************************************************" << ENDL
        << "You are now synchronized with the network. You may now start monero-wallet-cli." << ENDL
        << ENDL
        << "Use the \"help\" command to see the list of available commands." << ENDL
        << "**********************************************************************");
      m_sync_timer.pause();
      if (ELPP->vRegistry()->allowed(el::Level::Info, "sync-info"))
      {
        const uint64_t sync_time = m_sync_timer.value();
        const uint64_t add_time = m_add_timer.value();
        if (sync_time && add_time)
        {
          MCLOG_YELLOW(el::Level::Info, "sync-info", "Sync time: " << sync_time/1e9/60 << " min, idle time " <<
              (100.f * (1.0f - add_time / (float)sync_time)) << "%" << ", " <<
              (10 * m_sync_download_objects_size / 1024 / 1024) / 10.f << " + " <<
              (10 * m_sync_download_chain_size / 1024 / 1024) / 10.f << " MB downloaded, " <<
              100.0f * m_sync_old_spans_downloaded / m_sync_spans_downloaded << "% old spans, " <<
              100.0f * m_sync_bad_spans_downloaded / m_sync_spans_downloaded << "% bad spans");
        }
      }
      m_core.on_synchronized();
    }
    m_core.safesyncmode(true);
    m_p2p->clear_used_stripe_peers();

    // Only public peers can supply a txpool complement.
    val_expected = true;
    if (m_ask_for_txpool_complement.compare_exchange_strong(val_expected, false))
    {
      bool requested = false;
      m_p2p->for_each_connection([&](cryptonote_connection_context& context, nodetool::peerid_type peer_id, uint32_t support_flags)->bool
      {
        if (requested)
          return false;
        if (context.m_remote_address.get_zone() != epee::net_utils::zone::public_)
          return true;
        if (context.m_state != cryptonote_connection_context::state_normal)
        {
          MDEBUG(context << "not ready, ignoring");
          return true;
        }
        if (!request_txpool_complement(context))
        {
          MERROR(context << "Failed to request txpool complement");
          return true;
        }
        requested = true;
        return false;
      });
      if (!requested)
        m_ask_for_txpool_complement = true;
    }

    return true;
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  int t_cryptonote_protocol_handler<t_core>::handle_response_chain_entry(int command, NOTIFY_RESPONSE_CHAIN_ENTRY::request& arg, cryptonote_connection_context& context)
  {
    MLOG_P2P_MESSAGE("Received NOTIFY_RESPONSE_CHAIN_ENTRY: m_block_ids.size()=" << arg.m_block_ids.size()
      << ", m_start_height=" << arg.start_height << ", m_total_height=" << arg.total_height << ", expect height=" << context.m_expect_height);
    MLOG_PEER_STATE("received chain");

    if (context.m_expect_response != NOTIFY_RESPONSE_CHAIN_ENTRY::ID)
    {
      LOG_ERROR_CCONTEXT("Got NOTIFY_RESPONSE_CHAIN_ENTRY out of the blue, dropping connection");
      drop_connection(context, true, false);
      return LEVIN_ERROR_CONNECTION;
    }
    context.m_expect_response = 0;
    const bool refresh_for_next_span = context.m_refresh_for_next_span;
    context.m_refresh_for_next_span = false;
    if (arg.start_height + 1 > context.m_expect_height) // we expect an overlapping block
    {
      LOG_ERROR_CCONTEXT("Got NOTIFY_RESPONSE_CHAIN_ENTRY past expected height, dropping connection");
      drop_connection(context, true, false);
      return LEVIN_ERROR_CONNECTION;
    }

    context.m_last_request_time = boost::date_time::not_a_date_time;

    m_sync_download_chain_size += arg.m_block_ids.size() * sizeof(crypto::hash);

    if(!arg.m_block_ids.size())
    {
      LOG_ERROR_CCONTEXT("sent empty m_block_ids, dropping connection");
      drop_connection(context, true, false);
      return LEVIN_ERROR_CONNECTION;
    }
    if (arg.total_height < arg.m_block_ids.size() || arg.start_height > arg.total_height - arg.m_block_ids.size())
    {
      LOG_ERROR_CCONTEXT("sent invalid start/nblocks/height, dropping connection");
      drop_connection(context, true, false);
      return LEVIN_ERROR_CONNECTION;
    }
    if (!arg.m_block_weights.empty() && arg.m_block_weights.size() != arg.m_block_ids.size())
    {
      LOG_ERROR_CCONTEXT("sent invalid block weight array, dropping connection");
      drop_connection(context, true, false);
      return LEVIN_ERROR_CONNECTION;
    }
    MDEBUG(context << "first block hash " << arg.m_block_ids.front() << ", last " << arg.m_block_ids.back());

    if (arg.total_height >= CRYPTONOTE_MAX_BLOCK_NUMBER || arg.m_block_ids.size() > BLOCKS_IDS_SYNCHRONIZING_MAX_COUNT)
    {
      LOG_ERROR_CCONTEXT("sent wrong NOTIFY_RESPONSE_CHAIN_ENTRY, with total_height=" << arg.total_height << " and block_ids=" << arg.m_block_ids.size());
      drop_connection(context, false, false);
      return LEVIN_ERROR_CONNECTION;
    }
    if (arg.total_height < context.m_remote_blockchain_height)
    {
      MINFO(context << "Claims " << arg.total_height << ", claimed " << context.m_remote_blockchain_height << " before");
      hit_score(context, 1);
      if (context.m_score <= DROP_PEERS_ON_SCORE)
        return LEVIN_ERROR_CONNECTION;
    }
    context.m_remote_blockchain_height = arg.total_height;
    context.m_last_response_height = arg.start_height + arg.m_block_ids.size()-1;
    if(context.m_last_response_height > context.m_remote_blockchain_height)
    {
      LOG_ERROR_CCONTEXT("sent wrong NOTIFY_RESPONSE_CHAIN_ENTRY, with m_total_height=" << arg.total_height
                                                                         << ", m_start_height=" << arg.start_height
                                                                         << ", m_block_ids.size()=" << arg.m_block_ids.size());
      drop_connection(context, false, false);
      return LEVIN_ERROR_CONNECTION;
    }

    uint64_t n_use_blocks = m_core.prevalidate_block_hashes(arg.start_height, arg.m_block_ids, arg.m_block_weights);
    if (n_use_blocks == 0 || n_use_blocks + HASH_OF_HASHES_STEP <= arg.m_block_ids.size())
    {
      LOG_ERROR_CCONTEXT("Most blocks are invalid, dropping connection");
      drop_connection(context, true, false);
      return LEVIN_ERROR_CONNECTION;
    }

    context.m_expected_heights_start = arg.start_height;
    // we asked from the last known hash, or from our top block when there is none
    context.m_chain_entry_from_requested_hash = context.m_last_known_hash == crypto::null_hash
      ? arg.start_height + 1 == context.m_expect_height
      : arg.m_block_ids.front() == context.m_last_known_hash;

    context.m_next_needed_offset = 0;
    context.m_expected_heights.clear();
    context.m_expected_heights.reserve(arg.m_block_ids.size());
    uint64_t added = 0;
    std::unordered_set<crypto::hash> blocks_found;
    bool expect_unknown = false;
    for (size_t i = 0; i < arg.m_block_ids.size(); ++i)
    {
      if (!blocks_found.insert(arg.m_block_ids[i]).second)
      {
        LOG_ERROR_CCONTEXT("Duplicate blocks in chain entry response, dropping connection");
        drop_connection_with_score(context, 5, false);
        return LEVIN_ERROR_CONNECTION;
      }
      int where;
      const bool have_block = m_core.have_block_unlocked(arg.m_block_ids[i], &where);
      if (i == 0)
      {
        // our outgoing chainlist only has proven blocks (i.e. downloaded)
        if (!have_block && m_block_queue.have_height(arg.m_block_ids[i]) != arg.start_height)
        {
          LOG_ERROR_CCONTEXT("First block hash is unknown, dropping connection");
          drop_connection_with_score(context, 5, false);
          return LEVIN_ERROR_CONNECTION;
        }
        if (!have_block)
          expect_unknown = true;
      }
      if (0 < i)
      {
        // after the first, blocks may be known or unknown, but if they are known,
        // they should be at the same height if on the main chain
        if (have_block)
        {
          switch (where)
          {
            default:
            case HAVE_BLOCK_INVALID:
              LOG_ERROR_CCONTEXT("Block is invalid or known without known type, dropping connection");
              drop_connection(context, true, false);
              return LEVIN_ERROR_CONNECTION;
            case HAVE_BLOCK_MAIN_CHAIN:
              if (expect_unknown)
              {
                LOG_ERROR_CCONTEXT("Block is on the main chain, but we did not expect a known block, dropping connection");
                drop_connection_with_score(context, 5, false);
                return LEVIN_ERROR_CONNECTION;
              }
              if (m_core.get_block_id_by_height(arg.start_height + i) != arg.m_block_ids[i])
              {
                LOG_ERROR_CCONTEXT("Block is on the main chain, but not at the expected height, dropping connection");
                drop_connection_with_score(context, 5, false);
                return LEVIN_ERROR_CONNECTION;
              }
              break;
            case HAVE_BLOCK_ALT_CHAIN:
              if (expect_unknown)
              {
                LOG_ERROR_CCONTEXT("Block is on the main chain, but we did not expect a known block, dropping connection");
                drop_connection_with_score(context, 5, false);
                return LEVIN_ERROR_CONNECTION;
              }
              break;
          }
        }
        else
          expect_unknown = true;
      }
      context.m_expected_heights.push_back(arg.m_block_ids[i]);
      if (++added == n_use_blocks)
        break;
    }
    context.m_last_response_height -= arg.m_block_ids.size() - n_use_blocks;

    const bool force_next_span = refresh_for_next_span && should_download_next_span(context, true);
    // Preserve prior progress so a page downloaded by other peers does not cause a disconnect.
    const size_t previous_requested = context.m_num_requested;
    if (!request_missing_objects(context, force_next_span))
    {
      LOG_ERROR_CCONTEXT("Failed to request missing objects, dropping connection");
      drop_connection(context, false, false);
      return 1;
    }

    context.m_num_requested -= previous_requested;

    if (arg.total_height > m_core.get_target_blockchain_height())
      m_core.set_target_blockchain_height(arg.total_height);

    return 1;
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  bool t_cryptonote_protocol_handler<t_core>::relay_block(NOTIFY_NEW_FLUFFY_BLOCK::request& arg, cryptonote_connection_context& exclude_context)
  {
    // sort peers between fluffy ones and others
    std::vector<std::pair<epee::net_utils::zone, boost::uuids::uuid>> fluffyConnections;
    m_p2p->for_each_connection([&exclude_context, &fluffyConnections](connection_context& context, nodetool::peerid_type peer_id, uint32_t support_flags)
    {
      // peer_id also filters out connections before handshake
      if (peer_id && exclude_context.m_connection_id != context.m_connection_id && context.m_remote_address.get_zone() == epee::net_utils::zone::public_)
      {
        LOG_DEBUG_CC(context, "RELAYING FLUFFY BLOCK TO PEER");
        fluffyConnections.push_back({context.m_remote_address.get_zone(), context.m_connection_id});
      }
      return true;
    });

    // send fluffy ones first, we want to encourage people to run that
    if (!fluffyConnections.empty())
    {
      epee::levin::message_writer fluffyBlob{32 * 1024};
      epee::serialization::store_t_to_binary(arg, fluffyBlob.buffer);
      m_p2p->relay_notify_to_list(NOTIFY_NEW_FLUFFY_BLOCK::ID, std::move(fluffyBlob), std::move(fluffyConnections));
    }

    return true;
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  bool t_cryptonote_protocol_handler<t_core>::relay_transactions(NOTIFY_NEW_TRANSACTIONS::request& arg, std::vector<crypto::hash> &&tx_hashes, const boost::uuids::uuid& source, epee::net_utils::zone zone, relay_method tx_relay)
  {
    /* Push all outgoing transactions to this function. The behavior needs to
       identify how the transaction is going to be relayed, and then update the
       local mempool before doing the relay. The code was already updating the
       DB twice on received transactions - it is difficult to workaround this
       due to the internal design. */
    return m_p2p->send_txs(std::move(arg.txs), std::move(tx_hashes), zone, source, tx_relay) != epee::net_utils::zone::invalid;
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  bool t_cryptonote_protocol_handler<t_core>::request_txpool_complement(cryptonote_connection_context &context)
  {
    NOTIFY_GET_TXPOOL_COMPLEMENT::request r = {};
    if (!m_core.get_pool_transaction_hashes(r.hashes, false))
    {
      MERROR("Failed to get txpool hashes");
      return false;
    }

    shrink_to_fit_hashes_container(r.hashes, NOTIFY_GET_TXPOOL_COMPLEMENT::ID);

    MLOG_P2P_MESSAGE("-->>NOTIFY_GET_TXPOOL_COMPLEMENT: hashes.size()=" << r.hashes.size() );
    const bool sent = post_notify<NOTIFY_GET_TXPOOL_COMPLEMENT>(r, context);
    MLOG_PEER_STATE("requesting txpool complement");
    return sent;
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  void t_cryptonote_protocol_handler<t_core>::hit_score(cryptonote_connection_context &context, int32_t score)
  {
    if (score <= 0)
    {
      MERROR("Negative score hit");
      return;
    }
    context.m_score -= score;
    if (context.m_score <= DROP_PEERS_ON_SCORE)
      drop_connection_with_score(context, 5, false);
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  std::string t_cryptonote_protocol_handler<t_core>::get_peers_overview() const
  {
    std::stringstream ss;
    const boost::posix_time::ptime now = boost::posix_time::microsec_clock::universal_time();
    m_p2p->for_each_connection([&](const connection_context &ctx, nodetool::peerid_type peer_id, uint32_t support_flags) {
      const uint32_t stripe = tools::get_pruning_stripe(ctx.m_pruning_seed);
      char state_char = cryptonote::get_protocol_state_char(ctx.m_state);
      ss << stripe << state_char;
      if (ctx.m_last_request_time != boost::date_time::not_a_date_time)
        ss << (((now - ctx.m_last_request_time).total_microseconds() > IDLE_PEER_KICK_TIME) ? "!" : "?");
      ss << " ";
      return true;
    });
    return ss.str();
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  std::pair<uint32_t, uint32_t> t_cryptonote_protocol_handler<t_core>::get_next_needed_pruning_stripe() const
  {
    const uint64_t chain_height = m_core.get_current_blockchain_height();
    return get_needed_pruning_stripes(chain_height, m_block_queue.get_next_needed_height(chain_height));
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  std::pair<uint32_t, uint32_t> t_cryptonote_protocol_handler<t_core>::get_needed_pruning_stripes(uint64_t chain_height, uint64_t want_height) const
  {
    uint64_t blockchain_height = m_core.get_target_blockchain_height();
    // if we don't know the remote chain size yet, assume infinitely large so we get the right stripe if we're not near the tip
    if (blockchain_height == 0)
      blockchain_height = CRYPTONOTE_MAX_BLOCK_NUMBER;
    const uint32_t next_pruning_stripe = tools::get_pruning_stripe(want_height, blockchain_height, CRYPTONOTE_PRUNING_LOG_STRIPES);
    if (next_pruning_stripe == 0)
      return std::make_pair(0, 0);
    // if we already have a few peers on this stripe, but none on next one, try next one
    unsigned int n_next = 0, n_subsequent = 0, n_others = 0;
    const uint32_t subsequent_pruning_stripe = 1 + next_pruning_stripe % (1<<CRYPTONOTE_PRUNING_LOG_STRIPES);
    const uint64_t subsequent_height = want_height + (CRYPTONOTE_PRUNING_STRIPE_SIZE - want_height % CRYPTONOTE_PRUNING_STRIPE_SIZE);
    m_p2p->for_each_connection([&](const connection_context &context, nodetool::peerid_type peer_id, uint32_t support_flags) {
      if (context.m_remote_address.get_zone() == epee::net_utils::zone::public_
          && context.m_state >= cryptonote_connection_context::state_synchronizing
          && context.m_remote_blockchain_height > want_height)
      {
        if (context.m_pruning_seed == 0 || tools::get_pruning_stripe(context.m_pruning_seed) == next_pruning_stripe)
          ++n_next;
        else if (context.m_remote_blockchain_height > subsequent_height &&
                 tools::get_pruning_stripe(context.m_pruning_seed) == subsequent_pruning_stripe)
          ++n_subsequent;
        else
          ++n_others;
      }
      return true;
    });
    const unsigned int max_out_peers = get_max_out_peers(epee::net_utils::zone::public_);
    const bool use_next = (n_next > max_out_peers / 2 && n_subsequent <= 1) || (n_next > 2 && n_subsequent == 0);
    const uint32_t ret_stripe = use_next ? subsequent_pruning_stripe: next_pruning_stripe;
    MIDEBUG(const std::string po = get_peers_overview(), "get_next_needed_pruning_stripe: want height " << want_height << " (" <<
        chain_height << " from blockchain, " << want_height << " from block queue), stripe " <<
        next_pruning_stripe << " (" << n_next << "/" << max_out_peers << " on it and " << n_subsequent << " on " <<
        subsequent_pruning_stripe << ", " << n_others << " others) -> " << ret_stripe << " (+" <<
        (ret_stripe - next_pruning_stripe + (1 << CRYPTONOTE_PRUNING_LOG_STRIPES)) % (1 << CRYPTONOTE_PRUNING_LOG_STRIPES) <<
        "), current peers " << po);
    return std::make_pair(next_pruning_stripe, ret_stripe);
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  bool t_cryptonote_protocol_handler<t_core>::needs_new_sync_connections(epee::net_utils::zone zone) const
  {
    const uint64_t target = m_core.get_target_blockchain_height();
    const uint64_t height = m_core.get_current_blockchain_height();
    if (target && target <= height)
      return false;
    size_t n_out_peers = 0;
    m_p2p->for_each_connection([&](cryptonote_connection_context& ctx, nodetool::peerid_type peer_id, uint32_t support_flags)->bool{
      if (!ctx.m_is_income && ctx.m_remote_address.get_zone() == zone)
        ++n_out_peers;
      return true;
    });
    if (n_out_peers >= get_max_out_peers(zone))
      return false;
    return true;
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  bool t_cryptonote_protocol_handler<t_core>::is_busy_syncing()
  {
    const boost::unique_lock<boost::mutex> sync{m_sync_lock, boost::try_to_lock};
    return !sync.owns_lock();
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  void t_cryptonote_protocol_handler<t_core>::drop_connection_with_score(cryptonote_connection_context &context, unsigned score, bool flush_all_spans)
  {
    LOG_DEBUG_CC(context, "dropping connection id " << context.m_connection_id << " (pruning seed " <<
        epee::string_tools::to_string_hex(context.m_pruning_seed) <<
        "), score " << score << ", flush_all_spans " << flush_all_spans);

    if (score > 0)
      m_p2p->add_host_fail(context.m_remote_address, score);

    m_block_queue.flush_spans(context.m_connection_id, flush_all_spans);

    m_p2p->drop_connection(context);
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  void t_cryptonote_protocol_handler<t_core>::drop_connection(cryptonote_connection_context &context, bool add_fail, bool flush_all_spans)
  {
    return drop_connection_with_score(context, add_fail ? 1 : 0, flush_all_spans);
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  void t_cryptonote_protocol_handler<t_core>::drop_connection(const boost::uuids::uuid& id, bool add_fail)
  {
    m_block_queue.flush_spans(id, true);
    m_p2p->for_connection(id, [this, add_fail](cryptonote_connection_context& context, nodetool::peerid_type peer_id, uint32_t f)->bool{
      // This _could be_ outside of strand, so careful on actions
      drop_connection(context, add_fail, false);
      return true;
    });
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  void t_cryptonote_protocol_handler<t_core>::drop_connections(const epee::net_utils::network_address address)
  {
    MWARNING("dropping connections to " << address.str());

    m_p2p->add_host_fail(address, 5);

    std::vector<boost::uuids::uuid> drop;
    m_p2p->for_each_connection([&](const connection_context& cntxt, nodetool::peerid_type peer_id, uint32_t support_flags) {
      if (address.is_same_host(cntxt.m_remote_address))
        drop.push_back(cntxt.m_connection_id);
      return true;
    });
    for (const boost::uuids::uuid &id: drop)
    {
      m_block_queue.flush_spans(id, true);
      m_p2p->for_connection(id, [&](cryptonote_connection_context& context, nodetool::peerid_type peer_id, uint32_t f)->bool{
        // This _could be_ outside of strand, so careful on actions
        drop_connection(context, true, false);
        return true;
      });
    }
  }
  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  void t_cryptonote_protocol_handler<t_core>::on_connection_close(cryptonote_connection_context &context)
  {
    const auto is_public_peer = [](const connection_context& peer) {
      return peer.handshake_complete() && peer.m_remote_address.get_zone() == epee::net_utils::zone::public_;
    };
    uint64_t target = 0;
    bool has_public_peers = false;
    m_p2p->for_each_connection([&](const connection_context& peer, nodetool::peerid_type, uint32_t) {
      if (peer.m_connection_id != context.m_connection_id && is_public_peer(peer))
      {
        has_public_peers = true;
        target = std::max(target, peer.m_remote_blockchain_height);
      }
      return true;
    });
    const uint64_t previous_target = m_core.get_target_blockchain_height();
    const bool target_decreased = target < previous_target;
    if (target_decreased)
    {
      MINFO("Target height decreasing from " << previous_target << " to " << target);
      m_core.set_target_blockchain_height(target);
    }
    const bool public_peer_closed = is_public_peer(context);
    if (public_peer_closed && !has_public_peers && !m_stopping)
    {
      MCWARNING("global", "monerod has no public peers available for block sync");
      m_ask_for_txpool_complement = true;
    }
    if ((target_decreased || public_peer_closed) && target < m_core.get_current_blockchain_height() + 5)
      m_core.safesyncmode(true);

    m_block_queue.flush_spans(context.m_connection_id, false);
    if (m_request_manager.remove_peer(context.m_connection_id) && !m_stopping)
      this->fly_available_requests_in_queue();
    MLOG_PEER_STATE("closed");
  }

  //------------------------------------------------------------------------------------------------------------------------
  template<class t_core>
  void t_cryptonote_protocol_handler<t_core>::stop()
  {
    m_stopping = true;
    m_core.stop();
  }
} // namespace

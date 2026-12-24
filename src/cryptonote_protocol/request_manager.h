// Copyright (c) 2014-2025, The Monero Project
//
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are met:
//
// 1. Redistributions of source code must retain the above copyright notice,
// this list of
//    conditions and the following disclaimer.
//
// 2. Redistributions in binary form must reproduce the above copyright notice,
// this list
//    of conditions and the following disclaimer in the documentation and/or
//    other materials provided with the distribution.
//
// 3. Neither the name of the copyright holder nor the names of its contributors
// may be
//    used to endorse or promote products derived from this software without
//    specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
// AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
// IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
// ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE
// LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
// CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
// SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
// INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
// CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
// ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
// POSSIBILITY OF SUCH DAMAGE.

#ifndef CRYPTONOTE_PROTOCOL_REQUEST_MANAGER_H
#define CRYPTONOTE_PROTOCOL_REQUEST_MANAGER_H

#include "crypto/hash.h"
#include "txrequestqueue.h"

#include <atomic>
#include <boost/functional/hash.hpp>
#include <boost/multi_index/ranked_index.hpp>
#include <boost/uuid/uuid.hpp>
#include <boost/uuid/uuid_hash.hpp>
#include <cstdint>
#include <functional>
#include <limits>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <utility>

class request_manager {

private:
  using clock = tx_request::clock;
  const std::function<clock::time_point()> m_now;
  request_container m_requested_txs;
  mutable std::recursive_mutex m_mutex;

  const std::size_t m_max_in_flight;
  const int64_t m_request_timeout;
  const std::size_t m_max_queued_per_peer;
  const int64_t m_queued_timeout;

  // Keep failed sources separate from queued work so omissions free capacity.
  // Ranking by connection and time lets us count and evict in logarithmic time.
  struct omission
  {
    boost::uuids::uuid peer;
    crypto::hash hash;
    clock::time_point when;
  };
  using omitted_peer = member<omission, boost::uuids::uuid, &omission::peer>;
  using omitted_hash = member<omission, crypto::hash, &omission::hash>;
  multi_index_container<omission, indexed_by<
    hashed_unique<composite_key<omission, omitted_peer, omitted_hash>>,
    hashed_non_unique<omitted_hash>,
    boost::multi_index::ranked_non_unique<composite_key<omission, omitted_peer,
      member<omission, clock::time_point, &omission::when>>>
  >> m_omissions;

  request_manager(const request_manager &) = delete;
  request_manager &operator=(const request_manager &) = delete;
  request_manager(request_manager &&) noexcept = delete;
  request_manager &operator=(request_manager &&) = delete;

private:
  struct connection_statistics
  {
    std::atomic<uint64_t> cur_nonce = 0;
    uint64_t completed_rounds = 0;
    uint64_t missed_rounds = 0;
    // A round outlives its hashes if another source delivers them first.
    struct request_round
    {
      uint64_t first_nonce;
      clock::time_point sent;
    };
    std::optional<request_round> pending;
    std::atomic<size_t> in_flight_requests = 0;
    std::atomic<size_t> n_queued_requests = 0;
  };
  std::unordered_map<boost::uuids::uuid, connection_statistics> m_connection_stats;

public:
  struct tx_request_t
  {
    uint64_t nonce = 0;
    std::vector<crypto::hash> tx_hashes;
  };

  request_manager(const std::size_t max_in_flight,
      const int64_t request_timeout = P2P_DEFAULT_REQUEST_TIMEOUT,
      const std::size_t max_queued_per_peer = std::numeric_limits<std::size_t>::max(),
      const int64_t queued_timeout = std::numeric_limits<int64_t>::max(),
      std::function<clock::time_point()> now = [] { return clock::now(); })
    : m_now(std::move(now)),
      m_max_in_flight(max_in_flight),
      m_request_timeout(request_timeout),
      m_max_queued_per_peer(max_queued_per_peer),
      m_queued_timeout(queued_timeout)
    {};

  bool remove_peer(const boost::uuids::uuid &peer_id);

  // Requeue in-flight requests, preserving the peer's nonce and completed history.
  void cancel_peer_requests(const boost::uuids::uuid &peer_id);

  // Returns the set of peers to drop because they've missed too many requests
  std::unordered_set<boost::uuids::uuid> remove_stale_requests();

  // Queue announced hashes and return the batch eligible to send now.
  // is_income describes the candidate connection, including for backup requests.
  tx_request_t enqueue_requests(const std::vector<crypto::hash> &tx_hashes, const boost::uuids::uuid &id,
      bool allow_flight = true, bool is_income = false);

  // Remove all queued and in-flight requests for this transaction, returning whether any were found.
  bool remove_request(const crypto::hash &tx_hash);

  // Score a matching reply even if the hashes were already received elsewhere.
  // Return true only if there are requests marked for finish_processing_txs.
  bool start_processing_txs(const boost::uuids::uuid &peer_id, uint64_t nonce, std::size_t n_txs);

  // Remove remaining marked requests, returning true if any were removed.
  // Call on every exit after start_processing_txs succeeds.
  bool finish_processing_txs(const boost::uuids::uuid &peer_id, uint64_t nonce);

  // Apply the same scheduling rules when waking a connection with queued requests.
  tx_request_t fly_available_requests(const boost::uuids::uuid &peer_id, bool is_income = false);

private:
  // Removes a tx request that has already been found in the container
  // Returns the iterator pointing to the next elem in the container
  template<typename T, typename U>
  T erase_tx_request(T &it, U &container);

  // Called under m_mutex for a pending round. Returns true if the peer should be dropped.
  bool record_round(const boost::uuids::uuid &peer_id, connection_statistics &stats, bool timed_out);

  // Called under m_mutex with capacity on the candidate connection.
  void try_fly(const tx_request &request, tx_request_t &batch, bool is_income, clock::time_point now);

  void remember_omission(const tx_request &request, clock::time_point now);
};

#endif // CRYPTONOTE_PROTOCOL_REQUEST_MANAGER_H

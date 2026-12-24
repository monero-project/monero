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


#include "cryptonote_protocol/request_manager.h"
#include "cryptonote_protocol/txrequestqueue.h"
#include "misc_log_ex.h"
#include <boost/uuid/uuid_io.hpp>
#include <cstddef>
#include <cstdint>

bool request_manager::remove_peer(const boost::uuids::uuid &peer_id) {
  MINFO("Removing all requests for disconnected peer: " << peer_id);
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  const auto removed = get_requests_by_peer_id(m_requested_txs).erase(peer_id);
  if (removed) {
    MINFO("Removed " << removed << " requests for peer " << peer_id);
  }
  auto& by_time = m_omissions.get<2>();
  const auto omitted = by_time.equal_range(boost::make_tuple(peer_id));
  by_time.erase(omitted.first, omitted.second);
  m_connection_stats.erase(peer_id);
  return removed != 0;
}

void request_manager::cancel_peer_requests(const boost::uuids::uuid &peer_id) {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  auto& by_peer = get_requests_by_peer_id(m_requested_txs);
  auto range = by_peer.equal_range(peer_id);
  for (auto it = range.first; it != range.second; ++it) {
    if (!it->in_flight)
      continue;
    const bool r = by_peer.modify(it, [](tx_request &request) {
      request.nonce = 0;
      request.in_flight = false;
      request.processing = false;
      request.next_backup.reset();
    });
    CHECK_AND_ASSERT_MES_NO_RET(r, "Failed to cancel tx request");
  }

  const auto stats = m_connection_stats.find(peer_id);
  if (stats != m_connection_stats.end()) {
    stats->second.pending.reset();
    stats->second.in_flight_requests = 0;
  }
}

std::unordered_set<boost::uuids::uuid> request_manager::remove_stale_requests() {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  std::unordered_set<boost::uuids::uuid> drop_peers_out;
  size_t removed = 0;
  const auto now = m_now();
  for (auto it = m_omissions.begin(); it != m_omissions.end();) {
    if (std::chrono::duration_cast<std::chrono::milliseconds>(now - it->when).count() >= m_request_timeout)
      it = m_omissions.erase(it);
    else
      ++it;
  }
  // Score each connection once, even if all of its hashes have left the queue.
  for (auto& [peer_id, stats] : m_connection_stats) {
    if (!stats.pending)
      continue;
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - stats.pending->sent);
    if (elapsed.count() >= m_request_timeout && record_round(peer_id, stats, true))
      drop_peers_out.insert(peer_id);
  }
  for (auto it = m_requested_txs.begin(); it != m_requested_txs.end();) {
    // Stale means it's been in flight for longer than the allowed timeout
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - it->last_action_timestamp);
    // A request that waited too long to be sent is dropped; the peer is not at fault.
    if (!it->in_flight && elapsed.count() >= m_queued_timeout) {
      it = erase_tx_request(it, m_requested_txs);
      ++removed;
      continue;
    }
    if (it->processing || !it->in_flight || elapsed.count() < m_request_timeout) {
      ++it;
      continue;
    }

    MINFO("Removing stale request for tx " << it->tx_hash
          << " from peer " << it->peer_id
          << ", age: " << elapsed.count() << "ms");

    remember_omission(*it, now);
    it = erase_tx_request(it, m_requested_txs);
    ++removed;
  }

  MINFO("Cleaned up " << removed << " stale requests");
  return drop_peers_out;
}

void request_manager::remember_omission(const tx_request &request, clock::time_point now) {
  if (m_request_timeout <= 0)
    return;

  // Keep at most one response's worth of recent failures per connection.
  m_omissions.insert(omission{request.peer_id, request.tx_hash, now});
  auto& by_time = m_omissions.get<2>();
  const auto peer = boost::make_tuple(request.peer_id);
  if (by_time.count(peer) > m_max_in_flight)
    by_time.erase(by_time.lower_bound(peer));
}

void request_manager::try_fly(const tx_request &request, tx_request_t &batch, bool is_income, clock::time_point now) {
  if (request.in_flight)
    return;

  // Re-announcements wait in the ordinary queue without extending the delay.
  const auto omitted = m_omissions.find(boost::make_tuple(request.peer_id, request.tx_hash));
  if (omitted != m_omissions.end()) {
    if (std::chrono::duration_cast<std::chrono::milliseconds>(now - omitted->when).count() < m_request_timeout)
      return;
    m_omissions.erase(omitted);
  }

  // Give outbound peers the first chance at a backup. After that, try one
  // more source per interval even if all the offers are inbound.
  constexpr std::chrono::seconds stagger{5};
  constexpr std::size_t max_sources = std::chrono::milliseconds{P2P_DEFAULT_REQUEST_TIMEOUT} / stagger;
  auto& by_tx = get_requests_by_tx_and_flight(m_requested_txs);
  const auto range = by_tx.equal_range(boost::make_tuple(request.tx_hash, true));
  std::size_t active = 0;
  for (auto it = range.first; it != range.second; ++it) {
    ++active;
    if (it->processing || active >= max_sources)
      return;
    const auto first_backup = it->last_action_timestamp + (is_income ? 2 * stagger : stagger);
    if (now < it->next_backup.value_or(first_backup))
      return;
  }

  std::optional<clock::time_point> next_backup;
  if (active) {
    // Keep the stagger even if the latest source disconnects or omits the
    // transaction. Each outstanding request keeps its own timeout.
    next_backup = now + stagger;
    for (auto it = range.first; it != range.second; ++it) {
      const bool updated = by_tx.modify(it, [next_backup](tx_request &other) { other.next_backup = next_backup; });
      CHECK_AND_ASSERT_MES_NO_RET(updated, "Failed to update tx request delay");
    }
  }

  auto& stats = m_connection_stats.at(request.peer_id);
  if (batch.tx_hashes.empty()) {
    // Only nonempty batches consume a nonce, so every nonce in the round
    // corresponds to a request even after its last hash leaves the queue.
    if (++stats.cur_nonce == 0)
      ++stats.cur_nonce;
    batch.nonce = stats.cur_nonce;
    if (!stats.pending)
      stats.pending = {batch.nonce, now};
  }
  const bool sent = by_tx.modify(by_tx.iterator_to(request), [&](tx_request &tx) {
    tx.fly(batch.nonce, now, next_backup);
  });
  CHECK_AND_ASSERT_MES_NO_RET(sent, "Failed to fly tx request");
  ++stats.in_flight_requests;
  batch.tx_hashes.push_back(request.tx_hash);
  MINFO("Requesting from peer: " << request.peer_id << " the transaction: " << request.tx_hash);
}

request_manager::tx_request_t request_manager::enqueue_requests(const std::vector<crypto::hash> &tx_hashes,
    const boost::uuids::uuid &peer_id, const bool allow_flight, const bool is_income) {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);

  tx_request_t tx_req;
  auto &stats = m_connection_stats[peer_id];
  auto& by_peer_and_tx = get_requests_by_peer_and_tx(m_requested_txs);
  const auto now = m_now();
  for (const auto &tx_hash : tx_hashes)
  {
    auto it = by_peer_and_tx.find(boost::make_tuple(peer_id, tx_hash));
    if (it == by_peer_and_tx.end()) {
      if (stats.n_queued_requests >= m_max_queued_per_peer) {
        MDEBUG("Not requesting tx " << tx_hash << " from peer "
              << peer_id << ", queue full");
        continue;
      }
      it = by_peer_and_tx.emplace(peer_id, tx_hash, now).first;
      ++stats.n_queued_requests;
    }

    if (allow_flight && stats.in_flight_requests < m_max_in_flight)
      try_fly(*it, tx_req, is_income, now);
  }

  return tx_req;
}

request_manager::tx_request_t request_manager::fly_available_requests(const boost::uuids::uuid &peer_id, const bool is_income) {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);

  tx_request_t tx_req;
  const auto now = m_now();
  const auto& stats = m_connection_stats[peer_id];
  auto& by_peer = get_requests_by_peer_id(m_requested_txs);
  auto range = by_peer.equal_range(peer_id);
  for (auto it = range.first; it != range.second; ++it)
  {
    if (stats.in_flight_requests >= m_max_in_flight)
      break;
    try_fly(*it, tx_req, is_income, now);
  }
  return tx_req;
}

template<typename T, typename U>
T request_manager::erase_tx_request(T &it, U &container) {
  CHECK_AND_ASSERT_MES(it != container.end(), container.end(), "Expected found tx request");
  const boost::uuids::uuid &peer_id = it->peer_id;
  if (it->in_flight && m_connection_stats[peer_id].in_flight_requests > 0)
  {
    --m_connection_stats[peer_id].in_flight_requests;
    MINFO("Decremented in_flight_requests count for peer: " << peer_id << ", current in_flight_requests: " << m_connection_stats[peer_id].in_flight_requests);
  }
  --m_connection_stats[peer_id].n_queued_requests;
  return container.erase(it);
}

bool request_manager::remove_request(const crypto::hash &tx_hash) {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  m_omissions.get<1>().erase(tx_hash);

  auto& by_tx = get_requests_by_tx_and_flight(m_requested_txs);
  bool removed = false;
  for (const bool in_flight : {false, true}) {
    auto range = by_tx.equal_range(boost::make_tuple(tx_hash, in_flight));
    for (auto it = range.first; it != range.second;) {
      MDEBUG("Removing tx request " << it->tx_hash << " for peer " << it->peer_id);
      it = erase_tx_request(it, by_tx);
      removed = true;
    }
  }
  return removed;
}

bool request_manager::start_processing_txs(const boost::uuids::uuid &peer_id, const uint64_t nonce, const std::size_t n_txs) {
  // Any txs we requested are expected to have nonce >0
  if (nonce == 0)
    return false;
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  const auto peer = m_connection_stats.find(peer_id);
  if (peer == m_connection_stats.end())
    return false;
  auto& stats = peer->second;
  // Compare distances from the latest nonce so the range works across wraparound.
  const uint64_t issued = stats.cur_nonce;
  const bool in_round = stats.pending && issued - nonce <= issued - stats.pending->first_nonce;
  auto& by_peer_and_nonce = get_requests_by_peer_and_nonce(m_requested_txs);
  auto range = by_peer_and_nonce.equal_range(boost::make_tuple(peer_id, nonce));
  const bool processing = range.first != range.second;
  if (!in_round && !processing)
    return false;

  CHECK_AND_ASSERT_MES(n_txs <= m_max_in_flight, false, "Too many txs in response");
  MINFO("Processing " << n_txs << " txs received from peer " << peer_id
      << " (nonce=" << nonce << ")");

  const auto now = m_now();
  for (auto it = range.first; it != range.second; ++it) {
    const bool r = by_peer_and_nonce.modify(it, [now](tx_request &request) { request.start_processing(now); });
    CHECK_AND_ASSERT_MES(r, false, "Failed to mark tx request as processing");
  }
  if (in_round)
    record_round(peer_id, stats, false);
  return processing;
}

bool request_manager::finish_processing_txs(const boost::uuids::uuid &peer_id, const uint64_t nonce) {
  if (nonce == 0)
    return false;
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  auto& by_peer_and_nonce = get_requests_by_peer_and_nonce(m_requested_txs);
  auto range = by_peer_and_nonce.equal_range(boost::make_tuple(peer_id, nonce));
  bool req_removed = false;
  const auto now = m_now();
  for (auto it = range.first; it != range.second;) {
    if (!it->processing) {
      ++it;
      continue;
    }
    MDEBUG("Removing unanswered tx request " << it->tx_hash << " only for peer " << peer_id);
    remember_omission(*it, now);
    it = erase_tx_request(it, by_peer_and_nonce);
    req_removed = true;
  }
  return req_removed;
}

bool request_manager::record_round(const boost::uuids::uuid &peer_id, connection_statistics &stats, bool timed_out) {
  // The first reply or timeout settles all requests already sent on this connection.
  stats.pending.reset();
  ++stats.completed_rounds;
  if (!timed_out)
    return false;
  ++stats.missed_rounds;
  if (stats.completed_rounds < P2P_MIN_SAMPLE_SIZE_FOR_DROPPING)
    return false;

  const uint64_t percent = (stats.missed_rounds * 100) / stats.completed_rounds;
  MINFO("Peer " << peer_id
        << " has missed " << stats.missed_rounds << " out of " << stats.completed_rounds
        << " tx request rounds (" << percent << "%)");
  return percent > P2P_REQUEST_FAILURE_THRESHOLD_PERCENTAGE;
}

// Copyright (c) 2017-2024, The Monero Project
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

#include <algorithm>
#include <iterator>
#include <vector>
#include <unordered_map>
#include <boost/uuid/nil_generator.hpp>
#include <boost/uuid/uuid_io.hpp>
#include <boost/uuid/uuid_hash.hpp>
#include "string_tools.h"
#include "cryptonote_config.h"
#include "cryptonote_protocol_defs.h"
#include "common/pruning.h"
#include "block_queue.h"

#undef MONERO_DEFAULT_LOG_CATEGORY
#define MONERO_DEFAULT_LOG_CATEGORY "cn.block_queue"

namespace cryptonote
{

void block_queue::add_blocks(uint64_t height, std::vector<cryptonote::block_complete_entry> bcel, std::vector<crypto::hash> hashes, const boost::uuids::uuid &connection_id, const epee::net_utils::network_address &addr, float rate, size_t size, uint64_t sync_size, const crypto::hash &parent)
{
  CHECK_AND_ASSERT_THROW_MES(!bcel.empty() && bcel.size() == hashes.size(), "Invalid filled span hashes");
  boost::unique_lock<boost::recursive_mutex> lock(mutex);
  const auto same_block = [](const block_complete_entry &a, const block_complete_entry &b) {
    const auto same_tx = [](const tx_blob_entry &x, const tx_blob_entry &y) {
      return x.prunable_hash == y.prunable_hash && x.blob == y.blob;
    };
    return a.pruned == b.pruned && a.block_weight == b.block_weight && a.block == b.block &&
        std::equal(a.txs.begin(), a.txs.end(), b.txs.begin(), b.txs.end(), same_tx);
  };
  bool duplicate = false;
  for (auto i = blocks.lower_bound(height); i != blocks.end() && i->start_block_height - height < hashes.size(); )
  {
    const auto existing = i++;
    const size_t offset = existing->start_block_height - height;
    // A partial or competing reply leaves the owner's request in flight.
    if (existing->blocks.empty() && existing->nblocks <= hashes.size() - offset &&
        std::equal(existing->hashes.begin(), existing->hashes.end(), hashes.begin() + offset))
      erase_block(existing);
    else if (offset == 0 && existing->hashes == hashes && existing->parent == parent &&
        std::equal(existing->blocks.begin(), existing->blocks.end(), bcel.begin(), bcel.end(), same_block))
      duplicate = true;
  }
  if (duplicate)
    return;
  span s(height, std::move(bcel), connection_id, addr, rate, size, sync_size);
  s.parent = parent;
  s.hashes = std::move(hashes);
  insert_span(std::move(s));
}

bool block_queue::add_blocks(uint64_t height, uint64_t nblocks, const boost::uuids::uuid &connection_id, const epee::net_utils::network_address &addr, boost::posix_time::ptime time)
{
  CHECK_AND_ASSERT_THROW_MES(nblocks > 0, "Empty span");
  boost::unique_lock<boost::recursive_mutex> lock(mutex);
  if (blocks.find(height) != blocks.end())
    return false;
  blocks.emplace(height, nblocks, connection_id, addr, time);
  return true;
}

void block_queue::flush_spans(const boost::uuids::uuid &connection_id, bool all)
{
  boost::unique_lock<boost::recursive_mutex> lock(mutex);
  block_map::iterator i = blocks.begin();
  while (i != blocks.end())
  {
    block_map::iterator j = i++;
    if (j->connection_id == connection_id && (all || j->blocks.size() == 0))
    {
      erase_block(j);
    }
  }
}

void block_queue::insert_span(span s)
{
  const span &added = *blocks.insert(std::move(s));
  for (std::size_t i = 0; i < added.hashes.size(); ++i)
  {
    requested_hashes.emplace(added.hashes[i], added.start_block_height + i);
    if (!added.blocks.empty())
      have_blocks.emplace(added.hashes[i], added.start_block_height + i);
  }
}

void block_queue::erase_block(block_map::iterator j)
{
  MDEBUG("Erasing span starting from block " << j->start_block_height);
  CHECK_AND_ASSERT_THROW_MES(j != blocks.end(), "Invalid iterator");
  // Overlapping spans can share a hash. Erase one occurrence for this span.
  for (std::size_t i = 0; i < j->hashes.size(); ++i)
  {
    const uint64_t height = j->start_block_height + i;
    const auto requested = requested_hashes.find({j->hashes[i], height});
    if (requested != requested_hashes.end())
      requested_hashes.erase(requested);
    if (!j->blocks.empty())
    {
      const auto entries = have_blocks.equal_range(j->hashes[i]);
      const auto found = std::find_if(entries.first, entries.second, [height](const auto &entry) { return entry.second == height; });
      if (found != entries.second)
        have_blocks.erase(found);
    }
  }
  blocks.erase(j);
}

void block_queue::flush_stale_spans(const std::set<boost::uuids::uuid> &stale_connections)
{
  if (stale_connections.empty())
    return;

  boost::unique_lock<boost::recursive_mutex> lock(mutex);
  block_map::iterator i = blocks.begin();
  while (i != blocks.end())
  {
    block_map::iterator j = i++;
    if (j->blocks.empty() && stale_connections.find(j->connection_id) != stale_connections.end())
    {
      erase_block(j);
    }
  }
}

bool block_queue::remove_span(uint64_t start_block_height)
{
  boost::unique_lock<boost::recursive_mutex> lock(mutex);
  const auto range = blocks.equal_range(start_block_height);
  if (range.first == range.second || std::next(range.first) != range.second)
    return false;
  erase_block(range.first);
  return true;
}

void block_queue::remove_span(uint64_t height, const boost::uuids::uuid &connection_id, const std::vector<crypto::hash> &hashes, size_t accepted)
{
  CHECK_AND_ASSERT_THROW_MES(!hashes.empty() && accepted <= hashes.size(), "Invalid filled span hashes");
  boost::unique_lock<boost::recursive_mutex> lock(mutex);
  // An accepted block also completes any reservation ending at that block.
  for (auto i = blocks.begin(); accepted && i != blocks.end() && i->start_block_height < height + accepted; )
  {
    const auto pending = i++;
    if (!pending->blocks.empty() || pending->hashes.empty())
      continue;
    const uint64_t last = pending->start_block_height + pending->hashes.size() - 1;
    if (last >= height && last - height < accepted && pending->hashes.back() == hashes[last - height])
      erase_block(pending);
  }
  const auto range = blocks.equal_range(height);
  for (auto i = range.first; i != range.second; ++i)
  {
    if (i->connection_id == connection_id && !i->blocks.empty() && i->hashes.back() == hashes.back())
    {
      erase_block(i);
      return;
    }
  }
}

uint64_t block_queue::get_max_block_height() const
{
  boost::unique_lock<boost::recursive_mutex> lock(mutex);
  uint64_t height = 0;
  for (const auto &span: blocks)
  {
    const uint64_t h = span.start_block_height + span.nblocks - 1;
    if (h > height)
      height = h;
  }
  return height;
}

uint64_t block_queue::get_next_needed_height(uint64_t blockchain_height) const
{
  boost::unique_lock<boost::recursive_mutex> lock(mutex);
  if (blocks.empty())
  {
    MDEBUG("Span queue is empty");
    return blockchain_height;
  }

  uint64_t covered_until = blockchain_height;

  for (const auto &span: blocks)
  {
    // Ignore spans entirely below current chain height
    const uint64_t span_end = span.start_block_height + span.nblocks - 1;
    if (span_end < blockchain_height)
      continue;

    // If this span starts after what we already have/scheduled, we found the first gap
    if (span.start_block_height > covered_until)
    {
      MDEBUG("Found gap in the span queue from " << covered_until << " to " << span.start_block_height);
      return covered_until;
    }

    // This span overlaps or is adjacent; extend coverage regardless of filled/scheduled
    if (span.start_block_height <= covered_until)
      covered_until = std::max(covered_until, span.start_block_height + span.nblocks);
  }

  return covered_until;
}

uint64_t block_queue::get_front_height_if_any_filled() const
{
  boost::unique_lock<boost::recursive_mutex> lock(mutex);
  return have_blocks.empty() ? 0 : blocks.begin()->start_block_height;
}

std::string block_queue::get_overview(uint64_t blockchain_height) const
{
  boost::unique_lock<boost::recursive_mutex> lock(mutex);
  if (blocks.empty())
    return "[]";
  block_map::const_iterator i = blocks.begin();
  std::string s = std::string("[");
  uint64_t expected = blockchain_height;
  while (i != blocks.end())
  {
    if (expected > i->start_block_height)
    {
      s += "<";
    }
    else
    {
      if (expected < i->start_block_height)
        s += std::string(std::max((uint64_t)1, (i->start_block_height - expected) / (i->nblocks ? i->nblocks : 1)), '_');
      s += i->blocks.empty() ? "." : i->start_block_height == blockchain_height ? "m" : "o";
      expected = i->start_block_height + i->nblocks;
    }
    ++i;
  }
  s += "]";
  return s;
}

bool block_queue::requested_internal(const crypto::hash &hash, uint64_t height) const
{
  return requested_hashes.find({hash, height}) != requested_hashes.end();
}

bool block_queue::requested(const crypto::hash &hash, uint64_t height) const
{
  boost::unique_lock<boost::recursive_mutex> lock(mutex);
  return requested_internal(hash, height);
}

size_t block_queue::requested_prefix(epee::span<const crypto::hash> hashes, uint64_t height) const
{
  boost::unique_lock<boost::recursive_mutex> lock(mutex);
  size_t count = 0;
  while (count < hashes.size() && requested_internal(hashes[count], height + count))
    ++count;
  return count;
}

bool block_queue::have(const crypto::hash &hash) const
{
  boost::unique_lock<boost::recursive_mutex> lock(mutex);
  return have_blocks.find(hash) != have_blocks.end();
}

std::uint64_t block_queue::have_height(const crypto::hash &hash) const
{
  boost::unique_lock<boost::recursive_mutex> lock(mutex);
  const auto elem = have_blocks.find(hash);
  if (elem == have_blocks.end())
    return std::numeric_limits<std::uint64_t>::max();
  return elem->second;
}


std::pair<uint64_t, uint64_t> block_queue::reserve_span(uint64_t first_block_height, uint64_t max_blocks, const boost::uuids::uuid &connection_id, const epee::net_utils::network_address &addr, bool sync_pruned_blocks, uint32_t local_pruning_seed, uint32_t pruning_seed, uint64_t blockchain_height, epee::span<const crypto::hash> block_hashes, boost::posix_time::ptime time, boost::optional<download_limit> limit, boost::optional<crypto::hash> first_parent)
{
  boost::unique_lock<boost::recursive_mutex> lock(mutex);

  MDEBUG("reserve_span: first_block_height " << first_block_height
      << ", max " << max_blocks << ", peer seed " << epee::string_tools::to_string_hex(pruning_seed) << ", blockchain_height " <<
      blockchain_height << ", block hashes size " << block_hashes.size() << ", local seed " << epee::string_tools::to_string_hex(local_pruning_seed)
      << ", sync_pruned_blocks " << sync_pruned_blocks);
  if (first_block_height == 0 || max_blocks == 0 || block_hashes.empty() ||
      block_hashes.size() > std::numeric_limits<uint64_t>::max() - first_block_height)
    return std::make_pair(0, 0);

  // skip everything we've already requested
  uint64_t span_start_height = first_block_height + requested_prefix(block_hashes, first_block_height);

  // The caller has already checked the local cutoff. Only the peer's availability depends on its height.
  const auto request_pruned = [sync_pruned_blocks, local_pruning_seed](uint64_t height) {
    return sync_pruned_blocks && !tools::has_unpruned_block(height, CRYPTONOTE_MAX_BLOCK_NUMBER, local_pruning_seed);
  };
  if (!request_pruned(span_start_height))
  {
    const uint64_t next_unpruned_height = tools::get_next_unpruned_block_height(span_start_height, blockchain_height, pruning_seed);
    MDEBUG("reserve_span: next_unpruned_height " << next_unpruned_height << " from " << span_start_height << " and seed "
        << epee::string_tools::to_string_hex(pruning_seed) << ", limit " << span_start_height + CRYPTONOTE_PRUNING_STRIPE_SIZE);
    if (next_unpruned_height > span_start_height && next_unpruned_height < span_start_height + CRYPTONOTE_PRUNING_STRIPE_SIZE)
    {
      MDEBUG("We can download from next span: ideal height " << span_start_height << ", next unpruned height " << next_unpruned_height <<
          "(+" << next_unpruned_height - span_start_height << "), current seed " << pruning_seed);
      auto stripe = block_hashes;
      stripe.remove_prefix(next_unpruned_height - first_block_height);
      span_start_height = next_unpruned_height + requested_prefix(stripe, next_unpruned_height);
    }
  }
  MDEBUG("span_start_height: " <<span_start_height);
  if (span_start_height - first_block_height >= block_hashes.size())
  {
    MDEBUG("Out of hashes, cannot reserve");
    return std::make_pair(0, 0);
  }

  if (limit && span_start_height != limit->chain_height)
  {
    // A full queue can still accept an earlier span that connects to a known parent.
    if (span_start_height != first_block_height || !limit->first_block_connects ||
        (!blocks.empty() && blocks.begin()->start_block_height < limit->chain_height))
      return std::make_pair(0, 0);
    if (span_start_height > limit->chain_height)
    {
      const uint64_t end = get_front_height_if_any_filled();
      if (end <= span_start_height)
        return std::make_pair(0, 0);
      max_blocks = std::min(max_blocks, end - span_start_height);
    }
  }

  uint64_t span_length = 0;
  std::vector<crypto::hash> hashes;
  const bool first_is_pruned = request_pruned(span_start_height);
  auto i = block_hashes.begin() + (span_start_height - first_block_height);
  while (i != block_hashes.end() && span_length < max_blocks && !requested_internal(*i, span_start_height + span_length) &&
      (first_is_pruned || tools::has_unpruned_block(span_start_height + span_length, blockchain_height, pruning_seed)))
  {
    // A request cannot mix pruned and full blocks.
    if (request_pruned(span_start_height + span_length) != first_is_pruned)
    {
      MDEBUG("Stopping at " << span_start_height + span_length << " for peer on stripe " << tools::get_pruning_stripe(pruning_seed) << " as we need full data for " << tools::get_pruning_stripe(local_pruning_seed));
      break;
    }
    hashes.push_back(*i);
    ++i;
    ++span_length;
  }
  if (span_length == 0)
  {
    MDEBUG("span_length 0, cannot reserve");
    return std::make_pair(0, 0);
  }
  span scheduled(span_start_height, span_length, connection_id, addr, time);
  const uint64_t offset = span_start_height - first_block_height;
  scheduled.parent = offset ? block_hashes[offset - 1] : first_parent.value_or(crypto::null_hash);
  scheduled.hashes = std::move(hashes);
  if (blocks.find(span_start_height) != blocks.end())
  {
    MDEBUG("Span already starts at height " << span_start_height << ", cannot reserve");
    return std::make_pair(0, 0);
  }
  insert_span(std::move(scheduled));
  MDEBUG("Reserving span " << span_start_height << " - " << (span_start_height + span_length - 1) << " for " << connection_id);
  return std::make_pair(span_start_height, span_length);
}

block_queue::block_map::const_iterator block_queue::find_span(uint64_t height) const
{
  auto span = blocks.end();
  auto first_filled = blocks.end();
  for (auto i = blocks.begin(); i != blocks.end() && i->start_block_height <= height; ++i)
  {
    if (first_filled == blocks.end() && !i->blocks.empty())
      first_filled = i;
    if (height - i->start_block_height < i->nblocks)
    {
      if (!i->blocks.empty())
      {
        span = i;
        break;
      }
      if (span == blocks.end() || i->start_block_height != span->start_block_height || i->nblocks > span->nblocks)
        span = i;
    }
  }
  if (first_filled != blocks.end())
  {
    const auto ancestor = find_ancestor(first_filled);
    if (ancestor != first_filled)
      return ancestor;
  }
  return span;
}

block_queue::block_map::const_iterator block_queue::find_ancestor(block_map::const_iterator child, std::vector<crypto::hash> *ancestor_hashes) const
{
  // Follow reservations that must finish before the filled span can be added.
  for (auto i = child; i != blocks.begin() && child->start_block_height && child->parent != crypto::null_hash &&
      requested_internal(child->parent, child->start_block_height - 1); )
  {
    --i;
    if (i->start_block_height >= child->start_block_height)
      continue;
    const uint64_t offset = child->start_block_height - i->start_block_height - 1;
    if (offset < i->hashes.size() && i->hashes[offset] == child->parent)
    {
      if (ancestor_hashes)
        std::reverse_copy(i->hashes.begin(), i->hashes.begin() + offset + 1, std::back_inserter(*ancestor_hashes));
      child = i;
    }
  }
  if (ancestor_hashes)
  {
    if (child->blocks.empty())
      std::reverse(ancestor_hashes->begin(), ancestor_hashes->end());
    else
      ancestor_hashes->clear();
  }
  return child;
}

boost::optional<block_queue::scheduled_span> block_queue::get_next_span_if_scheduled(uint64_t height, uint64_t anchor_height, const crypto::hash *anchor, std::vector<crypto::hash> *ancestor_hashes) const
{
  boost::unique_lock<boost::recursive_mutex> lock(mutex);
  if (ancestor_hashes)
    ancestor_hashes->clear();
  if (anchor && have_blocks.find(*anchor) != have_blocks.end())
  {
    for (auto i = blocks.begin(); i != blocks.end() && i->start_block_height <= anchor_height; ++i)
    {
      const uint64_t pos = anchor_height - i->start_block_height;
      if (!i->blocks.empty() && pos < i->hashes.size() && i->hashes[pos] == *anchor)
      {
        const auto ancestor = find_ancestor(i, ancestor_hashes);
        if (ancestor->blocks.empty())
          return scheduled_span(*ancestor);
      }
    }
  }
  auto i = find_span(height);
  if (i == blocks.end())
  {
    i = blocks.begin();
    if (i != blocks.end() && i->start_block_height > height)
    {
      const auto filled = std::find_if(i, blocks.end(), [](const span &s) { return !s.blocks.empty(); });
      if (filled != blocks.end())
      {
        const auto ancestor = find_ancestor(filled);
        if (ancestor != filled)
          i = ancestor;
      }
    }
  }
  if (i == blocks.end() || !i->blocks.empty())
    return boost::none;
  return scheduled_span(*i);
}

boost::optional<block_queue::scheduled_span> block_queue::get_span_request(uint64_t height, epee::span<const crypto::hash> hashes, bool allow_fork, size_t &count) const
{
  boost::unique_lock<boost::recursive_mutex> lock(mutex);
  count = 0;
  if (hashes.empty())
    return boost::none;
  auto best = blocks.end();
  std::pair<bool, size_t> best_match{false, 0};
  const auto next = blocks.upper_bound(height);
  for (auto i = blocks.begin(); i != next; ++i)
  {
    const uint64_t pos = height - i->start_block_height;
    if (!i->blocks.empty() || pos >= i->hashes.size())
      continue;
    const size_t limit = std::min(hashes.size(), i->hashes.size() - size_t(pos));
    const size_t common = std::mismatch(hashes.begin(), hashes.begin() + limit, i->hashes.begin() + pos).first - hashes.begin();
    const auto match = std::make_pair(common != 0, common ? common : limit);
    if ((common || allow_fork) && match > best_match)
    {
      best = i;
      best_match = match;
    }
  }
  if (best == blocks.end())
    return boost::none;

  count = unfilled_prefix({hashes.data(), best_match.second});
  if (!count)
    return boost::none;
  return scheduled_span(*best);
}

size_t block_queue::unfilled_prefix(epee::span<const crypto::hash> hashes) const
{
  size_t count = 0;
  while (count < hashes.size() && have_blocks.find(hashes[count]) == have_blocks.end())
    ++count;
  return count;
}

block_queue::block_map::const_iterator block_queue::find_request(const scheduled_span &scheduled) const
{
  const auto range = blocks.equal_range(scheduled.start_block_height);
  for (auto i = range.first; i != range.second; ++i)
    if (i->blocks.empty() && i->connection_id == scheduled.connection_id && i->nblocks == scheduled.nblocks && i->time == scheduled.time)
      return i;
  return blocks.end();
}

block_queue::scheduled_span block_queue::get_last_request(const scheduled_span &scheduled, uint64_t height, const crypto::hash *hash) const
{
  boost::unique_lock<boost::recursive_mutex> lock(mutex);
  const uint64_t offset = height - scheduled.start_block_height;
  if (height < scheduled.start_block_height || offset >= scheduled.nblocks)
    return scheduled;
  if (!hash)
  {
    // The peer's page can omit this height. Use the scheduled block's hash then.
    const auto owner = find_request(scheduled);
    if (owner == blocks.end() || offset >= owner->hashes.size())
      return scheduled;
    hash = &owner->hashes[offset];
  }
  auto latest = blocks.end();
  for (auto i = blocks.begin(); i != blocks.end() && i->start_block_height <= height; ++i)
  {
    const uint64_t pos = height - i->start_block_height;
    if (!i->blocks.empty() || pos >= i->hashes.size() || (latest != blocks.end() && i->time < latest->time))
      continue;
    if (*hash == i->hashes[pos])
      latest = i;
  }
  return latest == blocks.end() ? scheduled : scheduled_span(*latest);
}

bool block_queue::claim_span(const scheduled_span &scheduled, const scheduled_span &last_request, uint64_t height, const std::vector<crypto::hash> &hashes, const crypto::hash &parent, const boost::uuids::uuid &connection_id, const epee::net_utils::network_address &addr, bool match_hashes)
{
  boost::unique_lock<boost::recursive_mutex> lock(mutex);
  if (hashes.empty() || height < scheduled.start_block_height)
    return false;
  const uint64_t offset = height - scheduled.start_block_height;
  if (offset >= scheduled.nblocks || hashes.size() > scheduled.nblocks - offset)
    return false;
  const auto owner = find_request(scheduled);
  if (owner == blocks.end() || unfilled_prefix(epee::to_span(hashes)) != hashes.size())
    return false;
  if (match_hashes)
  {
    if (offset >= owner->hashes.size() || hashes.size() > owner->hashes.size() - offset ||
        !std::equal(hashes.begin(), hashes.end(), owner->hashes.begin() + offset))
      return false;
    const auto &expected_parent = offset ? owner->hashes[offset - 1] : owner->parent;
    if (expected_parent != crypto::null_hash && expected_parent != parent)
      return false;
  }
  const auto target = blocks.equal_range(height);
  for (auto i = target.first; i != target.second; ++i)
    if (i->blocks.empty() && i->connection_id == connection_id)
      return false;

  const auto now = boost::posix_time::microsec_clock::universal_time();
  const auto current = get_last_request(scheduled, height, &hashes.front());
  if (now <= current.time || current.time != last_request.time || current.connection_id != last_request.connection_id)
    return false;
  span retry(height, hashes.size(), connection_id, addr, now);
  retry.parent = parent;
  retry.hashes = hashes;
  insert_span(std::move(retry));
  return true;
}

boost::optional<block_queue::span> block_queue::get_next_span(const std::unordered_set<crypto::hash> &waiting_parents, uint64_t &front_height, const std::function<bool(const crypto::hash&)> &have_parent) const
{
  boost::unique_lock<boost::recursive_mutex> lock(mutex);
  auto i = std::find_if(blocks.begin(), blocks.end(), [](const span &s) { return !s.blocks.empty(); });
  if (i == blocks.end())
    return boost::none;
  front_height = i->start_block_height;
  std::vector<std::pair<uint64_t, crypto::hash>> candidates;
  for (; i != blocks.end(); ++i)
  {
    if (i->blocks.empty() || waiting_parents.count(i->parent))
      continue;
    if (i->start_block_height == front_height)
      return *i;
    candidates.emplace_back(i->start_block_height, i->parent);
  }
  lock.unlock();

  // Consult the chain outside the queue lock before copying a higher span.
  for (const auto &[height, parent] : candidates)
  {
    if (!have_parent(parent))
      continue;
    boost::unique_lock<boost::recursive_mutex> queue_lock(mutex);
    const auto range = blocks.equal_range(height);
    for (auto i = range.first; i != range.second; ++i)
      if (!i->blocks.empty() && i->parent == parent)
        return *i;
  }
  return boost::none;
}

bool block_queue::has_next_span(const boost::uuids::uuid &connection_id, bool &filled, boost::posix_time::ptime &time) const
{
  boost::unique_lock<boost::recursive_mutex> lock(mutex);
  if (blocks.empty())
    return false;
  block_map::const_iterator i = blocks.begin();
  if (i == blocks.end())
    return false;
  if (i->connection_id != connection_id)
    return false;
  filled = !i->blocks.empty();
  time = i->time;
  return true;
}

bool block_queue::next_span_is_filled(uint64_t height) const
{
  boost::unique_lock<boost::recursive_mutex> lock(mutex);
  const auto i = find_span(height);
  return i != blocks.end() && !i->blocks.empty();
}

bool block_queue::has_filled_span(uint64_t blockchain_height) const
{
  boost::unique_lock<boost::recursive_mutex> lock(mutex);
  for (const auto &span: blocks)
  {
    if (span.start_block_height > blockchain_height)
      break;
    if (!span.blocks.empty())
      return true;
  }
  return false;
}

block_queue::usage block_queue::get_usage() const
{
  boost::unique_lock<boost::recursive_mutex> lock(mutex);
  usage result{};
  for (const auto &span: blocks)
  {
    result.bytes += span.size;
    if (!span.blocks.empty())
    {
      ++result.filled_spans;
      result.filled_blocks += span.nblocks;
    }
  }
  return result;
}

uint64_t block_queue::get_max_block_size_average() const
{
  boost::unique_lock<boost::recursive_mutex> lock(mutex);
  uint64_t max_average = 0;
  for (const auto &span: blocks)
  {
    if (span.blocks.empty())
      continue;

    max_average = std::max(max_average, span.sync_size / span.nblocks);
  }
  return max_average;
}

float block_queue::get_speed(const boost::uuids::uuid &connection_id) const
{
  boost::unique_lock<boost::recursive_mutex> lock(mutex);
  std::unordered_map<boost::uuids::uuid, float> speeds;
  for (const auto &span: blocks)
  {
    if (span.blocks.empty())
      continue;
    // note that the average below does not average over the whole set, but over the
    // previous pseudo average and the latest rate: this gives much more importance
    // to the latest measurements, which is fine here
    const auto i = speeds.find(span.connection_id);
    if (i == speeds.end())
      speeds.insert(std::make_pair(span.connection_id, span.rate));
    else
      i->second = (i->second + span.rate) / 2;
  }
  float conn_rate = -1, best_rate = 0;
  for (const auto &i: speeds)
  {
    if (i.first == connection_id)
      conn_rate = i.second;
    if (i.second > best_rate)
      best_rate = i.second;
  }

  if (conn_rate <= 0)
    return 1.0f; // not found, assume good speed
  if (best_rate == 0)
    return 1.0f; // everything dead ? Can't happen, but let's trap anyway

  const float speed = conn_rate / best_rate;
  MTRACE(" Relative speed for " << connection_id << ": " << speed << " (" << conn_rate << "/" << best_rate);
  return speed;
}

bool block_queue::foreach(std::function<bool(const span&)> f) const
{
  boost::unique_lock<boost::recursive_mutex> lock(mutex);
  block_map::const_iterator i = blocks.begin();
  while (i != blocks.end())
    if (!f(*i++))
      return false;
  return true;
}

}

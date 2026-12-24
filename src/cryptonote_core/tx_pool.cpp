// Copyright (c) 2014-2026, The Monero Project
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
#include <boost/bimap/support/iterator_type_by.hpp>
#include <boost/filesystem.hpp>
#include <unordered_set>
#include <vector>

#include "tx_pool.h"
#include "cryptonote_tx_utils.h"
#include "cryptonote_config.h"
#include "blockchain.h"
#include "blockchain_db/locked_txn.h"
#include "blockchain_db/blockchain_db.h"
#include "misc_language.h"
#include "misc_log_ex.h"
#include "tx_verification_utils.h"
#include "warnings.h"
#include "common/perf_timer.h"
#include "crypto/hash.h"
#include "crypto/duration.h"

#undef MONERO_DEFAULT_LOG_CATEGORY
#define MONERO_DEFAULT_LOG_CATEGORY "txpool"

DISABLE_VS_WARNINGS(4244 4345 4503) //'boost::foreach_detail_::or_' : decorated name length exceeded, name was truncated

using namespace crypto;

namespace cryptonote
{
  namespace
  {
    /*! The Dandelion++ has formula for calculating the average embargo timeout:
                          (-k*(k-1)*hop)/(2*log(1-ep))
        where k is the number of hops before this node and ep is the probability
        that one of the k hops hits their embargo timer, and hop is the average
        time taken between hops. So decreasing ep will make it more probable
        that "this" node is the first to expire the embargo timer. Increasing k
        will increase the number of nodes that will be "hidden" as a prior
        recipient of the tx.

        As example, k=5 and ep=0.1 means "this" embargo timer has a 90%
        probability of being the first to expire amongst 5 nodes that saw the
        tx before "this" one. These values are independent to the fluff
        probability, but setting a low k with a low p (fluff probability) is
        not ideal since a blackhole is more likely to reveal earlier nodes in
        the chain.

        This value was calculated with k=5, ep=0.10, and hop = 175 ms. A
        testrun from a recent Intel laptop took ~80ms to
        receive+parse+process+send transaction. At least 50ms will be added to
        the latency if crossing an ocean. So 175ms is the fudge factor for
        a single hop with 39s being the embargo timer. */
    constexpr const std::chrono::seconds dandelionpp_embargo_average{CRYPTONOTE_DANDELIONPP_EMBARGO_AVERAGE};

    //TODO: constants such as these should at least be in the header,
    //      but probably somewhere more accessible to the rest of the
    //      codebase.  As it stands, it is at best nontrivial to test
    //      whether or not changing these parameters (or adding new)
    //      will work correctly.
    time_t const MIN_RELAY_TIME = (60 * 5); // only start re-relaying transactions after that many seconds
    time_t const MAX_RELAY_TIME = (60 * 60 * 4); // at most that many seconds between resends
    float const ACCEPT_THRESHOLD = 1.0f;

    //! Max DB check interval for relayable txes
    constexpr const std::chrono::minutes max_relayable_check{2};

    constexpr const std::chrono::seconds forward_delay_average{CRYPTONOTE_FORWARD_DELAY_AVERAGE};

    // a kind of increasing backoff within min/max bounds
    uint64_t get_relay_delay(time_t last_relay, time_t received)
    {
      time_t d = (last_relay - received + MIN_RELAY_TIME) / MIN_RELAY_TIME * MIN_RELAY_TIME;
      if (d > MAX_RELAY_TIME)
        d = MAX_RELAY_TIME;
      return d;
    }

    // external lock must be held for the comparison+set to work properly
    void set_if_less(std::atomic<time_t>& next_check, const time_t candidate) noexcept
    {
      if (candidate < next_check.load(std::memory_order_relaxed))
        next_check = candidate;
    }

    // Computes the transaction's prunable hash once at insertion time, so RPC
    // lookups don't need to recompute it on every call. Version 1 transactions
    // don't have a prunable part, so `null_hash` is correct for them as well.
    void cache_prunable_hash(const transaction& tx, const cryptonote::blobdata& blob, txpool_tx_meta_t& meta)
    {
      if (tx.pruned)
      {
        if (tx.is_prunable_hash_valid())
        {
          meta.prunable_hash = tx.prunable_hash;
          meta.prunable_hash_valid = true;
        }
        else
        {
          meta.prunable_hash = crypto::null_hash;
          meta.prunable_hash_valid = false;
        }
        return;
      }
      if (tx.version == 1)
      {
        meta.prunable_hash = crypto::null_hash;
        meta.prunable_hash_valid = true;
        return;
      }
      const cryptonote::blobdata_ref blob_ref{blob};
      meta.prunable_hash_valid = calculate_transaction_prunable_hash(tx, &blob_ref, meta.prunable_hash);
      if (!meta.prunable_hash_valid)
        meta.prunable_hash = crypto::null_hash;
    }
  }
  //---------------------------------------------------------------------------------
  tx_memory_pool::tx_memory_pool(Blockchain& bchs): m_blockchain(bchs), m_cookie(0), m_txpool_max_weight(DEFAULT_TXPOOL_MAX_WEIGHT), m_txpool_weight(0), m_mine_stem_txes(false), m_next_check(std::time(nullptr))
  {
    // class code expects unsigned values throughout
    if (m_next_check < time_t(0))
      throw std::runtime_error{"Unexpected time_t (system clock) value"};

    m_added_txs_start_time = (time_t)0;
    m_removed_txs_start_time = (time_t)0;
    // We don't set these to "now" already here as we don't know how long it takes from construction
    // of the pool until it "goes to work". It's safer to set when the first actual txs enter the
    // corresponding lists.
  }
  //---------------------------------------------------------------------------------
  bool tx_memory_pool::add_tx(transaction &tx, /*const crypto::hash& tx_prefix_hash,*/
    const crypto::hash &id, const cryptonote::blobdata &blob, size_t tx_weight,
    tx_verification_context& tvc, relay_method tx_relay, bool relayed,
    uint8_t version, uint8_t nic_verified_hf_version,
    const crypto::hash &valid_input_verification_id)
  {
    const bool kept_by_block = (tx_relay == relay_method::block);

    // this should already be called with that lock, but let's make it explicit for clarity
    CRITICAL_REGION_LOCAL(m_transactions_lock);

    PERF_TIMER(add_tx);

    // we do not accept transactions that timed out before, unless they're
    // kept_by_block
    if (!kept_by_block && m_timed_out_transactions.find(id) != m_timed_out_transactions.end())
    {
      // not clear if we should set that, since verifivation (sic) did not fail before, since
      // the tx was accepted before timing out.
      tvc.m_verifivation_failed = true;
      tvc.m_no_drop_offense = true;
      return false;
    }

    const uint64_t fee = get_tx_fee(tx);
    bool fee_good = false;
    try
    {
      fee_good = kept_by_block || m_blockchain.check_fee(tx_weight, fee);
    }
    catch(...) {}
    if (!fee_good) // if fee calculation failed or fee in relayed tx is too low...
    {
      tvc.m_verifivation_failed = true;
      tvc.m_fee_too_low = true;
      tvc.m_no_drop_offense = true;
      return false;
    }

    size_t tx_extra_size = tx.extra.size();
    if (!kept_by_block && tx_extra_size > MAX_TX_EXTRA_SIZE)
    {
      LOG_PRINT_L1("transaction tx-extra is too big: " << tx_extra_size << " bytes, the limit is: " << MAX_TX_EXTRA_SIZE);
      tvc.m_verifivation_failed = true;
      tvc.m_tx_extra_too_big = true;
      tvc.m_no_drop_offense = true;
      return false;
    }

    if (version < HF_VERSION_RELATIVE_LOCK && !kept_by_block && tx.unlock_time > 0)
    {
      static_assert(HF_VERSION_RELATIVE_LOCK >= HF_VERSION_REJECT_UNLOCK_TIME, "HF_VERSION_REJECT_UNLOCK_TIME is unexpectedly high");
      LOG_PRINT_L1("transaction unlock time is not zero: " << tx.unlock_time);
      tvc.m_verifivation_failed = true;
      tvc.m_nonzero_unlock_time = true;
      tvc.m_no_drop_offense = true;
      return false;
    }

    // FCMP++ transaction can't reference a tree root that is too high
    if (!kept_by_block && !tx.pruned && rct::is_rct_fcmp(tx.rct_signatures.type))
    {
      if (!ver_fcmp_pp_tx_reference_block_not_too_high(id, tx.rct_signatures.p.reference_block, tx.unlock_time, m_blockchain.get_current_blockchain_height()))
      {
        LOG_PRINT_L1("Transaction with id= "<< id << " included reference block that was too high");
        tvc.m_verifivation_failed = true;
        // We might not be synced yet and an honest synced peer may have sent us the tx, so we make this a no-drop-offense
        tvc.m_no_drop_offense = true;
        return false;
      }
    }

    // if the transaction came from a block popped from the chain,
    // don't check if we have its key images as spent.
    // TODO: Investigate why not?
    if(!kept_by_block)
    {
      if(have_tx_keyimges_as_spent(tx, id))
      {
        mark_double_spend(tx);
        LOG_PRINT_L1("Transaction with id= "<< id << " used already spent key images");
        tvc.m_verifivation_failed = true;
        tvc.m_double_spend = true;
        tvc.m_no_drop_offense = true;
        return false;
      }
    }

    // Do more expensive verification after plausible no-drop offenses
    if (version != nic_verified_hf_version)
    {
      if (cryptonote::ver_non_input_consensus(tx, tvc, version))
      {
        nic_verified_hf_version = version;
      }
      else // NIC failure for *this* HF version
      {
        // If kept-by-block tx fails, let it pass if if previously verified for
        // *some* HF version. We may be trying to add a tx back to the mempool
        // during reorg across HF boundaries. Otherwise, we fail the tx now.
        if (!kept_by_block || 0 == nic_verified_hf_version)
        {
          LOG_PRINT_L1("transaction " << id << " failed non-input consensus rule checks");
          tvc.m_verifivation_failed = true; // should already be set, but just in case
          return false;
        }
      }
    }

    // assume failure during verification steps until success is certain
    tvc.m_verifivation_failed = true;

    time_t receive_time = time(nullptr);

    crypto::hash max_used_block_id = null_hash;
    uint64_t max_used_block_height = 0;
    cryptonote::txpool_tx_meta_t meta{};
    meta.nic_verified_hf_version = nic_verified_hf_version;
    meta.nic_failed_hf_version = 0;
    meta.valid_input_verification_id = valid_input_verification_id;

    crypto::hash invalid_input_verification_id = crypto::null_hash;
    const auto invalid_input_it = m_invalid_input_verification_ids.find(id);
    if (invalid_input_it != m_invalid_input_verification_ids.end())
      invalid_input_verification_id = invalid_input_it->second;

    const bool ch_inp_res = check_tx_inputs([&tx]()->cryptonote::transaction&{ return tx; }, id,
      meta.valid_input_verification_id, invalid_input_verification_id, max_used_block_height, max_used_block_id, tvc, kept_by_block);
    if(!ch_inp_res)
    {
      // if the transaction was valid before (kept_by_block), then it
      // may become valid again, so ignore the failed inputs check.
      if(kept_by_block)
      {
        meta.weight = tx_weight;
        meta.fee = fee;
        meta.max_used_block_id = null_hash;
        meta.max_used_block_height = (!tx.pruned && rct::is_rct_fcmp(tx.rct_signatures.type)) ? tx.rct_signatures.p.reference_block : 0;
        meta.last_failed_height = 0;
        meta.last_failed_id = null_hash;
        meta.receive_time = receive_time;
        meta.last_relayed_time = time(NULL);
        meta.relayed = relayed;
        meta.set_relay_method(tx_relay);
        meta.double_spend_seen = tvc.m_double_spend || have_tx_keyimges_as_spent(tx, id);
        meta.pruned = tx.pruned;
        meta.bf_padding = 0;
        memset(meta.padding, 0, sizeof(meta.padding));
        cache_prunable_hash(tx, blob, meta);
        try
        {
          if (kept_by_block)
            m_parsed_tx_cache.insert(std::make_pair(id, tx));
          CRITICAL_REGION_LOCAL1(m_blockchain);
          LockedTXN lock(m_blockchain.get_db());
          if (!insert_key_images(tx, id, tx_relay))
            return false;

          m_blockchain.add_txpool_tx(id, blob, meta);
          add_tx_to_transient_lists(id, fee / (double)(tx_weight ? tx_weight : 1), receive_time, !meta.matches(relay_category::broadcasted));
          lock.commit();
        }
        catch (const std::exception &e)
        {
          MERROR("Error adding transaction to txpool: " << e.what());
          return false;
        }
        tvc.m_verifivation_impossible = true;
        tvc.m_added_to_pool = true;

        // Added to pool with invalid input
        if (invalid_input_verification_id != crypto::null_hash)
          m_invalid_input_verification_ids[id] = invalid_input_verification_id;
      }else
      {
        LOG_PRINT_L1("tx used wrong inputs, rejected");
        tvc.m_verifivation_failed = true;
        tvc.m_invalid_input = true;
        return false;
      }
    }else
    {
      try
      {
        if (kept_by_block)
          m_parsed_tx_cache.insert(std::make_pair(id, tx));
        CRITICAL_REGION_LOCAL1(m_blockchain);
        LockedTXN lock(m_blockchain.get_db());

        const bool existing_tx = m_blockchain.get_txpool_tx_meta(id, meta);
        if (existing_tx)
        {
          /* If Dandelion++ loop. Do not use txes in the `local` state in the
             loop detection - txes in that state should be outgoing over i2p/tor
             then routed back via public dandelion++ stem. Pretend to be
             another stem node in that situation, a loop over the public
             network hasn't been hit yet. */
          if (tx_relay == relay_method::stem && meta.dandelionpp_stem)
            tx_relay = relay_method::fluff;
        }
        else
          meta.set_relay_method(relay_method::none);

        if (meta.upgrade_relay_method(tx_relay) || !existing_tx) // synchronize with embargo timer or stem/fluff out-of-order messages
        {
          using clock = std::chrono::system_clock;
          auto last_relayed_time = std::numeric_limits<decltype(meta.last_relayed_time)>::max();
          if (tx_relay == relay_method::forward || tx_relay == relay_method::stem)
          {
            const auto delay = tx_relay == relay_method::forward ? forward_delay_average : dandelionpp_embargo_average;
            last_relayed_time = clock::to_time_t(clock::now() + crypto::random_poisson_seconds{delay}());
            set_if_less(m_next_check, time_t(last_relayed_time));
          }
          // else the `set_relayed` function will adjust the time accordingly later

          //update transactions container
          meta.last_relayed_time = last_relayed_time;
          meta.receive_time = receive_time;
          meta.weight = tx_weight;
          meta.fee = fee;
          meta.max_used_block_id = max_used_block_id;
          meta.max_used_block_height = max_used_block_height;
          meta.last_failed_height = 0;
          meta.last_failed_id = null_hash;
          meta.relayed = relayed;
          meta.double_spend_seen = false;
          meta.pruned = tx.pruned;
          meta.bf_padding = 0;
          memset(meta.padding, 0, sizeof(meta.padding));
          if (!meta.prunable_hash_valid)
            cache_prunable_hash(tx, blob, meta);

          if (!insert_key_images(tx, id, tx_relay))
            return false;

          m_blockchain.remove_txpool_tx(id);
          m_blockchain.add_txpool_tx(id, blob, meta);
          add_tx_to_transient_lists(id, meta.fee / (double)(tx_weight ? tx_weight : 1), receive_time, !meta.matches(relay_category::broadcasted));
        }
        lock.commit();
        tvc.m_added_to_pool = !existing_tx;
      }
      catch (const std::exception &e)
      {
        MERROR("internal error: error adding transaction to txpool: " << e.what());
        return false;
      }
    }

    tvc.m_verifivation_failed = false;
    if (tvc.m_added_to_pool)
      m_txpool_weight += tx_weight;

    static_assert(unsigned(relay_method::none) == 0, "expected relay_method::none value to be zero");
    if (meta.fee > 0 && tx_relay != relay_method::forward)
      tvc.m_relay = tx_relay;

    ++m_cookie;

    MINFO("Transaction added to pool: txid " << id << " weight: " << tx_weight << " fee/byte: " << (fee / (double)(tx_weight ? tx_weight : 1)) << ", count: " << m_added_txs_by_id.size());

    prune(m_txpool_max_weight);

    return true;
  }
  //---------------------------------------------------------------------------------
  bool tx_memory_pool::add_tx(transaction &tx, tx_verification_context& tvc, relay_method tx_relay,
    bool relayed, uint8_t version, uint8_t nic_verified_hf_version,
    const crypto::hash &valid_input_verification_id)
  {
    crypto::hash h = null_hash;
    cryptonote::blobdata bl;
    t_serializable_object_to_blob(tx, bl);
    if (bl.size() == 0 || !get_transaction_hash(tx, h))
      return false;
    return add_tx(tx, h, bl, get_transaction_weight(tx, bl.size()), tvc, tx_relay, relayed, version,
      nic_verified_hf_version, valid_input_verification_id);
  }
  //---------------------------------------------------------------------------------
  void tx_memory_pool::reduce_txpool_weight(size_t weight)
  {
    if (weight > m_txpool_weight)
    {
      MERROR("Underflow in txpool weight");
      m_txpool_weight = 0;
    }
    else
    {
      m_txpool_weight -= weight;
    }
  }
  //---------------------------------------------------------------------------------
  void tx_memory_pool::prune(size_t bytes)
  {
    CRITICAL_REGION_LOCAL(m_transactions_lock);

    // Nothing to do if already empty
    if (m_txs_by_fee_and_receive_time.empty())
      return;

    if (bytes == 0)
      bytes = m_txpool_max_weight;

    CRITICAL_REGION_LOCAL1(m_blockchain);
    LockedTXN lock(m_blockchain.get_db());
    bool changed = false;

    // this will never remove the first one, but we don't care
    auto it = --m_txs_by_fee_and_receive_time.end();
    while (it != m_txs_by_fee_and_receive_time.begin())
    {
      if (m_txpool_weight <= bytes)
        break;
      try
      {
        const crypto::hash txid = it->get_right();
        txpool_tx_meta_t meta;
        if (!m_blockchain.get_txpool_tx_meta(txid, meta))
        {
          static bool warned = false;
          if (!warned)
          {
            MERROR("Failed to find tx_meta in txpool (will only print once)");
            warned = true;
          }
          --it;
          continue;
        }
        // don't prune the kept_by_block ones, they're likely added because we're adding a block with those
        if (meta.kept_by_block)
        {
          --it;
          continue;
        }
        cryptonote::blobdata txblob = m_blockchain.get_txpool_tx_blob(txid, relay_category::all);
        cryptonote::transaction_prefix tx;
        if (!parse_and_validate_tx_prefix_from_blob(txblob, tx))
        {
          MERROR("Failed to parse tx from txpool");
          return;
        }
        // remove first, in case this throws, so key images aren't removed
        MINFO("Pruning tx " << txid << " from txpool: weight: " << meta.weight << ", fee/byte: " << it->get_left().first);
        m_blockchain.remove_txpool_tx(txid);
        reduce_txpool_weight(meta.weight);
        remove_transaction_keyimages(tx, txid);
        MINFO("Pruned tx " << txid << " from txpool: weight: " << meta.weight << ", fee/byte: " << it->get_left().first);

        auto it_prev = it;
        --it_prev;

        remove_tx_from_transient_lists(it, txid, !meta.matches(relay_category::broadcasted));
        it = it_prev;

        changed = true;
      }
      catch (const std::exception &e)
      {
        MERROR("Error while pruning txpool: " << e.what());
        return;
      }
    }
    lock.commit();
    if (changed)
      ++m_cookie;
    if (m_txpool_weight > bytes)
      MINFO("Pool weight after pruning is larger than limit: " << m_txpool_weight << "/" << bytes);
  }
  //---------------------------------------------------------------------------------
  bool tx_memory_pool::insert_key_images(const transaction_prefix &tx, const crypto::hash &id, relay_method tx_relay)
  {
    bool previously_private = false;

    // collect key images for existing TXID, *should* be empty or matches set in `tx`
    std::unordered_set<crypto::key_image> existing_tx_key_images;
    existing_tx_key_images.reserve(tx.vin.size());
    const auto existing_tx_range = m_spent_key_images.right.equal_range(id);
    for (auto it = existing_tx_range.first; it != existing_tx_range.second; ++it) {
      existing_tx_key_images.insert(it->second);
    }

    for(const auto& in: tx.vin)
    {
      CHECKED_GET_SPECIFIC_VARIANT(in, const txin_to_key, txin, false);

      // Only allow multiple txes per key-image if kept-by-block. Only allow
      // the same txid if going from local/stem->fluff.

      if (tx_relay != relay_method::block)
      {
        const auto range = m_spent_key_images.left.equal_range(txin.k_image);
        const auto it = range.first;
        const bool no_other_tx = (it == range.second) || (it->second == id && std::next(it) == range.second);
        CHECK_AND_ASSERT_MES(no_other_tx, false,
          "insert_key_images: trying to insert multiple non-kept-by-block tx for existing key image:" << ENDL
          << "  tx_relay=" << unsigned(tx_relay) << ENDL
          << "  txin.k_image=" << txin.k_image << ENDL
          << "  tx_id=" << id);
      }

      if (!existing_tx_key_images.insert(txin.k_image).second)
      {
        if (!previously_private)
          previously_private = !m_blockchain.txpool_tx_matches_category(id, relay_category::legacy);
        CHECK_AND_ASSERT_MES(previously_private, false, "internal error: try to insert duplicate iterator in key_image set");
      }
      else
        m_spent_key_images.insert(key_images_container::value_type(txin.k_image, id));
    }
    ++m_cookie;
    return true;
  }
  //---------------------------------------------------------------------------------
  //FIXME: Can return early before removal of all of the key images.
  //       At the least, need to make sure that a false return here
  //       is treated properly.  Should probably not return early, however.
  bool tx_memory_pool::remove_transaction_keyimages(const transaction_prefix& tx, const crypto::hash &actual_hash)
  {
    CRITICAL_REGION_LOCAL(m_transactions_lock);
    CRITICAL_REGION_LOCAL1(m_blockchain);

    const size_t n_kis_erased = m_spent_key_images.right.erase(actual_hash);
    CHECK_AND_ASSERT_MES(n_kis_erased == tx.vin.size(), false,
      "Erased wrong number of TXID<->KI entries in in-memory cache for TXID" << actual_hash
      << ". Expected " << tx.vin.size() << " vs actual " << n_kis_erased);

    ++m_cookie;
    return true;
  }
  //---------------------------------------------------------------------------------
  bool tx_memory_pool::drop_tx(const crypto::hash &id,
    const bool suppress_missing_msgs)
  {
    CRITICAL_REGION_LOCAL(m_transactions_lock);
    CRITICAL_REGION_LOCAL1(m_blockchain);

    bool sensitive = false;
    try
    {
      LockedTXN lock(m_blockchain.get_db());
      txpool_tx_meta_t meta;
      if (!m_blockchain.get_txpool_tx_meta(id, meta))
      {
        if (!suppress_missing_msgs)
        {
          MERROR("Failed to find tx_meta in txpool: " << id);
        }
        return false;
      }
      auto ci = m_parsed_tx_cache.find(id);
      transaction_prefix tx_prefix;
      if (ci != m_parsed_tx_cache.end())
      {
        tx_prefix = ci->second;
      }
      else
      {
        const blobdata tx_blob = m_blockchain.get_txpool_tx_blob(id, relay_category::all);
        if (!parse_and_validate_tx_prefix_from_blob(tx_blob, tx_prefix))
        {
          MERROR("Failed to parse tx from txpool: " << id);
          return false;
        }
      }
      sensitive = !meta.matches(relay_category::broadcasted);

      // remove first, in case this throws, so key images aren't removed
      m_blockchain.remove_txpool_tx(id);
      reduce_txpool_weight(meta.weight);
      remove_transaction_keyimages(tx_prefix, id);
      lock.commit();
    }
    catch (const std::exception &e)
    {
      MERROR("Failed to remove tx from txpool: " << e.what());
      return false;
    }

    remove_tx_from_transient_lists(find_tx_in_sorted_container(id), id, sensitive);
    ++m_cookie;
    return true;
  }
  //---------------------------------------------------------------------------------
  bool tx_memory_pool::get_transaction_info(const crypto::hash &txid, tx_details &td, bool include_sensitive_data) const
  {
    PERF_TIMER(get_transaction_info);
    CRITICAL_REGION_LOCAL(m_transactions_lock);
    CRITICAL_REGION_LOCAL1(m_blockchain);

    try
    {
      const db_rtxn_guard lock(&m_blockchain.get_db());
      txpool_tx_meta_t meta;
      if (!m_blockchain.get_txpool_tx_meta(txid, meta))
      {
        LOG_PRINT_L2("Failed to find tx in txpool: " << txid);
        return false;
      }
      if (!include_sensitive_data && !meta.matches(relay_category::broadcasted))
      {
        // We don't want sensitive data && the tx is sensitive, so no need to return it
        return false;
      }

      // Fetch tx blob
      td.tx_blob = m_blockchain.get_txpool_tx_blob(txid, relay_category::all);

      // Fill in other details from meta entry
      td.weight = meta.weight;
      td.fee = meta.fee;
      td.max_used_block_id = meta.max_used_block_id;
      td.max_used_block_height = meta.max_used_block_height;
      td.kept_by_block = meta.kept_by_block;
      td.last_failed_height = meta.last_failed_height;
      td.last_failed_id = meta.last_failed_id;
      td.receive_time = include_sensitive_data ? meta.receive_time : 0;
      td.last_relayed_time = (include_sensitive_data && !meta.dandelionpp_stem) ? meta.last_relayed_time : 0;
      td.relayed = meta.relayed;
      td.do_not_relay = meta.do_not_relay;
      td.visible = meta.matches(relay_category::legacy);
      td.double_spend_seen = meta.double_spend_seen;
      td.pruned = meta.pruned;
      td.prunable_hash = meta.prunable_hash;
      td.prunable_hash_valid = meta.prunable_hash_valid;
      td.nic_verified_hf_version = meta.nic_verified_hf_version;
      td.valid_input_verification_id = meta.valid_input_verification_id;
    }
    catch (const std::exception &e)
    {
      MERROR("Failed to get tx from txpool: " << e.what());
      return false;
    }

    return true;
  }
  //------------------------------------------------------------------
  bool tx_memory_pool::get_transactions_info(const epee::span<const crypto::hash> txids, std::vector<std::pair<crypto::hash, tx_details>>& txs, bool include_sensitive, size_t max_tx_count) const
  {
    CRITICAL_REGION_LOCAL(m_transactions_lock);
    CRITICAL_REGION_LOCAL1(m_blockchain);

    txs.clear();

    const size_t max_allowed =
      max_tx_count ? std::min(max_tx_count, txids.size()) : txids.size();

    txs.reserve(std::min<size_t>(max_allowed, 1000000)); // reserve limited to min(1 million, max_allowed)

    for (size_t i = 0; i < txids.size() && txs.size() < max_allowed; ++i)
      {
        const crypto::hash &it{txids[i]};
        tx_details details;
        const bool success = get_transaction_info(it, details, include_sensitive);
        if (!success)
          continue;

        txs.emplace_back(it, std::move(details));
      }

    return true;
  }
  //---------------------------------------------------------------------------------
  bool tx_memory_pool::get_complement(std::vector<crypto::hash> hashes, std::vector<crypto::hash> &inv_txes) const
  {
    // Sort so we can do binary search later
    std::sort(hashes.begin(), hashes.end());

    CRITICAL_REGION_LOCAL(m_transactions_lock);
    CRITICAL_REGION_LOCAL1(m_blockchain);

    const uint8_t hf_version = m_blockchain.get_current_hard_fork_version();

    m_blockchain.for_all_txpool_txes([&hashes, &inv_txes, hf_version]
      (const crypto::hash &txid, const txpool_tx_meta_t &meta, const cryptonote::blobdata_ref*)
    {
      const auto tx_relay_method = meta.get_relay_method();
      if (tx_relay_method != relay_method::block && tx_relay_method != relay_method::fluff)
        return true;

      if (meta.nic_verified_hf_version != hf_version)
        return true;

      // Do binary search for our pool TXID in given list, skip to next if already present
      const auto hash_it = std::lower_bound(hashes.cbegin(), hashes.cend(), txid);
      if (hash_it != hashes.cend() && *hash_it == txid)
        return true;

      inv_txes.push_back(txid);
      return true;
    }, false, cryptonote::relay_category::broadcasted);
    return true;
  }
  //---------------------------------------------------------------------------------
  void tx_memory_pool::on_idle()
  {
    m_remove_stuck_tx_interval.do_call([this]()
    {
      constexpr std::chrono::milliseconds max_verify_time{1000}; // Arbitrary. Less than idle interval
      try { update_nic_tx_verification(max_verify_time); } catch (...) {}
      return remove_stuck_transactions();
    });
  }
  //---------------------------------------------------------------------------------
  sorted_tx_container::iterator tx_memory_pool::find_tx_in_sorted_container(const crypto::hash& id)
  {
    return m_txs_by_fee_and_receive_time.project_up(m_txs_by_fee_and_receive_time.right.find(id));
  }
  //---------------------------------------------------------------------------------
  void tx_memory_pool::update_nic_tx_verification(const std::chrono::milliseconds &max_verify_time)
  {
    // Collect TXIDs of unverified and failed txs in mempool
    const uint8_t hf_version = m_blockchain.get_current_hard_fork_version();
    std::set<std::tuple<uint64_t, crypto::hash, uint64_t>> txs_to_nic_verify; // sorted by receive time
    std::list<std::tuple<crypto::hash, bool>> ver_results;
    m_blockchain.for_all_txpool_txes([&txs_to_nic_verify, &ver_results, hf_version]
      (const crypto::hash &txid, const txpool_tx_meta_t &meta, const blobdata_ref*)
    {
      const bool unverified_for_this_hf = meta.nic_verified_hf_version != hf_version
        && meta.nic_failed_hf_version != hf_version;
      const bool failed_for_this_hf = meta.nic_failed_hf_version == hf_version;
      if (unverified_for_this_hf)
        txs_to_nic_verify.emplace(meta.receive_time, txid, meta.weight);
      else if (failed_for_this_hf && !meta.kept_by_block)
        ver_results.emplace_back(txid, false);
      return true;
    }, false, relay_category::all);

    // Run ver_non_input_consensus() on txs
    if (!txs_to_nic_verify.empty())
    {
      const auto verify_start_time = std::chrono::steady_clock::now();
      size_t n_txs_verified = 0;
      for (const auto &elem : txs_to_nic_verify)
      {
        const auto now = std::chrono::steady_clock::now();
        if (now - verify_start_time >= max_verify_time)
        {
          MDEBUG("Ending mempool NIC verification early because we ran out of time");
          break;
        }
        else if (m_blockchain.get_current_hard_fork_version() != hf_version)
        {
          MDEBUG("Ending mempool NIC verification early because the current HF version changed");
          break;
        }

        const crypto::hash &txid = std::get<1>(elem);

        blobdata tx_blob;
        if (!m_blockchain.get_txpool_tx_blob(txid, tx_blob, relay_category::all))
          continue;
        bool ver = true;
        transaction tx;
        if (!parse_and_validate_tx_from_blob(tx_blob, tx))
          ver = false;
        tx_verification_context tvc{};
        if (ver && !ver_non_input_consensus(tx, tvc, hf_version))
          ver = false;
        ver_results.emplace_back(txid, ver);
        ++n_txs_verified;
      }
      const auto verify_elapsed = std::chrono::steady_clock::now() - verify_start_time;
      MDEBUG("Did NIC cleanup verification for " << n_txs_verified << " txs in "
        << std::chrono::duration_cast<std::chrono::milliseconds>(verify_elapsed).count() << "ms");
    }

    // If no updates to try
    if (ver_results.empty())
      return;

    // Concurrency / DB locks
    const boost::lock_guard mempool_lock(m_transactions_lock);
    const boost::lock_guard blockchain_block(m_blockchain);
    LockedTXN lock(m_blockchain.get_db());

    // Check whether verification is now "stale"
    const uint8_t new_hf_version = m_blockchain.get_current_hard_fork_version();
    const bool stale = new_hf_version != hf_version;
    if (stale)
    {
      MDEBUG("Skipping mempool NIC removal/updates due to a change in the HF version");
      return;
    }

    // Remove all txs which aren't kept by block and failed NIC verification
    // Otherwise, update their meta to save their verification result
    for (const auto &elem : ver_results)
    {
      const crypto::hash &txid = std::get<0>(elem);
      try
      {
        txpool_tx_meta_t meta;
        if (!m_blockchain.get_txpool_tx_meta(txid, meta))
        {
          MDEBUG("Transaction is no longer in txpool, skipping its NIC sweep: " << txid);
          continue;
        }
        const bool did_verify_nic = std::get<1>(elem);
        if (did_verify_nic)
        {
          if (meta.nic_verified_hf_version != hf_version)
          {
            // save verification success
            meta.nic_verified_hf_version = hf_version;
            m_blockchain.update_txpool_tx(txid, meta);
          }
          continue;
        }
        else if (meta.kept_by_block)
        {
          if (meta.nic_failed_hf_version != hf_version)
          {
            // save verification failure
            meta.nic_failed_hf_version = hf_version;
            m_blockchain.update_txpool_tx(txid, meta);
          }
          continue;
        }
        else
        {
          // Otherwise we got a NIC failure and it's not kept-by-block: we need to drop this tx
          drop_tx(txid);
        }
      }
      catch (const std::exception &e)
      {
        MWARNING("Failed to remove NIC-failed transaction: " << txid);
        // ignore error
      }
    }

    lock.commit();
    ++m_cookie;
  }
  //---------------------------------------------------------------------------------
  //TODO: investigate whether boolean return is appropriate
  bool tx_memory_pool::remove_stuck_transactions()
  {
    CRITICAL_REGION_LOCAL(m_transactions_lock);
    CRITICAL_REGION_LOCAL1(m_blockchain);
    const uint64_t now = time(nullptr);
    std::list<std::pair<crypto::hash, uint64_t>> remove;
    m_blockchain.for_all_txpool_txes([this, &remove, now](const crypto::hash &txid, const txpool_tx_meta_t &meta, const cryptonote::blobdata_ref*) {
      const uint64_t tx_age = now >= meta.receive_time ? now - meta.receive_time : 0;

      if((tx_age > CRYPTONOTE_MEMPOOL_TX_LIVETIME && !meta.kept_by_block) ||
         (tx_age > CRYPTONOTE_MEMPOOL_TX_FROM_ALT_BLOCK_LIVETIME && meta.kept_by_block) )
      {
        LOG_PRINT_L1("Tx " << txid << " removed from tx pool due to outdated, age: " << tx_age );
        remove_tx_from_transient_lists(find_tx_in_sorted_container(txid), txid, !meta.matches(relay_category::broadcasted));
        m_timed_out_transactions.insert(txid);
        remove.push_back(std::make_pair(txid, meta.weight));
      }
      return true;
    }, false, relay_category::all);

    if (!remove.empty())
    {
      LockedTXN lock(m_blockchain.get_db());
      for (const std::pair<crypto::hash, uint64_t> &entry: remove)
      {
        const crypto::hash &txid = entry.first;
        try
        {
          cryptonote::blobdata bd = m_blockchain.get_txpool_tx_blob(txid, relay_category::all);
          cryptonote::transaction_prefix tx;
          if (!parse_and_validate_tx_prefix_from_blob(bd, tx))
          {
            MERROR("Failed to parse tx from txpool");
            // continue
          }
          else
          {
            // remove first, so we only remove key images if the tx removal succeeds
            m_blockchain.remove_txpool_tx(txid);
            reduce_txpool_weight(entry.second);
            remove_transaction_keyimages(tx, txid);
          }
        }
        catch (const std::exception &e)
        {
          MWARNING("Failed to remove stuck transaction: " << txid);
          // ignore error
        }
      }
      lock.commit();
      ++m_cookie;
    }
    return true;
  }
  //---------------------------------------------------------------------------------
  //TODO: investigate whether boolean return is appropriate
  bool tx_memory_pool::get_relayable_transactions(std::vector<std::tuple<crypto::hash, cryptonote::blobdata, relay_method>> &txs)
  {
    using clock = std::chrono::system_clock;

    const uint64_t now = time(NULL);
    if (uint64_t{std::numeric_limits<time_t>::max()} < now || time_t(now) < m_next_check)
      return false;

    const uint8_t hf_version = m_blockchain.get_current_hard_fork_version();

    uint64_t next_check = clock::to_time_t(clock::from_time_t(time_t(now)) + max_relayable_check);
    std::list<std::pair<crypto::hash, txpool_tx_meta_t>> change_timestamps;

    CRITICAL_REGION_LOCAL(m_transactions_lock);
    CRITICAL_REGION_LOCAL1(m_blockchain);
    txs.reserve(m_blockchain.get_txpool_tx_count());
    m_blockchain.for_all_txpool_txes([&, this, now, hf_version](const crypto::hash &txid, const txpool_tx_meta_t &meta, const cryptonote::blobdata_ref *){
      if (meta.nic_verified_hf_version != hf_version)
      {
        MDEBUG("Skipping relaying tx " << txid << " due to it not being NIC-verified for v" << static_cast<int>(hf_version));
        return true;
      }

      // 0 fee transactions are never relayed
      if(!meta.pruned && meta.fee > 0 && !meta.do_not_relay)
      {
        const relay_method tx_relay = meta.get_relay_method();
        switch (tx_relay)
        {
          case relay_method::stem:
          case relay_method::forward:
            if (meta.last_relayed_time > now)
            {
              next_check = std::min(next_check, meta.last_relayed_time);
              return true; // continue to next tx
            }
            change_timestamps.emplace_back(txid, meta);
            break;
          default:
          case relay_method::none:
            return true;
          case relay_method::local:
          case relay_method::fluff:
          case relay_method::block:
            if (!meta.relayed)
              break; // if it hasn't been relayed yet, relay it
            if (now - meta.last_relayed_time <= get_relay_delay(meta.last_relayed_time, meta.receive_time))
              return true; // continue to next tx
            break;
        }

        // if the tx is older than half the max lifetime, we don't re-relay it, to avoid a problem
        // mentioned by smooth where nodes would flush txes at slightly different times, causing
        // flushed txes to be re-added when received from a node which was just about to flush it
        uint64_t max_age = (tx_relay == relay_method::block) ? CRYPTONOTE_MEMPOOL_TX_FROM_ALT_BLOCK_LIVETIME : CRYPTONOTE_MEMPOOL_TX_LIVETIME;
        if (now - meta.receive_time <= max_age / 2)
        {
          try
          {
            txs.emplace_back(txid, m_blockchain.get_txpool_tx_blob(txid, relay_category::all), tx_relay);
          }
          catch (const std::exception &e)
          {
            MERROR("Failed to get transaction blob from db");
            // ignore error
          }
        }
      }
      return true;
    }, false, relay_category::relayable);

    if (!change_timestamps.empty())
    {
      LockedTXN db_lock(m_blockchain.get_db());
      bool made_an_update = false;
      for (auto& elem : change_timestamps)
      {
        /* These transactions are still in forward or stem state, so the field
          represents the next time a relay should be attempted. Will be
          overwritten when the state is upgraded to stem, fluff or block. This
          function is only called every ~2 minutes, so this resetting should be
          unnecessary, but is primarily a precaution against potential changes
          to the callback routines. */
        elem.second.last_relayed_time = now + get_relay_delay(elem.second.last_relayed_time, elem.second.receive_time);
        try
        {
          m_blockchain.update_txpool_tx(elem.first, elem.second);
          made_an_update = true;
        }
        catch (...)
        {
          MDEBUG("Got an exception while updating txpool meta for relayable tx " << elem.first << ", ignoring...");
          continue;
        }
      }
      if (made_an_update)
        db_lock.commit();
    }

    m_next_check = time_t(next_check);
    return true;
  }
  //---------------------------------------------------------------------------------
  void tx_memory_pool::set_relayed(const epee::span<const crypto::hash> hashes, const relay_method method, std::vector<bool> &just_broadcasted)
  {
    just_broadcasted.clear();

    crypto::random_poisson_seconds embargo_duration{dandelionpp_embargo_average};
    const auto now = std::chrono::system_clock::now();
    uint64_t next_relay = uint64_t{std::numeric_limits<time_t>::max()};

    CRITICAL_REGION_LOCAL(m_transactions_lock);
    CRITICAL_REGION_LOCAL1(m_blockchain);
    LockedTXN lock(m_blockchain.get_db());
    for (const auto& hash : hashes)
    {
      bool was_just_broadcasted = false;
      try
      {
        txpool_tx_meta_t meta;
        if (m_blockchain.get_txpool_tx_meta(hash, meta))
        {
          // txes can be received as "stem" or "fluff" in either order
          const bool already_broadcasted = meta.matches(relay_category::broadcasted);
          meta.upgrade_relay_method(method);
          meta.relayed = true;

          if (meta.dandelionpp_stem)
            meta.last_relayed_time = std::chrono::system_clock::to_time_t(now + embargo_duration());

          // A late local send callback must preserve the existing forwarding deadline.
          if (meta.dandelionpp_stem || meta.is_forwarding)
            next_relay = std::min(next_relay, meta.last_relayed_time);
          else
            meta.last_relayed_time = std::chrono::system_clock::to_time_t(now);

          m_blockchain.update_txpool_tx(hash, meta);
          // wait until db update succeeds to ensure tx is visible in the pool
          was_just_broadcasted = !already_broadcasted && meta.matches(relay_category::broadcasted);

          if (was_just_broadcasted)
            // Make sure the tx gets re-added with an updated time
            add_tx_to_transient_lists(hash, meta.fee / (double)meta.weight, std::chrono::system_clock::to_time_t(now), false/*sensitive*/);
        }
      }
      catch (const std::exception &e)
      {
        MERROR("Failed to update txpool transaction metadata: " << e.what());
        // continue
      }
      just_broadcasted.emplace_back(was_just_broadcasted);
    }
    lock.commit();
    set_if_less(m_next_check, time_t(next_relay));
  }
  //---------------------------------------------------------------------------------
  size_t tx_memory_pool::get_transactions_count(bool include_sensitive) const
  {
    CRITICAL_REGION_LOCAL(m_transactions_lock);
    CRITICAL_REGION_LOCAL1(m_blockchain);
    return m_blockchain.get_txpool_tx_count(include_sensitive);
  }
  //---------------------------------------------------------------------------------
  void tx_memory_pool::get_transactions(std::vector<transaction>& txs, bool include_sensitive) const
  {
    CRITICAL_REGION_LOCAL(m_transactions_lock);
    CRITICAL_REGION_LOCAL1(m_blockchain);
    const relay_category category = include_sensitive ? relay_category::all : relay_category::broadcasted;
    txs.reserve(m_blockchain.get_txpool_tx_count(include_sensitive));
    m_blockchain.for_all_txpool_txes([&txs](const crypto::hash &txid, const txpool_tx_meta_t &meta, const cryptonote::blobdata_ref *bd){
      transaction tx;
      if (!(meta.pruned ? parse_and_validate_tx_base_from_blob(*bd, tx) : parse_and_validate_tx_from_blob(*bd, tx)))
      {
        MERROR("Failed to parse tx from txpool");
        // continue
        return true;
      }
      tx.set_hash(txid);
      txs.push_back(std::move(tx));
      return true;
    }, true, category);
  }
  //------------------------------------------------------------------
  void tx_memory_pool::get_transaction_hashes(std::vector<crypto::hash>& txs, bool include_sensitive) const
  {
    CRITICAL_REGION_LOCAL(m_transactions_lock);
    CRITICAL_REGION_LOCAL1(m_blockchain);
    const relay_category category = include_sensitive ? relay_category::all : relay_category::broadcasted;
    txs.reserve(m_blockchain.get_txpool_tx_count(include_sensitive));
    m_blockchain.for_all_txpool_txes([&txs](const crypto::hash &txid, const txpool_tx_meta_t &meta, const cryptonote::blobdata_ref *bd){
      txs.push_back(txid);
      return true;
    }, false, category);
  }
  //------------------------------------------------------------------
  bool tx_memory_pool::get_pool_info(time_t start_time, bool include_sensitive, size_t max_tx_count, std::vector<std::pair<crypto::hash, tx_details>>& added_txs, std::vector<crypto::hash>& remaining_added_txids, std::vector<crypto::hash>& removed_txs, bool& incremental) const
  {
    CRITICAL_REGION_LOCAL(m_transactions_lock);
    CRITICAL_REGION_LOCAL1(m_blockchain);

    incremental = true;
    if (start_time == (time_t)0)
    {
      // Giving no start time means give back whole pool
      incremental = false;
    }
    else if ((m_added_txs_start_time != (time_t)0) && (m_removed_txs_start_time != (time_t)0))
    {
      if ((start_time <= m_added_txs_start_time) || (start_time <= m_removed_txs_start_time))
      {
        // If either of the two lists do not go back far enough it's not possible to
        // deliver incremental pool info
        incremental = false;
      }
      // The check uses "<=": We cannot be sure to have ALL txs exactly at start_time, only AFTER that time
    }
    else
    {
      // Some incremental info still missing completely
      incremental = false;
    }

    added_txs.clear();
    remaining_added_txids.clear();
    removed_txs.clear();

    if (!incremental)
      LOG_PRINT_L2("Giving back the whole pool");

    // If incremental, handle removed TXIDs first since it's important that txs are removed
    // from synchronizers' pools.
    if (incremental)
    {
      std::multimap<time_t, removed_tx_info>::const_iterator rit = m_removed_txs_by_time.lower_bound(start_time);
      while (rit != m_removed_txs_by_time.end())
      {
        if (include_sensitive || !rit->second.sensitive)
        {
          removed_txs.push_back(rit->second.txid);
        }
        ++rit;
      }
    }

    // Build a list of TXIDs that we want information for eventually.  When `!incremental`, we might
    // collect TXIDs that have already left the pool which will cause a followup RPC call that
    // fetches non-existent txs, but that's *okay* since a non-incremental caller probably doesn't
    // care about being incredibly efficient. This problem is also unavoidable anyways if we need to
    // ever return anything inside `remaining_added_txids`, since those txs might have left the mempool
    // by the time the followup RPC call reaches the daemon
    std::vector<crypto::hash> txids;
    txids.reserve(m_added_txs_by_id.size());
    for (const auto &pit : m_added_txs_by_id)
    {
      if (!include_sensitive && pit.second.sensitive)
        continue;
      const bool relevant_txid{!incremental || pit.second.receive_time >= start_time};
      if (relevant_txid)
        txids.push_back(pit.first);
    }

    // Perform TX info fetch, limited to max_tx_count.
    if (!txids.empty())
    {
      if (!get_transactions_info(epee::to_span(txids),
                                 added_txs,
                                 include_sensitive,
                                 max_tx_count))
        return false;
    }

    // Populate `remaining_added_txids` with all TXIDs in `txids` and not in `added_txs`
    if (added_txs.size() < txids.size())
    {
      // 1. Create a set of added IDs for fast lookup
      std::unordered_set<crypto::hash> added_set;
      for (const auto& tx : added_txs) {
        added_set.insert(tx.first);
      }

      // 2. Iterate the original list. If not in set, it is "remaining".
      remaining_added_txids.reserve(txids.size() - added_txs.size());
      for (const auto& id : txids) {
        if (added_set.find(id) == added_set.end()) {
          remaining_added_txids.push_back(id);
        }
      }
    }

    return true;
  }
  //------------------------------------------------------------------
  void tx_memory_pool::get_transaction_backlog(std::vector<tx_backlog_entry>& backlog, bool include_sensitive) const
  {
    CRITICAL_REGION_LOCAL(m_transactions_lock);
    CRITICAL_REGION_LOCAL1(m_blockchain);
    const uint64_t now = time(NULL);
    const relay_category category = include_sensitive ? relay_category::all : relay_category::broadcasted;
    backlog.reserve(m_blockchain.get_txpool_tx_count(include_sensitive));
    m_blockchain.for_all_txpool_txes([&backlog, now](const crypto::hash &txid, const txpool_tx_meta_t &meta, const cryptonote::blobdata_ref *bd){
      const uint64_t age = now >= meta.receive_time ? now - meta.receive_time : 0;
      backlog.push_back({meta.weight, meta.fee, age});
      return true;
    }, false, category);
  }
  //------------------------------------------------------------------
  void tx_memory_pool::get_transaction_stats(struct txpool_stats& stats, bool include_sensitive) const
  {
    CRITICAL_REGION_LOCAL(m_transactions_lock);
    CRITICAL_REGION_LOCAL1(m_blockchain);
    const uint64_t now = time(NULL);
    const relay_category category = include_sensitive ? relay_category::all : relay_category::broadcasted;
    std::map<uint64_t, txpool_histo> agebytes;
    stats.txs_total = m_blockchain.get_txpool_tx_count(include_sensitive);
    std::vector<uint32_t> weights;
    weights.reserve(stats.txs_total);
    m_blockchain.for_all_txpool_txes([&stats, &weights, now, &agebytes](const crypto::hash &txid, const txpool_tx_meta_t &meta, const cryptonote::blobdata_ref *bd){
      weights.push_back(meta.weight);
      stats.bytes_total += meta.weight;
      if (!stats.bytes_min || meta.weight < stats.bytes_min)
        stats.bytes_min = meta.weight;
      if (meta.weight > stats.bytes_max)
        stats.bytes_max = meta.weight;
      if (!meta.relayed)
        stats.num_not_relayed++;
      stats.fee_total += meta.fee;
      const uint64_t receive_time = std::min(meta.receive_time, now);
      if (!stats.oldest || receive_time < stats.oldest)
        stats.oldest = receive_time;
      if (receive_time < now - 600)
        stats.num_10m++;
      if (meta.last_failed_height)
        stats.num_failing++;
      const uint64_t age = now - receive_time + (now == receive_time);
      agebytes[age].txs++;
      agebytes[age].bytes += meta.weight;
      if (meta.double_spend_seen)
        ++stats.num_double_spends;
      return true;
    }, false, category);

    stats.bytes_med = epee::misc_utils::median(weights);
    if (stats.txs_total > 1)
    {
      /* looking for 98th percentile */
      size_t end = stats.txs_total * 0.02;
      uint64_t delta, factor;
      std::map<uint64_t, txpool_histo>::iterator it, i2;
      if (end)
      {
        /* If enough txs, spread the first 98% of results across
         * the first 9 bins, drop final 2% in last bin.
         */
        it = agebytes.end();
        size_t cumulative_num = 0;
        /* Since agebytes is not empty and end is nonzero, the
         * below loop can always run at least once.
         */
        do {
          --it;
          cumulative_num += it->second.txs;
        } while (it != agebytes.begin() && cumulative_num < end);
        stats.histo_98pc = it->first;
        factor = 9;
        delta = it->first;
        stats.histo.resize(10);
      } else
      {
        /* If not enough txs, don't reserve the last slot;
         * spread evenly across all 10 bins.
         */
        stats.histo_98pc = 0;
        it = agebytes.end();
        factor = stats.txs_total > 9 ? 10 : stats.txs_total;
        delta = now - stats.oldest;
        stats.histo.resize(factor);
      }
      if (!delta)
        delta = 1;
      for (i2 = agebytes.begin(); i2 != it; i2++)
      {
        size_t i = (i2->first * factor - 1) / delta;
        stats.histo[i].txs += i2->second.txs;
        stats.histo[i].bytes += i2->second.bytes;
      }
      for (; i2 != agebytes.end(); i2++)
      {
        stats.histo[factor].txs += i2->second.txs;
        stats.histo[factor].bytes += i2->second.bytes;
      }
    }
  }
  //------------------------------------------------------------------
  //TODO: investigate whether boolean return is appropriate
  bool tx_memory_pool::get_transactions_and_spent_keys_info(std::vector<tx_info>& tx_infos, std::vector<spent_key_image_info>& key_image_infos) const
  {
    CRITICAL_REGION_LOCAL(m_transactions_lock);
    CRITICAL_REGION_LOCAL1(m_blockchain);
    const size_t count = m_blockchain.get_txpool_tx_count(true);
    tx_infos.reserve(count);
    key_image_infos.reserve(count);
    m_blockchain.for_all_txpool_txes([&tx_infos, key_image_infos](const crypto::hash &txid, const txpool_tx_meta_t &meta, const cryptonote::blobdata_ref *bd){
      tx_info txi;
      txi.id_hash = epee::string_tools::pod_to_hex(txid);
      txi.tx_blob = blobdata(bd->data(), bd->size());
      transaction tx;
      if (!(meta.pruned ? parse_and_validate_tx_base_from_blob(*bd, tx) : parse_and_validate_tx_from_blob(*bd, tx)))
      {
        MERROR("Failed to parse tx from txpool");
        // continue
        return true;
      }
      tx.set_hash(txid);
      txi.tx_json = obj_to_json_str(tx);
      txi.blob_size = bd->size();
      txi.weight = meta.weight;
      txi.fee = meta.fee;
      txi.kept_by_block = meta.kept_by_block;
      txi.max_used_block_height = meta.max_used_block_height;
      txi.max_used_block_id_hash = epee::string_tools::pod_to_hex(meta.max_used_block_id);
      txi.last_failed_height = meta.last_failed_height;
      txi.last_failed_id_hash = epee::string_tools::pod_to_hex(meta.last_failed_id);
      txi.receive_time = meta.receive_time;
      txi.relayed = meta.relayed;
      txi.last_relayed_time = meta.dandelionpp_stem ? 0 : meta.last_relayed_time;
      txi.do_not_relay = meta.do_not_relay;
      txi.double_spend_seen = meta.double_spend_seen;
      tx_infos.push_back(std::move(txi));
      return true;
    }, true, relay_category::all);

    for (auto ki_it = m_spent_key_images.left.begin(); ki_it != m_spent_key_images.left.end();) {
      const crypto::key_image& k_image = ki_it->first;
      const auto ki_range = m_spent_key_images.left.equal_range(k_image);
      assert(ki_range.first == ki_it);
      assert(ki_range.first != ki_range.second);
      spent_key_image_info ki;
      ki.id_hash = epee::string_tools::pod_to_hex(k_image);
      for (; ki_it != ki_range.second; ++ki_it)
      {
        const crypto::hash &tx_id_hash = ki_it->second;
        if (m_blockchain.txpool_tx_matches_category(tx_id_hash, relay_category::all))
          ki.txs_hashes.push_back(epee::string_tools::pod_to_hex(tx_id_hash));
      }

      // Only return key images for which we have at least one tx that we can show for them
      if (!ki.txs_hashes.empty())
        key_image_infos.push_back(std::move(ki));
    }
    return true;
  }
  //---------------------------------------------------------------------------------
  bool tx_memory_pool::get_pool_for_rpc(std::vector<cryptonote::rpc::tx_in_pool>& tx_infos, cryptonote::rpc::key_images_with_tx_hashes& key_image_infos) const
  {
    CRITICAL_REGION_LOCAL(m_transactions_lock);
    CRITICAL_REGION_LOCAL1(m_blockchain);
    tx_infos.reserve(m_blockchain.get_txpool_tx_count());
    key_image_infos.reserve(m_blockchain.get_txpool_tx_count());
    m_blockchain.for_all_txpool_txes([&tx_infos, key_image_infos](const crypto::hash &txid, const txpool_tx_meta_t &meta, const cryptonote::blobdata_ref *bd){
      cryptonote::rpc::tx_in_pool txi;
      txi.tx_hash = txid;
      if (!(meta.pruned ? parse_and_validate_tx_base_from_blob(*bd, txi.tx) : parse_and_validate_tx_from_blob(*bd, txi.tx)))
      {
        MERROR("Failed to parse tx from txpool");
        // continue
        return true;
      }
      txi.tx.set_hash(txid);
      txi.blob_size = bd->size();
      txi.weight = meta.weight;
      txi.fee = meta.fee;
      txi.kept_by_block = meta.kept_by_block;
      txi.max_used_block_height = meta.max_used_block_height;
      txi.max_used_block_hash = meta.max_used_block_id;
      txi.last_failed_block_height = meta.last_failed_height;
      txi.last_failed_block_hash = meta.last_failed_id;
      txi.receive_time = meta.receive_time;
      txi.relayed = meta.relayed;
      txi.last_relayed_time = meta.dandelionpp_stem ? 0 : meta.last_relayed_time;
      txi.do_not_relay = meta.do_not_relay;
      txi.double_spend_seen = meta.double_spend_seen;
      tx_infos.push_back(txi);
      return true;
    }, true, relay_category::broadcasted);

    for (auto ki_it = m_spent_key_images.left.begin(); ki_it != m_spent_key_images.left.end();) {
      const crypto::key_image& k_image = ki_it->first;
      const auto ki_range = m_spent_key_images.left.equal_range(k_image);
      assert(ki_range.first == ki_it);
      assert(ki_range.first != ki_range.second);
      std::vector<crypto::hash> tx_hashes;
      for (; ki_it != ki_range.second; ++ki_it)
      {
        const crypto::hash &tx_id_hash = ki_it->second;
        if (m_blockchain.txpool_tx_matches_category(tx_id_hash, relay_category::broadcasted))
          tx_hashes.push_back(tx_id_hash);
      }

      if (!tx_hashes.empty())
        key_image_infos[k_image] = std::move(tx_hashes);

    }
    return true;
  }
  //---------------------------------------------------------------------------------
  bool tx_memory_pool::check_for_key_images(const std::vector<crypto::key_image>& key_images, std::vector<bool>& spent) const
  {
    CRITICAL_REGION_LOCAL(m_transactions_lock);
    CRITICAL_REGION_LOCAL1(m_blockchain);

    spent.clear();

    for (const auto& image : key_images)
    {
      bool is_spent = false;
      const auto ki_range = m_spent_key_images.left.equal_range(image);
      for (auto ki_it = ki_range.first; ki_it != ki_range.second; ++ki_it)
        is_spent |= m_blockchain.txpool_tx_matches_category(ki_it->second, relay_category::broadcasted);
      spent.push_back(is_spent);
    }

    return true;
  }
  //---------------------------------------------------------------------------------
  bool tx_memory_pool::get_transaction(const crypto::hash& id, cryptonote::blobdata& txblob, relay_category tx_category) const
  {
    // WARNING: this function does not take m_blockchain_lock, and thus should only call read only
    // m_db functions which do not depend on one another (ie, no getheight + gethash(height-1), as
    // well as not accessing class members, even read only (ie, m_invalid_blocks). The caller must
    // lock if it is otherwise needed.
    try
    {
      return m_blockchain.get_txpool_tx_blob(id, txblob, tx_category);
    }
    catch (const std::exception &e)
    {
      return false;
    }
  }
  //---------------------------------------------------------------------------------
  bool tx_memory_pool::on_blockchain_inc(uint64_t new_block_height, const crypto::hash& top_block_id)
  {
    CRITICAL_REGION_LOCAL(m_transactions_lock);
    m_input_cache.clear();
    m_parsed_tx_cache.clear();
    return true;
  }
  //---------------------------------------------------------------------------------
  bool tx_memory_pool::on_blockchain_dec(uint64_t new_block_height, const crypto::hash& top_block_id)
  {
    CRITICAL_REGION_LOCAL(m_transactions_lock);
    m_input_cache.clear();
    m_parsed_tx_cache.clear();
    return true;
  }
  //---------------------------------------------------------------------------------
  bool tx_memory_pool::have_tx(const crypto::hash &id, relay_category tx_category) const
  {
    // WARNING: this function does not take m_blockchain_lock, and thus should only call read only
    // m_db functions which do not depend on one another (ie, no getheight + gethash(height-1), as
    // well as not accessing class members, even read only (ie, m_invalid_blocks). The caller must
    // lock if it is otherwise needed.
    return m_blockchain.get_db().txpool_has_tx(id, tx_category);
  }
  //---------------------------------------------------------------------------------
  bool tx_memory_pool::have_tx_keyimges_as_spent(const transaction& tx, const crypto::hash& txid) const
  {
    CRITICAL_REGION_LOCAL(m_transactions_lock);
    CRITICAL_REGION_LOCAL1(m_blockchain);
    for(const auto& in: tx.vin)
    {
      if (in.type() != typeid(txin_to_key))
        continue;
      const auto &tokey_in = boost::get<txin_to_key>(in);
      if(have_tx_keyimg_as_spent(tokey_in.k_image, txid))
         return true;
    }
    return false;
  }
  //---------------------------------------------------------------------------------
  bool tx_memory_pool::have_tx_keyimg_as_spent(const crypto::key_image& key_im, const crypto::hash& txid) const
  {
    CRITICAL_REGION_LOCAL(m_transactions_lock);
    const auto ki_range = m_spent_key_images.left.equal_range(key_im);
    for (auto ki_it = ki_range.first; ki_it != ki_range.second; ++ki_it)
    {
      // If another tx is using the key image, always return as spent.
      // See `insert_key_images`.
      if (ki_it->second != txid || m_blockchain.txpool_tx_matches_category(txid, relay_category::legacy))
        return true;
    }
    return false;
  }
  //---------------------------------------------------------------------------------
  void tx_memory_pool::lock() const
  {
    m_transactions_lock.lock();
  }
  //---------------------------------------------------------------------------------
  void tx_memory_pool::unlock() const
  {
    m_transactions_lock.unlock();
  }
  //---------------------------------------------------------------------------------
  bool tx_memory_pool::check_tx_inputs(const std::function<cryptonote::transaction&(void)> &get_tx,
    const crypto::hash &txid,
    crypto::hash &valid_input_verification_id_inout,
    crypto::hash &invalid_input_verification_id_inout,
    uint64_t &max_used_block_height,
    crypto::hash &max_used_block_id,
    tx_verification_context &tvc,
    bool kept_by_block) const
  {
    if (!kept_by_block)
    {
      const std::unordered_map<crypto::hash, std::tuple<bool, tx_verification_context, uint64_t, crypto::hash>>::const_iterator i = m_input_cache.find(txid);
      if (i != m_input_cache.end())
      {
        max_used_block_height = std::get<2>(i->second);
        max_used_block_id = std::get<3>(i->second);
        tvc = std::get<1>(i->second);
        return std::get<0>(i->second);
      }
    }
    bool ret = m_blockchain.check_tx_inputs(get_tx(), max_used_block_height, max_used_block_id, tvc, valid_input_verification_id_inout, invalid_input_verification_id_inout, kept_by_block);
    if (!kept_by_block)
      m_input_cache.insert(std::make_pair(txid, std::make_tuple(ret, tvc, max_used_block_height, max_used_block_id)));
    return ret;
  }
  //---------------------------------------------------------------------------------
  bool tx_memory_pool::is_transaction_ready_to_go(txpool_tx_meta_t& txd,
    const crypto::hash &txid,
    const uint8_t hf_version) const
  {
    // NOTE: needs blockchain lock to be held

    auto lazy_tx = [this, &txid, tx = transaction(), parsed = false]() mutable
      -> transaction&
    {
      if (!parsed)
      {
        const cryptonote::blobdata txblob = this->m_blockchain.get_txpool_tx_blob(txid, relay_category::all);
        if (!parse_and_validate_tx_from_blob(txblob, tx))
          throw std::runtime_error("failed to parse transaction blob");
        tx.set_hash(txid);
        parsed = true;
      }
      return tx;
    };

    const std::uint64_t top_block_height{m_blockchain.get_current_blockchain_height() - 1};
    const crypto::hash top_block_hash{m_blockchain.get_block_id_by_height(top_block_height)};

    if (txd.last_failed_id == top_block_hash)
      return false; // we are already sure that this tx isn't passing for this exact chain
    if (txd.nic_failed_hf_version == hf_version)
      return false; // we are already sure that this tx isn't passing for this HF version

    crypto::hash invalid_input_verification_id = crypto::null_hash;
    const auto invalid_input_it = m_invalid_input_verification_ids.find(txid);
    if (invalid_input_it != m_invalid_input_verification_ids.end())
      invalid_input_verification_id = invalid_input_it->second;

    tx_verification_context tvc{};

    // try verify non-input consensus rules if not already verified for *current* HF version
    const bool unverified = txd.nic_verified_hf_version != hf_version;
    if (unverified)
    {
      const bool should_skip = m_blockchain.get_current_hard_fork_version() != hf_version;
      if (should_skip)
        return false;

      if (!ver_non_input_consensus(lazy_tx(), tvc, hf_version))
      {
        txd.nic_failed_hf_version = hf_version;
        txd.last_failed_height = top_block_height;
        txd.last_failed_id = top_block_hash;
        return false;
      }
      txd.nic_verified_hf_version = hf_version;
    }

    // try verify input consensus rules using potentially cached verID, setting verID on success
    if (!check_tx_inputs([&lazy_tx]()->cryptonote::transaction&{ return lazy_tx(); },
      txid,
      txd.valid_input_verification_id,
      invalid_input_verification_id,
      txd.max_used_block_height,
      txd.max_used_block_id,
      tvc))
    {
      txd.last_failed_height = top_block_height;
      txd.last_failed_id = top_block_hash;

      // The tx is in the pool with an invalid input verID, cache it
      if (invalid_input_verification_id != crypto::null_hash)
        m_invalid_input_verification_ids[txid] = invalid_input_verification_id;

      return false;
    }

    //transaction is ok.
    return true;
  }
  //---------------------------------------------------------------------------------
  void tx_memory_pool::mark_double_spend(const transaction &tx)
  {
    CRITICAL_REGION_LOCAL(m_transactions_lock);
    CRITICAL_REGION_LOCAL1(m_blockchain);
    bool changed = false;
    std::vector<crypto::hash> changed_txids;
    LockedTXN lock(m_blockchain.get_db());
    for(size_t i = 0; i!= tx.vin.size(); i++)
    {
      CHECKED_GET_SPECIFIC_VARIANT(tx.vin[i], const txin_to_key, itk, void());
      const auto ki_range = m_spent_key_images.left.equal_range(itk.k_image);
      for (auto ki_it = ki_range.first; ki_it != ki_range.second; ++ki_it)
      {
          const crypto::hash &txid = ki_it->second;
          txpool_tx_meta_t meta;
          if (!m_blockchain.get_txpool_tx_meta(txid, meta))
          {
            MERROR("Failed to find tx meta in txpool");
            // continue, not fatal
            continue;
          }
          if (!meta.double_spend_seen)
          {
            MDEBUG("Marking " << txid << " as double spending " << itk.k_image);
            meta.double_spend_seen = true;
            changed = true;
            changed_txids.push_back(txid);
            try
            {
              m_blockchain.update_txpool_tx(txid, meta);
            }
            catch (const std::exception &e)
            {
              changed_txids.pop_back();
              MERROR("Failed to update tx meta: " << e.what());
              // continue, not fatal
            }
          }
      }
    }
    lock.commit();
    if (!changed_txids.empty())
    {
      // Include updated metadata in incremental pool replies.
      const time_t now = time(NULL);
      for (const auto &txid : changed_txids)
      {
        const auto it = m_added_txs_by_id.find(txid);
        if (it != m_added_txs_by_id.end())
          it->second.receive_time = now;
      }
    }
    if (changed)
      ++m_cookie;
  }
  //---------------------------------------------------------------------------------
  std::string tx_memory_pool::print_pool(bool short_format) const
  {
    std::stringstream ss;
    CRITICAL_REGION_LOCAL(m_transactions_lock);
    CRITICAL_REGION_LOCAL1(m_blockchain);
    m_blockchain.for_all_txpool_txes([&ss, short_format](const crypto::hash &txid, const txpool_tx_meta_t &meta, const cryptonote::blobdata_ref *txblob) {
      ss << "id: " << txid << std::endl;
      if (!short_format) {
        cryptonote::transaction tx;
        if (!(meta.pruned ? parse_and_validate_tx_base_from_blob(*txblob, tx) : parse_and_validate_tx_from_blob(*txblob, tx)))
        {
          MERROR("Failed to parse tx from txpool");
          return true; // continue
        }
        ss << obj_to_json_str(tx) << std::endl;
      }
      ss << "blob_size: " << (short_format ? "-" : std::to_string(txblob->size())) << std::endl
        << "weight: " << meta.weight << std::endl
        << "fee: " << print_money(meta.fee) << std::endl
        << "kept_by_block: " << (meta.kept_by_block ? 'T' : 'F') << std::endl
        << "is_local" << (meta.is_local ? 'T' : 'F') << std::endl
        << "double_spend_seen: " << (meta.double_spend_seen ? 'T' : 'F') << std::endl
        << "max_used_block_height: " << meta.max_used_block_height << std::endl
        << "max_used_block_id: " << meta.max_used_block_id << std::endl
        << "last_failed_height: " << meta.last_failed_height << std::endl
        << "last_failed_id: " << meta.last_failed_id << std::endl;
      return true;
    }, !short_format, relay_category::all);

    return ss.str();
  }
  //---------------------------------------------------------------------------------
  //TODO: investigate whether boolean return is appropriate
  bool tx_memory_pool::get_block_template_backlog(const size_t median_weight,
    const uint64_t already_generated_coins,
    const uint8_t version/*AKA hf_version*/,
    const float overpick,
    const bool include_sensitive,
    std::vector<tx_block_template_backlog_entry> &selected_backlog)
  {
    selected_backlog.clear();

    CHECK_AND_ASSERT_MES(overpick >= 0, false, "Block template blocklog overpick cannot be negative");
    CHECK_AND_ASSERT_MES(overpick <= 100, false, "Block template blocklog overpick should be less than 10000%");

    CRITICAL_REGION_LOCAL(m_transactions_lock);
    CRITICAL_REGION_LOCAL1(m_blockchain);

    uint64_t best_coinbase = 0;
    uint64_t total_weight = 0;
    uint64_t fee = 0;

    //baseline empty block
    if (!get_block_reward(median_weight, total_weight, already_generated_coins, best_coinbase, version))
    {
      MERROR("Failed to get block reward for empty block");
      return false;
    }

    static_assert(MAX_HF_VERSION == 16, "Check below weights and limits");
    const relay_category category = include_sensitive ? relay_category::legacy : relay_category::broadcasted;
    const size_t max_total_weight_pre_v5 = (130 * median_weight) / 100;
    const size_t max_total_weight_v5 = 2 * median_weight;
    const size_t consensus_max_total_weight = version >= 5 ? max_total_weight_v5 : max_total_weight_pre_v5;
    size_t max_total_weight = consensus_max_total_weight
      + static_cast<size_t>(overpick * consensus_max_total_weight);
    const uint64_t reference_tx_weight = DYNAMIC_FEE_REFERENCE_TRANSACTION_WEIGHT;
    constexpr size_t min_tx_size_approx = 1200;

    selected_backlog.reserve(std::min<size_t>(2 * median_weight / min_tx_size_approx, CRYPTONOTE_MAX_TX_PER_BLOCK));

    std::unordered_set<crypto::key_image> k_images;

    LOG_PRINT_L2("Filling block template, median weight " << median_weight << ", " << m_txs_by_fee_and_receive_time.size() << " txes in the pool");

    LockedTXN lock(m_blockchain.get_db());

    auto sorted_it = m_txs_by_fee_and_receive_time.begin();
    bool tentative_break = false;
    for (; sorted_it != m_txs_by_fee_and_receive_time.end(); ++sorted_it)
    {
      if (tentative_break)
      {
        if (selected_backlog.size() && total_weight + reference_tx_weight > max_total_weight)
          break; // there is not much room left, and last tx breaches the limit, so next txs will probably too
        tentative_break = false;
      }

      const crypto::hash &txid = sorted_it->get_right();
      txpool_tx_meta_t meta;
      if (!m_blockchain.get_txpool_tx_meta(txid, meta))
      {
        static bool warned = false;
        if (!warned)
          MERROR("  failed to find tx meta: " << txid << " (will only print once)");
        warned = true;
        continue;
      }
      LOG_PRINT_L2("Considering " << txid << ", weight " << meta.weight << ", current block weight "
        << total_weight << "/" << max_total_weight << ", current coinbase "
        << print_money(best_coinbase) << ", relay method " << (unsigned)meta.get_relay_method());

      if (!meta.matches(category) && !(m_mine_stem_txes && meta.get_relay_method() == relay_method::stem))
      {
        LOG_PRINT_L2("  tx relay method is " << (unsigned)meta.get_relay_method());
        continue;
      }
      if (meta.pruned)
      {
        LOG_PRINT_L2("  tx is pruned");
        continue;
      }

      // Cannot exceed max weight limit we set (may be greater than the block weight limit, depending on `overpick`)
      if (max_total_weight < total_weight + meta.weight)
      {
        LOG_PRINT_L2("  would exceed maximum block weight");
        tentative_break = true;
        continue;
      }

      uint64_t coinbase = 0;
      {
        // If we're getting lower coinbase tx, and not overpicking,
        // stop including more tx. If overpicking, set `tentative_break`, which
        // will trigger a re-calculation of `max_total_weight` next loop.
        uint64_t block_reward;
        if(!get_block_reward(median_weight, total_weight + meta.weight, already_generated_coins, block_reward, version))
        {
          block_reward = 0;
          tentative_break = true;
          if (0 == overpick)
          {
            LOG_PRINT_L2("  would exceed maximum block weight");
            continue;
          }
        }
        else
        {
          coinbase = block_reward + fee + meta.fee;
          if (coinbase < best_coinbase)
          {
            tentative_break = true;
            if (0 == overpick)
            {
              LOG_PRINT_L2("  would decrease coinbase to " << print_money(coinbase));
              continue;
            }
          }
        }
      }

      // Skip transactions that are not ready to be
      // included into the blockchain or that are
      // missing key images
      const cryptonote::txpool_tx_meta_t original_meta = meta;
      bool ready = false;
      try
      {
        ready = is_transaction_ready_to_go(meta, txid, version);
      }
      catch (const std::exception &e)
      {
        MERROR("Failed to check transaction readiness: " << e.what());
        // continue, not fatal
      }
      const uint8_t blockchain_hf_version = m_blockchain.get_current_hard_fork_version();
      if (version == blockchain_hf_version && memcmp(&original_meta, &meta, sizeof(meta)))
      {
        try
        {
          m_blockchain.update_txpool_tx(txid, meta);
        }
        catch (const std::exception &e)
        {
          MERROR("Failed to update tx meta: " << e.what());
          // continue, not fatal
        }
      }
      if (!ready)
      {
        LOG_PRINT_L2("  not ready to go");
        continue;
      }

      // Test key images do not conflict w/ other txs' key images in the template
      std::unordered_set<crypto::key_image> tx_k_images;
      const auto tx_ki_range = m_spent_key_images.right.equal_range(txid);
      bool has_ki_conflict = false;
      for (auto ki_it = tx_ki_range.first; ki_it != tx_ki_range.second; ++ki_it)
      {
        const crypto::key_image &ki = ki_it->second;
        if (k_images.count(ki))
        {
          has_ki_conflict = true;
          break;
        }
        tx_k_images.insert(ki_it->second);
      }

      if (has_ki_conflict)
      {
        LOG_PRINT_L2("  key images already seen");
        continue;
      }

      if (tentative_break && overpick > 0)
      {
        // If overpicking, set weight limit as overpick ratio against optimal, which is the lowest
        // `total_weight` value when `tentative_break` is tripped
        max_total_weight = std::min<size_t>(max_total_weight, total_weight * (1 + overpick));
      }

      selected_backlog.push_back(tx_block_template_backlog_entry{txid, meta.weight, meta.fee});
      total_weight += meta.weight;
      fee += meta.fee;
      best_coinbase = std::max(best_coinbase, coinbase);
      k_images.merge(tx_k_images);
      LOG_PRINT_L2("  added, new block weight " << total_weight << "/" << max_total_weight << ", coinbase " << print_money(best_coinbase));
    }
    lock.commit();

    LOG_PRINT_L2("Block template backlog filled with " << selected_backlog.size() << " txes, weight "
        << total_weight << "/" << max_total_weight << ", coinbase " << print_money(best_coinbase)
        << " (including " << print_money(fee) << " in fees)");
    return true;
  }
  //---------------------------------------------------------------------------------
  void tx_memory_pool::add_tx_to_transient_lists(const crypto::hash& txid, double fee, time_t receive_time, bool sensitive)
  {

    time_t now = time(NULL);
    const std::unordered_map<crypto::hash, added_tx_info>::iterator it = m_added_txs_by_id.find(txid);
    if (it == m_added_txs_by_id.end())
    {
       m_added_txs_by_id[txid] = {now, sensitive};
    }
    else
    {
      // This tx was already added to the map earlier, probably because then it was in the "stem"
      // phase of Dandelion++ and now is in the "fluff" phase i.e. got broadcasted: We have to set
      // a new time for clients that are not allowed to see sensitive txs to make sure they will
      // see it now if they query incrementally
      it->second.receive_time = now;
      it->second.sensitive = sensitive;

      auto sorted_it = find_tx_in_sorted_container(txid);
      if (sorted_it == m_txs_by_fee_and_receive_time.end())
      {
        MDEBUG("Re-adding tx " << txid << " to tx pool, but it was not found in the sorted txs container");
      }
      else
      {
        m_txs_by_fee_and_receive_time.erase(sorted_it);
      }
    }
    auto insert_result = m_txs_by_fee_and_receive_time.insert(sorted_tx_container::value_type(std::pair<double, time_t>(fee, receive_time), txid));

    if (!insert_result.second) {
        MERROR("Failed to add txid " << txid << " to the m_txs_by_fee_and_receive_time");
    }

    // Don't check for "resurrected" txs in case of reorgs i.e. don't check in 'm_removed_txs_by_time'
    // whether we have that txid there and if yes remove it; this results in possible duplicates
    // where we return certain txids as deleted AND in the pool at the same time which requires
    // clients to process deleted ones BEFORE processing pool txs
    if (m_added_txs_start_time == (time_t)0)
    {
      m_added_txs_start_time = now;
    }
  }
  //---------------------------------------------------------------------------------
  void tx_memory_pool::remove_tx_from_transient_lists(const cryptonote::sorted_tx_container::iterator& sorted_it, const crypto::hash& txid, bool sensitive)
  {
    if (sorted_it == m_txs_by_fee_and_receive_time.end())
    {
      LOG_PRINT_L1("Removing tx " << txid << " from tx pool, but it was not found in the sorted txs container!");
    }
    else
    {
      m_txs_by_fee_and_receive_time.erase(sorted_it);
    }

    const std::unordered_map<crypto::hash, added_tx_info>::iterator it = m_added_txs_by_id.find(txid);
    if (it != m_added_txs_by_id.end())
    {
       m_added_txs_by_id.erase(it);
    }
    else
    {
      MDEBUG("Removing tx " << txid << " from tx pool, but it was not found in the map of added txs");
    }
    track_removed_tx(txid, sensitive);

    // Remove from invalid input cache (may not be present)
    m_invalid_input_verification_ids.erase(txid);
  }
  //---------------------------------------------------------------------------------
  void tx_memory_pool::track_removed_tx(const crypto::hash& txid, bool sensitive)
  {
    time_t now = time(NULL);
    m_removed_txs_by_time.insert(std::make_pair(now, removed_tx_info{txid, sensitive}));
    MDEBUG("Transaction removed from pool: txid " << txid << ", total entries in removed list now " << m_removed_txs_by_time.size());
    if (m_removed_txs_start_time == (time_t)0)
    {
      m_removed_txs_start_time = now;
    }

    // Simple system to make sure the list of removed ids does not swell to an unmanageable size: Set
    // an absolute size limit plus delete entries that are x minutes old (which is ok because clients
    // will sync with sensible time intervals and should not ask for incremental info e.g. 1 hour back)
    const int MAX_REMOVED = 20000;
    if (m_removed_txs_by_time.size() > MAX_REMOVED)
    {
      auto erase_it = m_removed_txs_by_time.begin();
      std::advance(erase_it, MAX_REMOVED / 4 + 1);
      m_removed_txs_by_time.erase(m_removed_txs_by_time.begin(), erase_it);
      m_removed_txs_start_time = m_removed_txs_by_time.begin()->first;
      MDEBUG("Erased old transactions from big removed list, leaving " << m_removed_txs_by_time.size());
    }
    else
    {
      time_t earliest = now - (30 * 60);  // 30 minutes
      std::map<time_t, removed_tx_info>::iterator from, to;
      from = m_removed_txs_by_time.begin();
      to = m_removed_txs_by_time.lower_bound(earliest);
      int distance = std::distance(from, to);
      if (distance > 0)
      {
        m_removed_txs_by_time.erase(from, to);
        m_removed_txs_start_time = earliest;
        MDEBUG("Erased " << distance << " old transactions from removed list, leaving " << m_removed_txs_by_time.size());
      }
    }
  }
  //---------------------------------------------------------------------------------
  bool tx_memory_pool::init(size_t max_txpool_weight, bool mine_stem_txes)
  {
    CRITICAL_REGION_LOCAL(m_transactions_lock);
    CRITICAL_REGION_LOCAL1(m_blockchain);

    m_txpool_max_weight = max_txpool_weight ? max_txpool_weight : DEFAULT_TXPOOL_MAX_WEIGHT;
    m_txs_by_fee_and_receive_time.clear();
    m_added_txs_by_id.clear();
    m_added_txs_start_time = (time_t)0;
    m_removed_txs_by_time.clear();
    m_removed_txs_start_time = (time_t)0;
    m_spent_key_images.clear();
    m_txpool_weight = 0;
    std::vector<crypto::hash> remove;

    // first add the not kept by block, then the kept by block,
    // to avoid rejection due to key image collision
    for (int pass = 0; pass < 2; ++pass)
    {
      const bool kept = pass == 1;
      bool r = m_blockchain.for_all_txpool_txes([this, &remove, kept](const crypto::hash &txid, const txpool_tx_meta_t &meta, const cryptonote::blobdata_ref *bd) {
        if (!!kept != !!meta.kept_by_block)
          return true;
        cryptonote::transaction_prefix tx;
        if (!parse_and_validate_tx_prefix_from_blob(*bd, tx))
        {
          MWARNING("Failed to parse tx from txpool, removing");
          remove.push_back(txid);
          return true;
        }
        if (!insert_key_images(tx, txid, meta.get_relay_method()))
        {
          MFATAL("Failed to insert key images from txpool tx");
          return false;
        }
        add_tx_to_transient_lists(txid, meta.fee / (double)meta.weight, meta.receive_time, !meta.matches(relay_category::broadcasted));
        m_txpool_weight += meta.weight;
        return true;
      }, true, relay_category::all);
      if (!r)
        return false;
    }
    if (!remove.empty())
    {
      LockedTXN lock(m_blockchain.get_db());
      for (const auto &txid: remove)
      {
        try
        {
          m_blockchain.remove_txpool_tx(txid);
        }
        catch (const std::exception &e)
        {
          MWARNING("Failed to remove corrupt transaction: " << txid);
          // ignore error
        }
      }
      lock.commit();
    }

    m_mine_stem_txes = mine_stem_txes;
    m_cookie = 0;

    // Ignore deserialization error
    return true;
  }

  //---------------------------------------------------------------------------------
  bool tx_memory_pool::deinit()
  {
    return true;
  }
}

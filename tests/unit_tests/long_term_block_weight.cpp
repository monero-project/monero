// Copyright (c) 2019-2026, The Monero Project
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

#define IN_UNIT_TESTS

#include <cstring>
#include <unordered_map>
#include "gtest/gtest.h"
#include "cryptonote_core/blockchain.h"
#include "cryptonote_core/tx_pool.h"
#include "cryptonote_core/cryptonote_core.h"
#include "blockchain_db/testdb.h"
#include "file_io_utils.h"
#include "unit_tests_utils.h"

#define TEST_LONG_TERM_BLOCK_WEIGHT_WINDOW 5000

namespace
{

class TestDB: public cryptonote::BaseTestDB
{
private:
  struct block_t
  {
    size_t weight;
    uint64_t long_term_weight;
    uint32_t nonce;
  };

  struct tree_meta_t
  {
    uint64_t block_idx;
    uint64_t n_leaf_tuples;
  };

public:
  TestDB() { m_open = true; }
  mutable size_t long_term_weights_read = 0;

  using cryptonote::BaseTestDB::add_block;
  virtual void add_block( const cryptonote::block& blk
                        , size_t block_weight
                        , uint64_t long_term_block_weight
                        , const cryptonote::difficulty_type& cumulative_difficulty
                        , const uint64_t& coins_generated
                        , uint64_t num_rct_outs
                        , const crypto::hash& blk_hash
                        ) override {
    blocks.push_back({block_weight, long_term_block_weight, blk.nonce});
  }
  virtual uint64_t height() const override { return blocks.size(); }
  virtual size_t get_block_weight(const uint64_t &h) const override { return blocks[h].weight; }
  virtual uint64_t get_block_long_term_weight(const uint64_t &h) const override {
    ++long_term_weights_read;
    return blocks[h].long_term_weight;
  }
  virtual std::vector<uint64_t> get_block_weights(uint64_t start_height, size_t count) const override {
    std::vector<uint64_t> ret;
    ret.reserve(count);
    while (count-- && start_height < blocks.size()) ret.push_back(blocks[start_height++].weight);
    return ret;
  }
  virtual std::vector<uint64_t> get_long_term_block_weights(uint64_t start_height, size_t count) const override {
    std::vector<uint64_t> ret;
    ret.reserve(count);
    while (count-- && start_height < blocks.size()) ret.push_back(blocks[start_height++].long_term_weight);
    long_term_weights_read += ret.size();
    return ret;
  }
  virtual crypto::hash get_block_hash_from_height(const uint64_t &height) const override {
    crypto::hash hash = crypto::null_hash;
    const uint32_t nonce = blocks.at(height).nonce;
    std::memcpy(hash.data, &height, sizeof(height));
    std::memcpy(hash.data + sizeof(height), &nonce, sizeof(nonce));
    return hash;
  }
  bool block_exists(const crypto::hash &id, uint64_t *height) const override {
    uint64_t index;
    std::memcpy(&index, id.data, sizeof(index));
    if (index >= blocks.size() || get_block_hash_from_height(index) != id)
      return false;
    if (height)
      *height = index;
    return true;
  }
  bool get_alt_block_weights(const crypto::hash &id, cryptonote::alt_block_weights &out, cryptonote::block_header *header = nullptr) const override {
    const auto it = alt_weights.find(id);
    if (it == alt_weights.end() || header)
      return false;
    out = it->second;
    return true;
  }
  void set_alt_block_weights(const crypto::hash &id, const cryptonote::alt_block_weights &weights) override {
    alt_weights[id] = weights;
  }
  virtual crypto::hash top_block_hash(uint64_t *block_height = NULL) const override {
    uint64_t h = height();
    if (block_height)
      *block_height = h - 1;
    return h ? get_block_hash_from_height(h - 1) : crypto::null_hash;
  }
  virtual void pop_block(cryptonote::block &, std::vector<cryptonote::transaction> *) override { if (!blocks.empty()) { blocks.pop_back(); } if (!tree_metas.empty()) { tree_metas.pop_back(); } }
  virtual void save_tree_meta(const uint64_t block_idx, const uint64_t n_leaf_tuples, const std::vector<crypto::ec_point> &tree_edge) override { tree_metas.push_back(tree_meta_t{block_idx, n_leaf_tuples}); };
  virtual uint64_t get_tree_block_idx() const override { return tree_metas.size() ? tree_metas.back().block_idx : 0; };

private:
  std::vector<block_t> blocks;
  std::vector<tree_meta_t> tree_metas;
  std::unordered_map<crypto::hash, cryptonote::alt_block_weights> alt_weights;
};

static uint32_t lcg_seed = 0;

static uint32_t lcg()
{
  lcg_seed = (lcg_seed * 0x100000001b3ULL + 0xcbf29ce484222325ULL) & 0xffffffff;
  return lcg_seed;
}

}

#define PREFIX_WINDOW(hf_version,window) \
  cryptonote::BlockchainAndPool bap; \
  cryptonote::Blockchain *bc = &bap.blockchain; \
  struct get_test_options { \
    const std::pair<uint8_t, uint64_t> hard_forks[3]; \
    const cryptonote::test_options test_options = { \
      hard_forks, \
      window, \
    }; \
    get_test_options(): hard_forks{std::make_pair(1, (uint64_t)0), std::make_pair((uint8_t)hf_version, (uint64_t)1), std::make_pair((uint8_t)0, (uint64_t)0)} {} \
  } opts; \
  bool r = bc->init(new TestDB(), cryptonote::FAKECHAIN, true, &opts.test_options, 0, NULL); \
  ASSERT_TRUE(r)

#define PREFIX(hf_version) PREFIX_WINDOW(hf_version, TEST_LONG_TERM_BLOCK_WEIGHT_WINDOW)

TEST(long_term_block_weight, alt_branch_admission_uses_parent_limit)
{
  PREFIX(9);
  auto &db = bc->get_db();
  for (const size_t weight : {400000, 440000, 410000})
    db.add_block(std::make_pair(cryptonote::block(), ""), weight, weight, db.height(), db.height(), {}, {});
  ASSERT_TRUE(bc->update_next_cumulative_weight_limit());
  const auto main_tip = db.top_block_hash();
  ASSERT_EQ(810000u, bc->get_current_cumulative_block_weight_limit());

  cryptonote::block fork{};
  fork.major_version = 9;
  fork.prev_id = db.get_block_hash_from_height(2);
  fork.miner_tx.vin.emplace_back(cryptonote::txin_gen{3});
  const crypto::hash fork_tip = get_block_hash(fork);
  cryptonote::block_verification_context bvc{};
  cryptonote::alt_block_weights fork_weights{};
  ASSERT_TRUE(bc->weigh_alt_block(fork, fork_tip, 3, {}, bvc, fork_weights, 430000));
  ASSERT_EQ(830000u, fork_weights.next_limit);
  db.set_alt_block_weights(fork_tip, fork_weights);

  EXPECT_EQ(cryptonote::block_size_result::allowed, bc->check_block_weight_for_parent(main_tip, 810000));
  EXPECT_EQ(cryptonote::block_size_result::rejected, bc->check_block_weight_for_parent(main_tip, 810001));
  EXPECT_EQ(cryptonote::block_size_result::allowed, bc->check_block_weight_for_parent(fork_tip, 830000));
  EXPECT_EQ(cryptonote::block_size_result::rejected, bc->check_block_weight_for_parent(fork_tip, 830001));
  EXPECT_EQ(cryptonote::block_size_result::allowed, bc->check_block_weight_for_parent(fork.prev_id, 800000));
  EXPECT_EQ(cryptonote::block_size_result::rejected, bc->check_block_weight_for_parent(fork.prev_id, 800001));

  cryptonote::block child{};
  child.major_version = 9;
  child.prev_id = fork_tip;
  child.miner_tx.vin.emplace_back(cryptonote::txin_gen{4});
  cryptonote::alt_block_weights child_weights{};
  ASSERT_TRUE(bc->weigh_alt_block(child, get_block_hash(child), 4, {}, bvc, child_weights, 830000));
  EXPECT_EQ(810000u, bc->get_current_cumulative_block_weight_limit());

  ASSERT_TRUE(bc->m_checkpoints.add_checkpoint(3, epee::string_tools::pod_to_hex(main_tip)));
  EXPECT_EQ(cryptonote::block_size_result::allowed, bc->check_block_weight_for_parent(fork.prev_id, 410000));
  EXPECT_EQ(cryptonote::block_size_result::rejected, bc->check_block_weight_for_parent(fork.prev_id, 410001));
}

TEST(long_term_block_weight, fork_reuses_main_weight_window)
{
  constexpr size_t window = 8;
  PREFIX_WINDOW(16, window);
  auto &db = static_cast<TestDB&>(bc->get_db());
  for (uint64_t h = db.height(); h <= 25; ++h)
  {
    const uint64_t weight = 400000 + 1000 * (h * 7 % 23);
    db.add_block(std::make_pair(cryptonote::block{}, ""), weight, weight, h, h, {}, {});
  }
  ASSERT_TRUE(bc->update_next_cumulative_weight_limit());
  const uint64_t main_median = bc->m_long_term_block_weights_cache_rolling_median.median();
  const auto check_history = [&](uint64_t height, size_t expected_reads) {
    SCOPED_TRACE(height);
    const size_t count = std::min<uint64_t>(height + 1, window);
    auto expected = db.get_long_term_block_weights(height + 1 - count, count);
    db.long_term_weights_read = 0;
    ASSERT_TRUE(bc->load_alt_weight_history(db.get_block_hash_from_height(height)));
    EXPECT_EQ(expected_reads, db.long_term_weights_read);
    EXPECT_EQ(epee::misc_utils::median(expected), bc->m_alt_weight_history->long_term.median());
  };

  check_history(24, 1);
  cryptonote::block fork{};
  fork.major_version = 16;
  fork.prev_id = db.get_block_hash_from_height(24);
  fork.miner_tx.vin.emplace_back(cryptonote::txin_gen{25});
  cryptonote::alt_block_weights weights{};
  cryptonote::block_verification_context bvc{};
  db.long_term_weights_read = 0;
  ASSERT_TRUE(bc->weigh_alt_block(fork, get_block_hash(fork), 25, {}, bvc, weights, 405000));
  EXPECT_EQ(0u, db.long_term_weights_read);
  auto expected = db.get_long_term_block_weights(18, window - 1);
  expected.push_back(weights.long_term_weight);
  EXPECT_EQ(epee::misc_utils::median(expected), bc->m_alt_weight_history->long_term.median());

  check_history(23, 2);
  check_history(12, window);
  check_history(3, 4);
  EXPECT_EQ(db.top_block_hash(), bc->m_long_term_block_weights_cache_tip_hash);
  EXPECT_EQ(main_median, bc->m_long_term_block_weights_cache_rolling_median.median());

  cryptonote::block replacement{};
  db.pop_block(replacement, nullptr);
  db.pop_block(replacement, nullptr);
  replacement.nonce = 1;
  for (uint64_t h = 24; h <= 25; ++h)
    db.add_block(std::make_pair(replacement, ""), 450000, 450000, h, h, {}, {});
  ASSERT_NE(db.top_block_hash(), bc->m_long_term_block_weights_cache_tip_hash);
  check_history(24, window);
}

TEST(long_term_block_weight, missing_alt_transaction_is_retried)
{
  PREFIX(16);
  cryptonote::block block{};
  block.major_version = 16;
  block.prev_id = bc->get_db().top_block_hash();
  block.miner_tx.vin.emplace_back(cryptonote::txin_gen{1});
  cryptonote::pool_supplement supplied;
  uint64_t expected_weight = get_transaction_weight(block.miner_tx);
  for (const char *filename : {"bpp_tx_e89415.bin", "rct_clsag_tx_200c3215.bin"})
  {
    cryptonote::blobdata blob;
    ASSERT_TRUE(epee::file_io_utils::load_file_to_string((unit_test::data_dir / "txs" / filename).string(), blob));
    cryptonote::transaction tx;
    ASSERT_TRUE(parse_and_validate_tx_from_blob(blob, tx));
    block.tx_hashes.push_back(get_transaction_hash(tx));
    expected_weight += get_transaction_weight(tx, blob.size());
    ASSERT_TRUE(supplied.add_tx(block.tx_hashes.back(), std::move(tx), blob));
  }

  const auto id = get_block_hash(block);
  auto partial = supplied;
  partial.erase(partial.find(block.tx_hashes.back()));
  cryptonote::block_verification_context missing{};
  cryptonote::alt_block_weights incomplete{};
  ASSERT_FALSE(bc->weigh_alt_block(block, id, 1, partial, missing, incomplete));
  EXPECT_TRUE(missing.m_missing_txs);
  EXPECT_EQ((std::vector<uint64_t>{0, 1}), missing.m_missing_tx_indices);
  EXPECT_EQ(cryptonote::block_size_result::unknown_parent, bc->check_block_weight_for_parent(id, expected_weight));

  cryptonote::block_verification_context recovered{};
  cryptonote::alt_block_weights complete{};
  ASSERT_TRUE(bc->weigh_alt_block(block, id, 1, supplied, recovered, complete));
  EXPECT_FALSE(recovered.m_missing_txs);
  EXPECT_TRUE(recovered.m_missing_tx_indices.empty());
  EXPECT_EQ(expected_weight, complete.weight);
}

TEST(long_term_block_weight, historical_median_across_weight_chunks)
{
  PREFIX_WINDOW(16, 3072);
  auto &db = static_cast<TestDB&>(bc->get_db());
  // The window [512, 3584) covers two partial chunks, a constant chunk,
  // and a mixed chunk. Its two middle weights are 400000 and 450000.
  for (uint64_t height = db.height(); height <= 3584; ++height)
  {
    const bool high = height < 1024 || (height >= 2048 && height < 3072 && height % 2)
      || (height >= 3072 && height < 3584);
    const uint64_t weight = high ? 450000 : 400000;
    db.add_block(std::make_pair(cryptonote::block(), ""), weight, weight, height, height, {}, {});
  }
  EXPECT_TRUE(bc->historical_long_term_median_at_least(3584, 425000));
  EXPECT_FALSE(bc->historical_long_term_median_at_least(3584, 425001));
  // Sliding the window replaces one high weight with a low weight.
  EXPECT_TRUE(bc->historical_long_term_median_at_least(3585, 400000));
  EXPECT_FALSE(bc->historical_long_term_median_at_least(3585, 400001));

  // Replace the two complete chunks at the same heights with a different branch.
  cryptonote::block block{};
  while (db.height() > 1024)
    db.pop_block(block, nullptr);
  block.nonce = 1;
  while (db.height() < 3584)
    db.add_block(block, 500000, 500000, 0, 0, 0, {});
  EXPECT_TRUE(bc->historical_long_term_median_at_least(3584, 500000));

  const uint64_t distant_end = 3584 + 1024 * bc->m_historical_weight_chunks.size();
  while (db.height() < distant_end)
    db.add_block(block, 600000, 600000, 0, 0, 0, {});
  EXPECT_TRUE(bc->historical_long_term_median_at_least(distant_end, 600000));
  db.long_term_weights_read = 0;
  EXPECT_FALSE(bc->historical_long_term_median_at_least(3584, 500001));
  EXPECT_GT(db.long_term_weights_read, 1024u);
}

TEST(long_term_block_weight, empty_short)
{
  PREFIX(9);

  ASSERT_TRUE(bc->update_next_cumulative_weight_limit());

  ASSERT_EQ(bc->get_current_cumulative_block_weight_median(), CRYPTONOTE_BLOCK_GRANTED_FULL_REWARD_ZONE_V5);
  ASSERT_EQ(bc->get_current_cumulative_block_weight_limit(), CRYPTONOTE_BLOCK_GRANTED_FULL_REWARD_ZONE_V5 * 2);
}

TEST(long_term_block_weight, identical_before_fork)
{
  PREFIX(9);

  for (uint64_t h = 1; h < 10 * TEST_LONG_TERM_BLOCK_WEIGHT_WINDOW; ++h)
  {
    size_t w = h < CRYPTONOTE_REWARD_BLOCKS_WINDOW ? CRYPTONOTE_BLOCK_GRANTED_FULL_REWARD_ZONE_V5 : bc->get_current_cumulative_block_weight_limit();
    uint64_t ltw = bc->get_next_long_term_block_weight(w);
    bc->get_db().add_block(std::make_pair(cryptonote::block(), ""), w, ltw, h, h, {}, {});
    ASSERT_TRUE(bc->update_next_cumulative_weight_limit());
  }
  for (uint64_t h = 0; h < 10 * TEST_LONG_TERM_BLOCK_WEIGHT_WINDOW; ++h)
  {
    ASSERT_EQ(bc->get_db().get_block_long_term_weight(h), bc->get_db().get_block_weight(h));
  }
}

TEST(long_term_block_weight, identical_after_fork_before_long_term_window)
{
  PREFIX(10);

  for (uint64_t h = 1; h <= TEST_LONG_TERM_BLOCK_WEIGHT_WINDOW; ++h)
  {
    size_t w = h < TEST_LONG_TERM_BLOCK_WEIGHT_WINDOW ? CRYPTONOTE_BLOCK_GRANTED_FULL_REWARD_ZONE_V5 : bc->get_current_cumulative_block_weight_limit();
    uint64_t ltw = bc->get_next_long_term_block_weight(w);
    bc->get_db().add_block(std::make_pair(cryptonote::block(), ""), w, ltw, h, h, {}, {});
    ASSERT_TRUE(bc->update_next_cumulative_weight_limit());
  }
  for (uint64_t h = 0; h < TEST_LONG_TERM_BLOCK_WEIGHT_WINDOW; ++h)
  {
    ASSERT_EQ(bc->get_db().get_block_long_term_weight(h), bc->get_db().get_block_weight(h));
  }
}

TEST(long_term_block_weight, ceiling_at_30000000)
{
  PREFIX(10);

  for (uint64_t h = 0; h < TEST_LONG_TERM_BLOCK_WEIGHT_WINDOW + TEST_LONG_TERM_BLOCK_WEIGHT_WINDOW / 2 - 1; ++h)
  {
    size_t w = h < TEST_LONG_TERM_BLOCK_WEIGHT_WINDOW ? CRYPTONOTE_BLOCK_GRANTED_FULL_REWARD_ZONE_V5 : bc->get_current_cumulative_block_weight_limit();
    uint64_t ltw = bc->get_next_long_term_block_weight(w);
    bc->get_db().add_block(std::make_pair(cryptonote::block(), ""), w, ltw, h, h, {}, {});
    ASSERT_TRUE(bc->update_next_cumulative_weight_limit());
  }
  ASSERT_EQ(bc->get_current_cumulative_block_weight_median(), 15000000);
  ASSERT_EQ(bc->get_current_cumulative_block_weight_limit(), 30000000);
}

TEST(long_term_block_weight, multi_pop)
{
  PREFIX(10);

  for (uint64_t h = 1; h <= TEST_LONG_TERM_BLOCK_WEIGHT_WINDOW + 20; ++h)
  {
    size_t w = h < TEST_LONG_TERM_BLOCK_WEIGHT_WINDOW ? CRYPTONOTE_BLOCK_GRANTED_FULL_REWARD_ZONE_V5 : bc->get_current_cumulative_block_weight_limit();
    uint64_t ltw = bc->get_next_long_term_block_weight(w);
    bc->get_db().add_block(std::make_pair(cryptonote::block(), ""), w, ltw, h, h, {}, {});
    ASSERT_TRUE(bc->update_next_cumulative_weight_limit());
  }

  const uint64_t effective_median = bc->get_current_cumulative_block_weight_median();
  const uint64_t effective_limit = bc->get_current_cumulative_block_weight_limit();

  const uint64_t num_pop = 4;
  for (uint64_t h = 0; h < num_pop; ++h)
  {
    size_t w = bc->get_current_cumulative_block_weight_limit();
    uint64_t ltw = bc->get_next_long_term_block_weight(w);
    bc->get_db().add_block(std::make_pair(cryptonote::block(), ""), w, ltw, h, h, {}, {});
    ASSERT_TRUE(bc->update_next_cumulative_weight_limit());
  }

  cryptonote::block b;
  for (uint64_t h = 0; h < num_pop; ++h)
    bc->get_db().pop_block(b, /*txs=*/nullptr);
  ASSERT_TRUE(bc->update_next_cumulative_weight_limit());

  ASSERT_EQ(effective_median, bc->get_current_cumulative_block_weight_median());
  ASSERT_EQ(effective_limit, bc->get_current_cumulative_block_weight_limit());
}

TEST(long_term_block_weight, multiple_updates)
{
  PREFIX(10);

  for (uint64_t h = 1; h <= 3 * TEST_LONG_TERM_BLOCK_WEIGHT_WINDOW; ++h)
  {
    size_t w = h < TEST_LONG_TERM_BLOCK_WEIGHT_WINDOW ? CRYPTONOTE_BLOCK_GRANTED_FULL_REWARD_ZONE_V5 : bc->get_current_cumulative_block_weight_limit();
    uint64_t ltw = bc->get_next_long_term_block_weight(w);
    bc->get_db().add_block(std::make_pair(cryptonote::block(), ""), w, ltw, h, h, {}, {});
    ASSERT_TRUE(bc->update_next_cumulative_weight_limit());
    const uint64_t effective_median = bc->get_current_cumulative_block_weight_median();
    const uint64_t effective_limit = bc->get_current_cumulative_block_weight_limit();
    ASSERT_TRUE(bc->update_next_cumulative_weight_limit());
    ASSERT_EQ(effective_median, bc->get_current_cumulative_block_weight_median());
    ASSERT_EQ(effective_limit, bc->get_current_cumulative_block_weight_limit());
    ASSERT_TRUE(bc->update_next_cumulative_weight_limit());
    ASSERT_EQ(effective_median, bc->get_current_cumulative_block_weight_median());
    ASSERT_EQ(effective_limit, bc->get_current_cumulative_block_weight_limit());
    ASSERT_TRUE(bc->update_next_cumulative_weight_limit());
    ASSERT_EQ(effective_median, bc->get_current_cumulative_block_weight_median());
    ASSERT_EQ(effective_limit, bc->get_current_cumulative_block_weight_limit());
  }
}

TEST(long_term_block_weight, pop_invariant_max)
{
  PREFIX(10);

  for (uint64_t h = 1; h < TEST_LONG_TERM_BLOCK_WEIGHT_WINDOW - 10; ++h)
  {
    size_t w = bc->get_db().height() < TEST_LONG_TERM_BLOCK_WEIGHT_WINDOW ? CRYPTONOTE_BLOCK_GRANTED_FULL_REWARD_ZONE_V5 : bc->get_current_cumulative_block_weight_limit();
    uint64_t ltw = bc->get_next_long_term_block_weight(w);
    bc->get_db().add_block(std::make_pair(cryptonote::block(), ""), w, ltw, h, h, {}, {});
    ASSERT_TRUE(bc->update_next_cumulative_weight_limit());
  }

  for (int n = 0; n < 1000; ++n)
  {
    // pop some blocks, then add some more
    int remove = 1 + (n * 17) % 8;
    int add = (n * 23) % 12;

    // save long term block weights we're about to remove
    uint64_t old_ltbw[16], h0 = bc->get_db().height() - remove - 1;
    for (int i = -2; i < remove; ++i)
    {
      old_ltbw[i + 2] = bc->get_db().get_block_long_term_weight(h0 + i);
    }

    for (int i = 0; i < remove; ++i)
    {
      cryptonote::block b;
      bc->get_db().pop_block(b, /*txs=*/nullptr);
      ASSERT_TRUE(bc->update_next_cumulative_weight_limit());
    }
    for (int i = 0; i < add; ++i)
    {
      size_t w = bc->get_db().height() < TEST_LONG_TERM_BLOCK_WEIGHT_WINDOW ? CRYPTONOTE_BLOCK_GRANTED_FULL_REWARD_ZONE_V5 : bc->get_current_cumulative_block_weight_limit();
      uint64_t ltw = bc->get_next_long_term_block_weight(w);
      bc->get_db().add_block(std::make_pair(cryptonote::block(), ""), w, ltw, bc->get_db().height(), bc->get_db().height(), {}, {});
      ASSERT_TRUE(bc->update_next_cumulative_weight_limit());
    }

    // check the new values are the same as the old ones
    for (int i = -2; i < std::min(add, remove); ++i)
    {
      ASSERT_EQ(bc->get_db().get_block_long_term_weight(h0 + i), old_ltbw[i + 2]);
    }
  }
}

TEST(long_term_block_weight, pop_invariant_random)
{
  PREFIX(10);

  for (uint64_t h = 1; h < 2 * TEST_LONG_TERM_BLOCK_WEIGHT_WINDOW - 10; ++h)
  {
    lcg_seed = bc->get_db().height();
    uint32_t r = lcg();
    size_t w = bc->get_db().height() < TEST_LONG_TERM_BLOCK_WEIGHT_WINDOW ? CRYPTONOTE_BLOCK_GRANTED_FULL_REWARD_ZONE_V5 : (r % bc->get_current_cumulative_block_weight_limit());
    uint64_t ltw = bc->get_next_long_term_block_weight(w);
    bc->get_db().add_block(std::make_pair(cryptonote::block(), ""), w, ltw, h, h, {}, {});
    ASSERT_TRUE(bc->update_next_cumulative_weight_limit());
  }

  for (int n = 0; n < 1000; ++n)
  {
    // pop some blocks, then add some more
    int remove = 1 + (n * 17) % 8;
    int add = (n * 23) % 123;

    // save long term block weights we're about to remove
    uint64_t old_ltbw[16], h0 = bc->get_db().height() - remove - 1;
    for (int i = -2; i < remove; ++i)
    {
      old_ltbw[i + 2] = bc->get_db().get_block_long_term_weight(h0 + i);
    }

    for (int i = 0; i < remove; ++i)
    {
      cryptonote::block b;
      bc->get_db().pop_block(b, /*txs=*/nullptr);
      ASSERT_TRUE(bc->update_next_cumulative_weight_limit());
      const uint64_t effective_median = bc->get_current_cumulative_block_weight_median();
      const uint64_t effective_limit = bc->get_current_cumulative_block_weight_limit();
      ASSERT_TRUE(bc->update_next_cumulative_weight_limit());
      ASSERT_EQ(effective_median, bc->get_current_cumulative_block_weight_median());
      ASSERT_EQ(effective_limit, bc->get_current_cumulative_block_weight_limit());
    }
    for (int i = 0; i < add; ++i)
    {
      lcg_seed = bc->get_db().height();
      uint32_t r = lcg();
      size_t w = bc->get_db().height() < TEST_LONG_TERM_BLOCK_WEIGHT_WINDOW ? CRYPTONOTE_BLOCK_GRANTED_FULL_REWARD_ZONE_V5 : (r % bc->get_current_cumulative_block_weight_limit());
      uint64_t ltw = bc->get_next_long_term_block_weight(w);
      bc->get_db().add_block(std::make_pair(cryptonote::block(), ""), w, ltw, bc->get_db().height(), bc->get_db().height(), {}, {});
      ASSERT_TRUE(bc->update_next_cumulative_weight_limit());
      const uint64_t effective_median = bc->get_current_cumulative_block_weight_median();
      const uint64_t effective_limit = bc->get_current_cumulative_block_weight_limit();
      ASSERT_TRUE(bc->update_next_cumulative_weight_limit());
      ASSERT_EQ(effective_median, bc->get_current_cumulative_block_weight_median());
      ASSERT_EQ(effective_limit, bc->get_current_cumulative_block_weight_limit());
    }

    // check the new values are the same as the old ones
    for (int i = -2; i < std::min(add, remove); ++i)
    {
      ASSERT_EQ(bc->get_db().get_block_long_term_weight(h0 + i), old_ltbw[i + 2]);
    }
  }
}

TEST(long_term_block_weight, long_growth_spike_and_drop)
{
  PREFIX(10);

  uint64_t long_term_effective_median_block_weight;

  // constant init
  for (uint64_t h = 0; h < TEST_LONG_TERM_BLOCK_WEIGHT_WINDOW; ++h)
  {
    size_t w = CRYPTONOTE_BLOCK_GRANTED_FULL_REWARD_ZONE_V5;
    uint64_t ltw = bc->get_next_long_term_block_weight(w);
    bc->get_db().add_block(std::make_pair(cryptonote::block(), ""), w, ltw, h, h, {}, {});
    ASSERT_TRUE(bc->update_next_cumulative_weight_limit(&long_term_effective_median_block_weight));
  }
  ASSERT_EQ(long_term_effective_median_block_weight, 300000);

  // slow 10% yearly for a year (scaled down by 100000 / TEST_LONG_TERM_BLOCK_WEIGHT_WINDOW) -> 8% change
  for (uint64_t h = 0; h < 365 * 720 * TEST_LONG_TERM_BLOCK_WEIGHT_WINDOW / 100000; ++h)
  {
    //size_t w = bc->get_current_cumulative_block_weight_median() * rate;
    float t = h / float(365 * 720 * TEST_LONG_TERM_BLOCK_WEIGHT_WINDOW / 100000);
    size_t w = 300000 + t * 30000;
    uint64_t ltw = bc->get_next_long_term_block_weight(w);
    bc->get_db().add_block(std::make_pair(cryptonote::block(), ""), w, ltw, h, h, {}, {});
    ASSERT_TRUE(bc->update_next_cumulative_weight_limit(&long_term_effective_median_block_weight));
  }
  ASSERT_GT(long_term_effective_median_block_weight, 300000 * 1.07);
  ASSERT_LT(long_term_effective_median_block_weight, 300000 * 1.09);

  // spike over three weeks - does not move much
  for (uint64_t h = 0; h < 21 * 720 * TEST_LONG_TERM_BLOCK_WEIGHT_WINDOW / 100000; ++h)
  {
    size_t w = bc->get_current_cumulative_block_weight_limit();
    uint64_t ltw = bc->get_next_long_term_block_weight(w);
    bc->get_db().add_block(std::make_pair(cryptonote::block(), ""), w, ltw, h, h, {}, {});
    ASSERT_TRUE(bc->update_next_cumulative_weight_limit(&long_term_effective_median_block_weight));
  }
  ASSERT_GT(long_term_effective_median_block_weight, 300000 * 1.07);
  ASSERT_LT(long_term_effective_median_block_weight, 300000 * 1.09);

  // drop - does not move much
  for (uint64_t h = 0; h < 21 * 720 * TEST_LONG_TERM_BLOCK_WEIGHT_WINDOW / 100000; ++h)
  {
    size_t w = bc->get_current_cumulative_block_weight_median() * .25;
    uint64_t ltw = bc->get_next_long_term_block_weight(w);
    bc->get_db().add_block(std::make_pair(cryptonote::block(), ""), w, ltw, h, h, {}, {});
    ASSERT_TRUE(bc->update_next_cumulative_weight_limit(&long_term_effective_median_block_weight));
  }
  ASSERT_GT(long_term_effective_median_block_weight, 300000 * 1.07);
  ASSERT_LT(long_term_effective_median_block_weight, 300000 * 1.09);
}

TEST(long_term_block_weight, cache_matches_true_value)
{
  PREFIX(16);

  // Add big blocks to increase the block weight limit 
  for (uint64_t h = 0; h <= 2000; ++h)
  {
    size_t w = bc->get_current_cumulative_block_weight_limit();
    uint64_t ltw = bc->get_next_long_term_block_weight(w);
    bc->get_db().add_block(std::make_pair(cryptonote::block(), ""), w, ltw, h, h, {}, {});
    bc->update_next_cumulative_weight_limit();
  }

  ASSERT_GT(bc->get_current_cumulative_block_weight_limit() * 10/17 , 300000);

  // Add small blocks to the top of the chain
  for (uint64_t h = 2000; h <= 5001; ++h)
  {
    size_t w = (bc->get_current_cumulative_block_weight_median() * 10/17) - 1000;
    uint64_t ltw = bc->get_next_long_term_block_weight(w);
    bc->get_db().add_block(std::make_pair(cryptonote::block(), ""), w, ltw, h, h, {}, {});
    bc->update_next_cumulative_weight_limit();
  }
 
  // get the weight limit
  uint64_t weight_limit = bc->get_current_cumulative_block_weight_limit();
  // refresh the cache
  bc->m_long_term_block_weights_cache_rolling_median.clear();
  bc->get_long_term_block_weight_median(bc->get_db().height() - TEST_LONG_TERM_BLOCK_WEIGHT_WINDOW, TEST_LONG_TERM_BLOCK_WEIGHT_WINDOW);
  bc->update_next_cumulative_weight_limit();

  // make sure the weight limit is the same
  ASSERT_EQ(weight_limit, bc->get_current_cumulative_block_weight_limit());
}

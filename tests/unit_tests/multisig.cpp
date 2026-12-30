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

#include "crypto/crypto.h"
#include "multisig/multisig.h"
#include "multisig/multisig_account.h"
#include "multisig/multisig_kex_msg.h"
#include "multisig/multisig_tx_builder_ringct.h"
#include "ringct/rctOps.h"
#include "serialization/binary_utils.h"
#include "wallet/wallet2.h"
#include "wallet/wallet2_basic/wallet2_boost_serialization.h"
#include "wallet/wallet2_basic/wallet2_serialization.h"
#include "wallet_accessor_test.h"

#include "gtest/gtest.h"

#include <boost/filesystem.hpp>
#include <cstdint>
#include <sstream>

static const struct
{
  const char *address;
  const char *spendkey;
} test_addresses[] =
{
  {
    "9uvjbU54ZJb8j7Dcq1h3F1DnBRkxXdYUX4pbJ7mE3ghM8uF3fKzqRKRNAKYZXcNLqMg7MxjVVD2wKC2PALUwEveGSC3YSWD",
    "2dd6e34a234c3e8b5d29a371789e4601e96dee4ea6f7ef79224d1a2d91164c01"
  },
  {
    "9ywDBAyDbb6QKFiZxDJ4hHZqZEQXXCR5EaYNcndUpqPDeE7rEgs6neQdZnhcDrWbURYK8xUjhuG2mVjJdmknrZbcG7NnbaB",
    "fac47aecc948ce9d3531aa042abb18235b1df632087c55a361b632ffdd6ede0c"
  },
  {
    "9t6Hn946u3eah5cuncH1hB5hGzsTUoevtf4SY7MHN5NgJZh2SFWsyVt3vUhuHyRKyrCQvr71Lfc1AevG3BXE11PQFoXDtD8",
    "bbd3175ef9fd9f5eefdc43035f882f74ad14c4cf1799d8b6f9001bc197175d02"
  },
  {
    "9zmAWoNyNPbgnYSm3nJNpAKHm6fCcs3MR94gBWxp9MCDUiMUhyYFfyQETUDLPF7DP6ZsmNo6LRxwPP9VmhHNxKrER9oGigT",
    "f2efae45bef1917a7430cda8fcffc4ee010e3178761aa41d4628e23b1fe2d501"
  },
  {
    "9ue8NJMg3WzKxTtmjeXzWYF5KmU6dC7LHEt9wvYdPn2qMmoFUa8hJJHhSHvJ46UEwpDyy5jSboNMRaDBKwU54NT42YcNUp5",
    "a4cef54ed3fd61cd78a2ceb82ecf85a903ad2db9a86fb77ff56c35c56016280a"
  }
};

static const size_t KEYS_COUNT = 5;

static void make_wallet(unsigned int idx, tools::wallet2 &wallet)
{
  ASSERT_TRUE(idx < sizeof(test_addresses) / sizeof(test_addresses[0]));

  crypto::secret_key spendkey;
  epee::string_tools::hex_to_pod(test_addresses[idx].spendkey, spendkey);

  try
  {
    wallet.init("", std::nullopt, "", 0, true, epee::net_utils::ssl_support_t::e_ssl_support_disabled);
    wallet.set_subaddress_lookahead(1, 1);
    wallet.generate("", "", spendkey, true, false);
    ASSERT_TRUE(test_addresses[idx].address == wallet.get_account().get_public_address_str(cryptonote::TESTNET));
    wallet.decrypt_keys("");
    ASSERT_TRUE(test_addresses[idx].spendkey == epee::string_tools::pod_to_hex(unwrap(unwrap(wallet.get_account().get_keys().m_spend_secret_key))));
    wallet.encrypt_keys("");
  }
  catch (const std::exception &e)
  {
    MFATAL("Error creating test wallet: " << e.what());
    ASSERT_TRUE(0);
  }
}

static std::vector<std::string> exchange_round(std::vector<tools::wallet2>& wallets, const std::vector<std::string>& infos)
{
  std::vector<std::string> new_infos;
  new_infos.reserve(infos.size());

  for (size_t i = 0; i < wallets.size(); ++i)
    new_infos.push_back(wallets[i].exchange_multisig_keys("", infos));

  return new_infos;
}

static std::vector<std::string> exchange_round_force_update(std::vector<tools::wallet2>& wallets,
  const std::vector<std::string>& infos,
  const std::size_t round_in_progress)
{
  EXPECT_TRUE(wallets.size() == infos.size());
  std::vector<std::string> new_infos;
  std::vector<std::string> temp_force_update_infos;
  new_infos.reserve(infos.size());

  // when force-updating, we only need at most 'num_signers - 1 - (round - 1)' messages from other signers
  size_t num_other_messages_required{wallets.size() - 1 - (round_in_progress - 1)};
  if (num_other_messages_required > wallets.size())
    num_other_messages_required = 0;  //overflow case for post-kex verification round of 1-of-N

  for (size_t i = 0; i < wallets.size(); ++i)
  {
    temp_force_update_infos.clear();
    temp_force_update_infos.reserve(num_other_messages_required + 1);
    temp_force_update_infos.push_back(infos[i]);  //always include the local signer's message for this round

    size_t infos_collected{0};
    for (size_t wallet_index = 0; wallet_index < wallets.size(); ++wallet_index)
    {
      // skip the local signer's message
      if (wallet_index == i)
        continue;

      temp_force_update_infos.push_back(infos[wallet_index]);
      ++infos_collected;

      if (infos_collected == num_other_messages_required)
        break;
    }

    new_infos.push_back(wallets[i].exchange_multisig_keys("", temp_force_update_infos, true));
  }

  return new_infos;
}

static void check_results(const std::vector<std::string> &intermediate_infos,
  std::vector<tools::wallet2>& wallets,
  const std::uint32_t M)
{
  // check results
  std::unordered_set<crypto::secret_key> unique_privkeys;
  rct::key composite_pubkey = rct::identity();

  ASSERT_TRUE(wallets.size() > 0);
  wallets[0].decrypt_keys("");
  crypto::public_key spend_pubkey = wallets[0].get_account().get_keys().m_account_address.m_spend_public_key;
  crypto::secret_key view_privkey = wallets[0].get_account().get_keys().m_view_secret_key;
  crypto::public_key view_pubkey;
  EXPECT_TRUE(crypto::secret_key_to_public_key(view_privkey, view_pubkey));
  wallets[0].encrypt_keys("");

  // at the end of multisig kex, all wallets should emit a post-kex message with the same two pubkeys
  std::vector<crypto::public_key> post_kex_msg_pubkeys;
  ASSERT_TRUE(intermediate_infos.size() == wallets.size());
  for (const std::string &intermediate_info : intermediate_infos)
  {
    multisig::multisig_kex_msg post_kex_msg;
    EXPECT_TRUE(!intermediate_info.empty());
    EXPECT_NO_THROW(post_kex_msg = intermediate_info);

    if (post_kex_msg_pubkeys.size() != 0)
      EXPECT_TRUE(post_kex_msg_pubkeys == post_kex_msg.get_msg_pubkeys());  //assumes sorting is always the same
    else
      post_kex_msg_pubkeys = post_kex_msg.get_msg_pubkeys();

    EXPECT_TRUE(post_kex_msg_pubkeys.size() == 2);
  }

  // the post-kex pubkeys should equal the account's public view and spend keys
  EXPECT_TRUE(std::find(post_kex_msg_pubkeys.begin(), post_kex_msg_pubkeys.end(), spend_pubkey) != post_kex_msg_pubkeys.end());
  EXPECT_TRUE(std::find(post_kex_msg_pubkeys.begin(), post_kex_msg_pubkeys.end(), view_pubkey) != post_kex_msg_pubkeys.end());

  // each wallet should have the same state (private view key, public spend key), and the public spend key should be
  //   reproducible from the private spend keys found in each account
  for (tools::wallet2 &wallet : wallets)
  {
    wallet.decrypt_keys("");
    const multisig::multisig_account_status ms_status{wallet.get_multisig_status()};
    EXPECT_TRUE(ms_status.multisig_is_active);
    EXPECT_TRUE(ms_status.kex_is_done);
    EXPECT_TRUE(ms_status.is_ready);
    EXPECT_TRUE(ms_status.threshold == M);
    EXPECT_TRUE(ms_status.total == wallets.size());

    EXPECT_TRUE(wallets[0].get_account().get_public_address_str(cryptonote::TESTNET) ==
      wallet.get_account().get_public_address_str(cryptonote::TESTNET));
    
    EXPECT_EQ(spend_pubkey, wallet.get_account().get_keys().m_account_address.m_spend_public_key);
    EXPECT_EQ(view_privkey, wallet.get_account().get_keys().m_view_secret_key);
    EXPECT_EQ(view_pubkey, wallet.get_account().get_keys().m_account_address.m_view_public_key);

    // sum together unique multisig keys
    for (const auto &privkey : wallet.get_account().get_keys().m_multisig_keys)
    {
      EXPECT_NE(privkey, crypto::null_skey);

      if (unique_privkeys.find(privkey) == unique_privkeys.end())
      {
        unique_privkeys.insert(privkey);
        crypto::public_key pubkey;
        EXPECT_TRUE(crypto::secret_key_to_public_key(privkey, pubkey));
        EXPECT_NE(privkey, crypto::null_skey);
        EXPECT_NE(pubkey, crypto::null_pkey);
        EXPECT_NE(pubkey, rct::rct2pk(rct::identity()));
        rct::addKeys(composite_pubkey, composite_pubkey, rct::pk2rct(pubkey));
      }
    }
    wallet.encrypt_keys("");
  }

  // final key via sum of privkeys should equal the wallets' public spend key
  wallets[0].decrypt_keys("");
  EXPECT_EQ(wallets[0].get_account().get_keys().m_account_address.m_spend_public_key, rct::rct2pk(composite_pubkey));
  wallets[0].encrypt_keys("");
}

static void make_wallets(const unsigned int M, const unsigned int N, const bool force_update)
{
  std::vector<tools::wallet2> wallets(N);
  ASSERT_TRUE(wallets.size() > 1 && wallets.size() <= KEYS_COUNT);
  ASSERT_TRUE(M <= wallets.size());
  std::uint32_t total_rounds_required = multisig::multisig_setup_rounds_required(wallets.size(), M);
  std::uint32_t rounds_complete{0};

  // initialize wallets, get first round multisig kex msgs
  std::vector<std::string> initial_infos(wallets.size());

  for (size_t i = 0; i < wallets.size(); ++i)
  {
    make_wallet(i, wallets[i]);

    wallets[i].decrypt_keys("");
    initial_infos[i] = wallets[i].get_multisig_first_kex_msg();
    wallets[i].encrypt_keys("");
  }

  // wallets should not be multisig yet
  for (const auto& wallet: wallets)
    ASSERT_FALSE(wallet.get_multisig_status().multisig_is_active);

  // make wallets multisig, get second round kex messages (if appropriate)
  std::vector<std::string> intermediate_infos(wallets.size());

  for (size_t i = 0; i < wallets.size(); ++i)
  {
    intermediate_infos[i] = wallets[i].make_multisig("", initial_infos, M);
  }

  ++rounds_complete;

  // perform kex rounds until kex is complete
  multisig::multisig_account_status ms_status{wallets[0].get_multisig_status()};
  while (!ms_status.is_ready)
  {
    if (force_update)
      intermediate_infos = exchange_round_force_update(wallets, intermediate_infos, rounds_complete + 1);
    else
      intermediate_infos = exchange_round(wallets, intermediate_infos);

    ms_status = wallets[0].get_multisig_status();
    ++rounds_complete;
  }

  EXPECT_EQ(total_rounds_required, rounds_complete);

  check_results(intermediate_infos, wallets, M);
}

static void make_wallets_nofn_fast_setup(const unsigned int N, const unsigned int num_fast_setup_wallets)
{
  std::vector<tools::wallet2> wallets(N);
  ASSERT_TRUE(wallets.size() > 1 && wallets.size() <= KEYS_COUNT);
  ASSERT_TRUE(num_fast_setup_wallets <= wallets.size());

  // initialize wallets, get first round multisig KEX msgs
  std::vector<std::string> initial_infos(wallets.size());

  for (size_t i = 0; i < wallets.size(); ++i)
  {
    make_wallet(i, wallets[i]);

    wallets[i].decrypt_keys("");
    initial_infos[i] = wallets[i].get_multisig_first_kex_msg();
    wallets[i].encrypt_keys("");
  }

  // the first 'num_fast_setup_wallets' wallets use the fast setup, the rest use the normal setup
  std::vector<std::string> post_kex_infos(wallets.size());

  for (size_t i = 0; i < wallets.size(); ++i)
  {
    if (i < num_fast_setup_wallets)
    {
      post_kex_infos[i] = wallets[i].multisig_nofn_fast_noninteractive_setup("", initial_infos);
      EXPECT_TRUE(wallets[i].get_multisig_status().is_ready);
    }
    else
    {
      post_kex_infos[i] = wallets[i].make_multisig("", initial_infos, N);
      EXPECT_FALSE(wallets[i].get_multisig_status().is_ready);
    }
  }

  // wallets using the normal setup complete the post-KEX round with everyone's post-KEX messages (including the
  //   messages produced by fast-setup wallets)
  std::vector<std::string> final_infos{post_kex_infos};

  for (size_t i = num_fast_setup_wallets; i < wallets.size(); ++i)
  {
    final_infos[i] = wallets[i].exchange_multisig_keys("", post_kex_infos);
    EXPECT_TRUE(wallets[i].get_multisig_status().is_ready);
  }

  check_results(final_infos, wallets, N);
}

static void make_wallets_boosting(std::vector<tools::wallet2>& wallets, unsigned int M)
{
  ASSERT_TRUE(wallets.size() > 1 && wallets.size() <= KEYS_COUNT);
  ASSERT_TRUE(M <= wallets.size());
  std::uint32_t kex_rounds_required = multisig::multisig_kex_rounds_required(wallets.size(), M);
  std::uint32_t rounds_required = multisig::multisig_setup_rounds_required(wallets.size(), M);
  std::uint32_t rounds_complete{0};

  // initialize wallets, get first round multisig kex msgs
  std::vector<std::string> initial_infos(wallets.size());

  for (size_t i = 0; i < wallets.size(); ++i)
  {
    make_wallet(i, wallets[i]);

    wallets[i].decrypt_keys("");
    initial_infos[i] = wallets[i].get_multisig_first_kex_msg();
    wallets[i].encrypt_keys("");
  }

  // wallets should not be multisig yet
  for (const auto &wallet: wallets)
  {
    const multisig::multisig_account_status ms_status{wallet.get_multisig_status()};
    ASSERT_FALSE(ms_status.multisig_is_active);
  }

  // get round 2 booster messages for wallet0 (if appropriate)
  auto initial_infos_truncated = initial_infos;
  initial_infos_truncated.erase(initial_infos_truncated.begin());

  std::vector<std::string> wallet0_booster_infos;
  wallet0_booster_infos.reserve(wallets.size() - 1);

  if (rounds_complete + 1 < kex_rounds_required)
  {
    for (size_t i = 1; i < wallets.size(); ++i)
    {
      wallet0_booster_infos.push_back(
          wallets[i].get_multisig_key_exchange_booster("", initial_infos_truncated, M, wallets.size())
        );
    }
  }

  // make wallets multisig
  std::vector<std::string> intermediate_infos(wallets.size());

  for (size_t i = 0; i < wallets.size(); ++i)
    intermediate_infos[i] = wallets[i].make_multisig("", initial_infos, M);

  ++rounds_complete;

  // perform all kex rounds
  // boost wallet0 each round, so wallet0 is always 1 round ahead
  std::string wallet0_intermediate_info;
  std::vector<std::string> new_infos(intermediate_infos.size());
  multisig::multisig_account_status ms_status{wallets[0].get_multisig_status()};
  while (!ms_status.is_ready)
  {
    // use booster infos to update wallet0 'early'
    if (rounds_complete < kex_rounds_required)
      new_infos[0] = wallets[0].exchange_multisig_keys("", wallet0_booster_infos);
    else
    {
      // force update the post-kex round with wallet0's post-kex message since wallet0 is 'ahead' of the other wallets
      wallet0_booster_infos = {wallets[0].exchange_multisig_keys("", {})};
      new_infos[0] = wallets[0].exchange_multisig_keys("", wallet0_booster_infos, true);
    }

    // get wallet0 booster infos for next round
    if (rounds_complete + 1 < kex_rounds_required)
    {
      // remove wallet0 info for this round (so boosters have incomplete kex message set)
      auto intermediate_infos_truncated = intermediate_infos;
      intermediate_infos_truncated.erase(intermediate_infos_truncated.begin());

      // obtain booster messages from all other wallets
      for (size_t i = 1; i < wallets.size(); ++i)
      {
        wallet0_booster_infos[i-1] =
          wallets[i].get_multisig_key_exchange_booster("", intermediate_infos_truncated, M, wallets.size());
      }
    }

    // update other wallets
    for (size_t i = 1; i < wallets.size(); ++i)
        new_infos[i] = wallets[i].exchange_multisig_keys("", intermediate_infos);

    intermediate_infos = new_infos;
    ++rounds_complete;
    ms_status = wallets[0].get_multisig_status();
  }

  EXPECT_EQ(rounds_required, rounds_complete);

  check_results(intermediate_infos, wallets, M);
}

TEST(multisig, make_1_2)
{
  make_wallets(1, 2, false);
  make_wallets(1, 2, true);
}

TEST(multisig, make_1_3)
{
  make_wallets(1, 3, false);
  make_wallets(1, 3, true);
}

TEST(multisig, make_2_2)
{
  make_wallets(2, 2, false);
  make_wallets(2, 2, true);
}

TEST(multisig, make_3_3)
{
  make_wallets(3, 3, false);
  make_wallets(3, 3, true);
}

TEST(multisig, make_2_3)
{
  make_wallets(2, 3, false);
  make_wallets(2, 3, true);
}

TEST(multisig, make_nofn_fast_setup)
{
  // all wallets use the fast setup
  make_wallets_nofn_fast_setup(2, 2);
  make_wallets_nofn_fast_setup(3, 3);
  make_wallets_nofn_fast_setup(4, 4);

  // some wallets use the fast setup, others use the normal setup
  make_wallets_nofn_fast_setup(2, 1);
  make_wallets_nofn_fast_setup(3, 1);
  make_wallets_nofn_fast_setup(3, 2);
}

TEST(multisig, make_nofn_fast_setup_invalid)
{
  std::vector<tools::wallet2> wallets(3);
  std::vector<std::string> initial_infos(wallets.size());

  for (size_t i = 0; i < wallets.size(); ++i)
  {
    make_wallet(i, wallets[i]);

    wallets[i].decrypt_keys("");
    initial_infos[i] = wallets[i].get_multisig_first_kex_msg();
    wallets[i].encrypt_keys("");
  }

  // only the local signer
  EXPECT_ANY_THROW(wallets[0].multisig_nofn_fast_noninteractive_setup("", {initial_infos[0]}));
  EXPECT_FALSE(wallets[0].get_multisig_status().multisig_is_active);

  // local signer missing
  EXPECT_ANY_THROW(wallets[0].multisig_nofn_fast_noninteractive_setup("", {initial_infos[1], initial_infos[2]}));
  EXPECT_FALSE(wallets[0].get_multisig_status().multisig_is_active);

  // duplicate signer
  EXPECT_ANY_THROW(wallets[0].multisig_nofn_fast_noninteractive_setup("", {initial_infos[0], initial_infos[1], initial_infos[1]}));
  EXPECT_FALSE(wallets[0].get_multisig_status().multisig_is_active);

  // success, then can't set up again
  EXPECT_NO_THROW(wallets[0].multisig_nofn_fast_noninteractive_setup("", initial_infos));
  EXPECT_TRUE(wallets[0].get_multisig_status().is_ready);
  EXPECT_ANY_THROW(wallets[0].multisig_nofn_fast_noninteractive_setup("", initial_infos));
  EXPECT_TRUE(wallets[0].get_multisig_status().is_ready);
}

TEST(multisig, save_rejects_stale_selected_transfer)
{
  tools::wallet2 wallet;
  make_wallet(0, wallet);
  ASSERT_EQ(0u, wallet.get_num_transfer_details());

  tools::wallet2::pending_tx ptx{};
  ptx.selected_transfers.push_back(0);
  ptx.construction_data.selected_transfers.push_back(0);

  tools::wallet2::multisig_tx_set txs;
  txs.m_ptx.push_back(ptx);

  EXPECT_THROW(wallet.save_multisig_tx(txs), tools::error::wallet_internal_error);
}

TEST(multisig, reload_after_intermediate_exchange)
{
  const boost::filesystem::path test_dir = boost::filesystem::temp_directory_path() /
    boost::filesystem::unique_path("monero-multisig-%%%%-%%%%");
  ASSERT_TRUE(boost::filesystem::create_directory(test_dir));
  struct test_dir_cleanup
  {
    const boost::filesystem::path path;
    ~test_dir_cleanup()
    {
      boost::system::error_code ec;
      boost::filesystem::remove_all(path, ec);
    }
  } cleanup{test_dir};
  const boost::filesystem::path wallet_path = test_dir / "wallet";

  const epee::wipeable_string password("test-password");
  std::vector<tools::wallet2> wallets(3);
  crypto::secret_key spendkey;
  ASSERT_TRUE(epee::string_tools::hex_to_pod(test_addresses[0].spendkey, spendkey));

  wallets[0].init("", std::nullopt, "", 0, true, epee::net_utils::ssl_support_t::e_ssl_support_disabled);
  wallets[0].set_subaddress_lookahead(1, 1);
  wallets[0].generate(wallet_path.string(), password, spendkey, true, false);
  for (size_t i = 1; i < wallets.size(); ++i)
    make_wallet(i, wallets[i]);

  std::vector<std::string> infos(wallets.size());
  for (size_t i = 0; i < wallets.size(); ++i)
  {
    const epee::wipeable_string wallet_password = i == 0 ? password : epee::wipeable_string("");
    wallets[i].decrypt_keys(wallet_password);
    infos[i] = wallets[i].get_multisig_first_kex_msg();
    wallets[i].encrypt_keys(wallet_password);
  }

  std::vector<std::string> intermediate_infos;
  for (size_t i = 0; i < wallets.size(); ++i)
    intermediate_infos.push_back(wallets[i].make_multisig(i == 0 ? password : "", infos, 2));

  std::vector<std::string> next_infos;
  for (size_t i = 0; i < wallets.size(); ++i)
    next_infos.push_back(wallets[i].exchange_multisig_keys(i == 0 ? password : "", intermediate_infos));

  ASSERT_FALSE(wallets[0].get_multisig_status().is_ready);
  wallets[0].store();
  wallets[0].deinit();

  tools::wallet2 reopened;
  reopened.init("", std::nullopt, "", 0, true, epee::net_utils::ssl_support_t::e_ssl_support_disabled);
  ASSERT_NO_THROW(reopened.load(wallet_path.string(), password));
  EXPECT_TRUE(reopened.get_multisig_status().multisig_is_active);
  EXPECT_FALSE(reopened.get_multisig_status().is_ready);
  EXPECT_NO_THROW(reopened.exchange_multisig_keys(password, next_infos));
  EXPECT_TRUE(reopened.get_multisig_status().is_ready);
  for (size_t i = 1; i < wallets.size(); ++i)
  {
    EXPECT_NO_THROW(wallets[i].exchange_multisig_keys("", next_infos));
    EXPECT_EQ(wallets[i].get_account().get_public_address_str(cryptonote::TESTNET),
      reopened.get_account().get_public_address_str(cryptonote::TESTNET));
  }
  reopened.deinit();
}

TEST(multisig, make_2_4)
{
  make_wallets(2, 4, false);
  make_wallets(2, 4, true);
}

TEST(multisig, make_2_4_boosting)
{
  std::vector<tools::wallet2> wallets(4);
  make_wallets_boosting(wallets, 2);
}

TEST(multisig, multisig_kex_msg)
{
  using namespace multisig;

  crypto::public_key pubkey1;
  crypto::public_key pubkey2;
  crypto::public_key pubkey3;
  crypto::secret_key_to_public_key(rct::rct2sk(rct::skGen()), pubkey1);
  crypto::secret_key_to_public_key(rct::rct2sk(rct::skGen()), pubkey2);
  crypto::secret_key_to_public_key(rct::rct2sk(rct::skGen()), pubkey3);

  crypto::secret_key signing_skey = rct::rct2sk(rct::skGen());
  crypto::public_key signing_pubkey;
  while(!crypto::secret_key_to_public_key(signing_skey, signing_pubkey))
  {
    signing_skey = rct::rct2sk(rct::skGen());
  }

  const crypto::secret_key ancillary_skey{rct::rct2sk(rct::skGen())};

  // misc. edge cases
  EXPECT_NO_THROW((multisig_kex_msg{}));
  EXPECT_ANY_THROW((multisig_kex_msg{multisig_kex_msg{}.get_msg()}));
  EXPECT_ANY_THROW((multisig_kex_msg{"abc"}));
  EXPECT_ANY_THROW((multisig_kex_msg{0, crypto::null_skey, std::vector<crypto::public_key>{}, crypto::null_skey}));
  EXPECT_ANY_THROW((multisig_kex_msg{1, crypto::null_skey, std::vector<crypto::public_key>{}, crypto::null_skey}));
  EXPECT_ANY_THROW((multisig_kex_msg{1, signing_skey, std::vector<crypto::public_key>{}, crypto::null_skey}));
  EXPECT_ANY_THROW((multisig_kex_msg{1, crypto::null_skey, std::vector<crypto::public_key>{}, ancillary_skey}));

  // test that messages are both constructible and reversible

  // round 1
  EXPECT_NO_THROW((multisig_kex_msg{
      multisig_kex_msg{1, signing_skey, std::vector<crypto::public_key>{}, ancillary_skey}.get_msg()
    }));
  EXPECT_NO_THROW((multisig_kex_msg{
      multisig_kex_msg{1, signing_skey, std::vector<crypto::public_key>{pubkey1}, ancillary_skey}.get_msg()
    }));

  // round 2
  EXPECT_NO_THROW((multisig_kex_msg{
      multisig_kex_msg{2, signing_skey, std::vector<crypto::public_key>{pubkey1}, ancillary_skey}.get_msg()
    }));
  EXPECT_NO_THROW((multisig_kex_msg{
      multisig_kex_msg{2, signing_skey, std::vector<crypto::public_key>{pubkey1}, crypto::null_skey}.get_msg()
    }));
  EXPECT_NO_THROW((multisig_kex_msg{
      multisig_kex_msg{2, signing_skey, std::vector<crypto::public_key>{pubkey1, pubkey2}, ancillary_skey}.get_msg()
    }));
  EXPECT_NO_THROW((multisig_kex_msg{
      multisig_kex_msg{2, signing_skey, std::vector<crypto::public_key>{pubkey1, pubkey2, pubkey3}, crypto::null_skey}.get_msg()
    }));

  // test that keys can be recovered if stored in a message and the message's reverse

  // round 1
  const multisig_kex_msg msg_rnd1{1, signing_skey, std::vector<crypto::public_key>{pubkey1}, ancillary_skey};
  const multisig_kex_msg msg_rnd1_reverse{msg_rnd1.get_msg()};
  EXPECT_EQ(msg_rnd1.get_round(), 1);
  EXPECT_EQ(msg_rnd1.get_round(), msg_rnd1_reverse.get_round());
  EXPECT_EQ(msg_rnd1.get_signing_pubkey(), signing_pubkey);
  EXPECT_EQ(msg_rnd1.get_signing_pubkey(), msg_rnd1_reverse.get_signing_pubkey());
  EXPECT_EQ(msg_rnd1.get_msg_pubkeys().size(), 0);
  EXPECT_EQ(msg_rnd1.get_msg_pubkeys().size(), msg_rnd1_reverse.get_msg_pubkeys().size());
  EXPECT_EQ(msg_rnd1.get_msg_privkey(), ancillary_skey);
  EXPECT_EQ(msg_rnd1.get_msg_privkey(), msg_rnd1_reverse.get_msg_privkey());

  // round 2
  const multisig_kex_msg msg_rnd2{2, signing_skey, std::vector<crypto::public_key>{pubkey1, pubkey2}, ancillary_skey};
  const multisig_kex_msg msg_rnd2_reverse{msg_rnd2.get_msg()};
  EXPECT_EQ(msg_rnd2.get_round(), 2);
  EXPECT_EQ(msg_rnd2.get_round(), msg_rnd2_reverse.get_round());
  EXPECT_EQ(msg_rnd2.get_signing_pubkey(), signing_pubkey);
  EXPECT_EQ(msg_rnd2.get_signing_pubkey(), msg_rnd2_reverse.get_signing_pubkey());
  ASSERT_EQ(msg_rnd2.get_msg_pubkeys().size(), 2);
  ASSERT_EQ(msg_rnd2.get_msg_pubkeys().size(), msg_rnd2_reverse.get_msg_pubkeys().size());
  EXPECT_EQ(msg_rnd2.get_msg_pubkeys()[0], pubkey1);
  EXPECT_EQ(msg_rnd2.get_msg_pubkeys()[1], pubkey2);
  EXPECT_EQ(msg_rnd2.get_msg_pubkeys()[0], msg_rnd2_reverse.get_msg_pubkeys()[0]);
  EXPECT_EQ(msg_rnd2.get_msg_pubkeys()[1], msg_rnd2_reverse.get_msg_pubkeys()[1]);
  EXPECT_EQ(msg_rnd2.get_msg_privkey(), crypto::null_skey);
  EXPECT_EQ(msg_rnd2.get_msg_privkey(), msg_rnd2_reverse.get_msg_privkey());
}

TEST(multisig, import_multisig_validation)
{
  using namespace multisig;

  // a 2-of-2 wallet pair is enough: no funded outputs are needed for this test, since the checks under test
  // run on the deserialized contents of an import blob before anything touches m_transfers
  const std::uint32_t M = 2, N = 2;
  std::vector<tools::wallet2> wallets(N);

  std::vector<std::string> initial_infos(wallets.size());
  for (size_t i = 0; i < wallets.size(); ++i)
  {
    make_wallet(i, wallets[i]);
    wallets[i].decrypt_keys("");
    initial_infos[i] = wallets[i].get_multisig_first_kex_msg();
    wallets[i].encrypt_keys("");
  }

  std::vector<std::string> intermediate_infos(wallets.size());
  for (size_t i = 0; i < wallets.size(); ++i)
    intermediate_infos[i] = wallets[i].make_multisig("", initial_infos, M);

  multisig_account_status ms_status{wallets[0].get_multisig_status()};
  while (!ms_status.is_ready)
  {
    intermediate_infos = exchange_round(wallets, intermediate_infos);
    ms_status = wallets[0].get_multisig_status();
  }

  wallets[0].decrypt_keys("");
  wallets[1].decrypt_keys("");

  // 2-of-2 => each signer holds exactly 1 multisig private key, and each output needs exactly
  // combinations_count(N-M, N-1) * kAlphaComponents = combinations_count(0, 1) * 2 = 2 LR nonce pairs
  ASSERT_EQ(1u, wallets[1].get_account().get_multisig_keys().size());
  const crypto::public_key other_signer = wallets[1].get_multisig_signer_public_key();

  // a fake output pubkey: any valid curve point works here, since it's only used to derive LR pairs/key
  // images with the right shape (main-subgroup curve points); it doesn't need to correspond to a real output
  crypto::public_key fake_out_key;
  ASSERT_TRUE(crypto::secret_key_to_public_key(rct::rct2sk(rct::skGen()), fake_out_key));

  crypto::key_image valid_pki;
  ASSERT_TRUE(generate_multisig_key_image(wallets[1].get_account().get_keys(), 0, fake_out_key, valid_pki));

  // each LR pair should come from its own independently drawn nonce: a real export never repeats
  // one, since two signing attempts sharing a nonce would risk leaking the secret key
  const auto make_lr =
    [&]() -> tools::wallet2::multisig_info::LR
    {
      tools::wallet2::multisig_info::LR lr;
      const crypto::secret_key k = rct::rct2sk(rct::skGen());
      crypto::public_key L, R;
      generate_multisig_LR(fake_out_key, k, L, R);
      lr.m_L = rct::pk2rct(L);
      lr.m_R = rct::pk2rct(R);
      return lr;
    };
  const tools::wallet2::multisig_info::LR valid_lr = make_lr();

  tools::wallet2::multisig_info valid_entry;
  valid_entry.m_signer = other_signer;
  valid_entry.m_LR = {valid_lr, make_lr()};
  valid_entry.m_partial_key_images = {valid_pki};

  // builds a raw multisig-info import blob (same wire format as wallet2::export_multisig()) for a single
  // fake output, so wallet2::import_multisig()'s per-output validation can be exercised directly
  const auto build_blob =
    [&](const crypto::public_key &header_signer, const tools::wallet2::multisig_info &entry) -> cryptonote::blobdata
    {
      std::vector<tools::wallet2::multisig_info> info{entry};
      std::stringstream oss;
      binary_archive<true> ar(oss);
      EXPECT_TRUE(::serialization::serialize(ar, info));

      const cryptonote::account_public_address &addr = wallets[0].get_account().get_keys().m_account_address;
      std::string header;
      header.append((const char *)&addr.m_spend_public_key, sizeof(crypto::public_key));
      header.append((const char *)&addr.m_view_public_key, sizeof(crypto::public_key));
      header.append((const char *)&header_signer, sizeof(crypto::public_key));

      return std::string("Monero multisig export\001") + wallets[0].encrypt_with_view_secret_key(header + oss.str());
    };

  // well-formed info is accepted
  EXPECT_NO_THROW(wallets[0].import_multisig({build_blob(other_signer, valid_entry)}, false));

  // wrong number of LR nonce pairs is rejected
  {
    tools::wallet2::multisig_info bad_entry = valid_entry;
    bad_entry.m_LR = {valid_lr};  // should be 2
    EXPECT_ANY_THROW(wallets[0].import_multisig({build_blob(other_signer, bad_entry)}, false));
  }

  // wrong number of partial key images is rejected
  {
    tools::wallet2::multisig_info bad_entry = valid_entry;
    bad_entry.m_partial_key_images.clear();  // should be 1
    EXPECT_ANY_THROW(wallets[0].import_multisig({build_blob(other_signer, bad_entry)}, false));
  }

  // a body-declared signer that doesn't match the header signer it was filed under is rejected
  {
    tools::wallet2::multisig_info bad_entry = valid_entry;
    bad_entry.m_signer = wallets[0].get_multisig_signer_public_key();
    EXPECT_ANY_THROW(wallets[0].import_multisig({build_blob(other_signer, bad_entry)}, false));
  }
}

TEST(multisig, composite_key_image_rejects_wrong_content)
{
  using namespace multisig;

  // same 2-of-2 shape as 'import_multisig_validation': each signer holds exactly 1 multisig
  // private key, and a composite needs combinations_count(N-M+1, N) = combinations_count(1, 2) = 2
  // distinct key image components (1 from each signer) to be considered complete
  const std::uint32_t M = 2, N = 2;
  std::vector<tools::wallet2> wallets(N);

  std::vector<std::string> initial_infos(wallets.size());
  for (size_t i = 0; i < wallets.size(); ++i)
  {
    make_wallet(i, wallets[i]);
    wallets[i].decrypt_keys("");
    initial_infos[i] = wallets[i].get_multisig_first_kex_msg();
    wallets[i].encrypt_keys("");
  }

  std::vector<std::string> intermediate_infos(wallets.size());
  for (size_t i = 0; i < wallets.size(); ++i)
    intermediate_infos[i] = wallets[i].make_multisig("", initial_infos, M);

  multisig_account_status ms_status{wallets[0].get_multisig_status()};
  while (!ms_status.is_ready)
  {
    intermediate_infos = exchange_round(wallets, intermediate_infos);
    ms_status = wallets[0].get_multisig_status();
  }

  wallets[0].decrypt_keys("");
  wallets[1].decrypt_keys("");

  // a real one-time output address for the multisig account's main subaddress index, since
  // (unlike generate_multisig_key_image/generate_multisig_LR) generate_multisig_composite_key_image
  // first derives the output's base key image and requires it to actually belong to the account
  const crypto::secret_key tx_sk = rct::rct2sk(rct::skGen());
  crypto::public_key tx_pub_key;
  ASSERT_TRUE(crypto::secret_key_to_public_key(tx_sk, tx_pub_key));
  const cryptonote::account_public_address &addr = wallets[0].get_account().get_keys().m_account_address;
  crypto::key_derivation derivation;
  ASSERT_TRUE(crypto::generate_key_derivation(addr.m_view_public_key, tx_sk, derivation));
  crypto::public_key out_key;
  ASSERT_TRUE(crypto::derive_public_key(derivation, 0, addr.m_spend_public_key, out_key));

  std::unordered_map<crypto::public_key, cryptonote::subaddress_index> subaddresses;
  subaddresses[addr.m_spend_public_key] = {0, 0};

  // a genuine, distinct component from the other signer lets the composite complete
  crypto::key_image other_component;
  ASSERT_TRUE(generate_multisig_key_image(wallets[1].get_account().get_keys(), 0, out_key, other_component));

  crypto::key_image ki_good;
  EXPECT_TRUE(generate_multisig_composite_key_image(wallets[0].get_account().get_keys(), subaddresses, out_key,
    tx_pub_key, {}, 0, {other_component}, N, M, ki_good));

  // right count, wrong content: a duplicate of the local component instead of the other signer's.
  // proves the count check catches this collision, not wrong-but-distinct content in general.
  crypto::key_image local_component;
  ASSERT_TRUE(generate_multisig_key_image(wallets[0].get_account().get_keys(), 0, out_key, local_component));

  crypto::key_image ki_bad;
  EXPECT_FALSE(generate_multisig_composite_key_image(wallets[0].get_account().get_keys(), subaddresses, out_key,
    tx_pub_key, {}, 0, {local_component}, N, M, ki_bad));
}

// gives import_multisig() something real to validate: a funded, owned output whose composite key
// image can actually be computed, instead of the empty-m_transfers shortcut 'import_multisig_validation'
// relies on (there, n_outputs is always 0, so the per-output composite check never runs at all)
TEST(multisig, import_multisig_rejects_wrong_content_before_mutating_state)
{
  using namespace multisig;

  // same 2-of-2 shape as the tests above
  const std::uint32_t M = 2, N = 2;
  std::vector<tools::wallet2> wallets(N);

  std::vector<std::string> initial_infos(wallets.size());
  for (size_t i = 0; i < wallets.size(); ++i)
  {
    make_wallet(i, wallets[i]);
    wallets[i].decrypt_keys("");
    initial_infos[i] = wallets[i].get_multisig_first_kex_msg();
    wallets[i].encrypt_keys("");
  }

  std::vector<std::string> intermediate_infos(wallets.size());
  for (size_t i = 0; i < wallets.size(); ++i)
    intermediate_infos[i] = wallets[i].make_multisig("", initial_infos, M);

  multisig_account_status ms_status{wallets[0].get_multisig_status()};
  while (!ms_status.is_ready)
  {
    intermediate_infos = exchange_round(wallets, intermediate_infos);
    ms_status = wallets[0].get_multisig_status();
  }

  wallets[0].decrypt_keys("");
  wallets[1].decrypt_keys("");

  const crypto::public_key other_signer = wallets[1].get_multisig_signer_public_key();
  const cryptonote::account_public_address &addr = wallets[0].get_account().get_keys().m_account_address;

  // builds a real one-time output owned by wallets[0]'s main subaddress index, and the
  // transfer_details wallet2 needs to compute a composite key image for it
  const auto make_transfer = [&]() -> std::pair<tools::wallet2::transfer_details, crypto::public_key>
  {
    const crypto::secret_key tx_sk = rct::rct2sk(rct::skGen());
    crypto::public_key tx_pub_key;
    EXPECT_TRUE(crypto::secret_key_to_public_key(tx_sk, tx_pub_key));
    crypto::key_derivation derivation;
    EXPECT_TRUE(crypto::generate_key_derivation(addr.m_view_public_key, tx_sk, derivation));
    crypto::public_key out_key;
    EXPECT_TRUE(crypto::derive_public_key(derivation, 0, addr.m_spend_public_key, out_key));

    tools::wallet2::transfer_details td{};
    td.m_tx.vout.push_back(cryptonote::tx_out{1, cryptonote::txout_to_key{out_key}});
    EXPECT_TRUE(cryptonote::add_tx_pub_key_to_extra(td.m_tx, tx_pub_key));
    td.m_internal_output_index = 0;
    td.m_subaddr_index = {0, 0};
    td.m_key_image_partial = true;
    return {td, out_key};
  };

  const auto out0 = make_transfer();
  const auto out1 = make_transfer();
  wallet_accessor_test::get_transfers(wallets[0]) = {out0.first, out1.first};

  // output 0's entry is genuine: a fresh, distinct component from the other signer completes it
  crypto::key_image other_component;
  ASSERT_TRUE(generate_multisig_key_image(wallets[1].get_account().get_keys(), 0, out0.second, other_component));

  // output 1's entry has the right *count* (one partial key image, as a 2-of-2 export should carry)
  // but wrong *content*: a duplicate of wallet 0's own component for that output instead of a
  // genuine component from the other signer (as a cosigner export misaligned by one output would
  // produce). It must be rejected, and it must not let output 0's already-valid entry get installed
  // first.
  crypto::key_image duplicate_of_local_component;
  ASSERT_TRUE(generate_multisig_key_image(wallets[0].get_account().get_keys(), 0, out1.second, duplicate_of_local_component));

  // distinct nonces per entry, or import_multisig() rejects them as reused
  const auto make_lrs = [](const crypto::public_key &out_key) -> std::vector<tools::wallet2::multisig_info::LR>
  {
    std::vector<tools::wallet2::multisig_info::LR> lrs(multisig::signing::kAlphaComponents);
    for (auto &lr: lrs)
    {
      const crypto::secret_key k = rct::rct2sk(rct::skGen());
      crypto::public_key L, R;
      generate_multisig_LR(out_key, k, L, R);
      lr.m_L = rct::pk2rct(L);
      lr.m_R = rct::pk2rct(R);
    }
    return lrs;
  };

  tools::wallet2::multisig_info entry0;
  entry0.m_signer = other_signer;
  entry0.m_LR = make_lrs(out0.second);
  entry0.m_partial_key_images = {other_component};

  // sanity check: output 0's genuine entry is accepted
  EXPECT_NO_THROW(wallet_accessor_test::get_multisig_composite_key_image(wallets[0], 0, {entry0}));

  tools::wallet2::multisig_info entry1;
  entry1.m_signer = other_signer;
  entry1.m_LR = make_lrs(out1.second);
  entry1.m_partial_key_images = {duplicate_of_local_component};

  // builds a raw multisig-info import blob (same wire format as wallet2::export_multisig()),
  // one entry per output, in m_transfers order
  std::vector<tools::wallet2::multisig_info> info{entry0, entry1};
  std::stringstream oss;
  binary_archive<true> ar(oss);
  ASSERT_TRUE(::serialization::serialize(ar, info));
  std::string header;
  header.append((const char *)&addr.m_spend_public_key, sizeof(crypto::public_key));
  header.append((const char *)&addr.m_view_public_key, sizeof(crypto::public_key));
  header.append((const char *)&other_signer, sizeof(crypto::public_key));
  const cryptonote::blobdata blob = std::string("Monero multisig export\001")
    + wallets[0].encrypt_with_view_secret_key(header + oss.str());

  // must fail the composite key image check, not an earlier one
  try
  {
    wallets[0].import_multisig({blob}, false);
    FAIL() << "import_multisig() accepted a wrong-content partial key image";
  }
  catch (const tools::error::wallet_internal_error &e)
  {
    EXPECT_STREQ(e.what(), "Failed to generate key image");
  }

  // nothing was installed: output 0's entry, despite being individually valid, must not have been
  // written before output 1 was found to be bad
  const tools::wallet2::transfer_container &transfers = wallet_accessor_test::get_transfers(wallets[0]);
  EXPECT_TRUE(transfers[0].m_multisig_info.empty());
  EXPECT_TRUE(transfers[1].m_multisig_info.empty());
  EXPECT_TRUE(wallet_accessor_test::get_multisig_rescan_info(wallets[0]).empty());
}

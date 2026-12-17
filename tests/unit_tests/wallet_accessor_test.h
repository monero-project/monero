// Copyright (c) 2026, The Monero Project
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

// shared so unit_tests has a single definition (ODR)

#include <string>
#include <vector>

#include "crypto/chacha.h"
#include "wallet/wallet2.h"

class wallet_accessor_test
{
public:
    static void set_monero_c_passphrase(tools::wallet2 &wallet, const std::string &passphrase)
    {
        auto &keys = const_cast<cryptonote::account_keys&>(wallet.get_account().get_keys());
        keys.m_monero_c_passphrase.buffer.assign(passphrase.begin(), passphrase.end());
    }

    static bool has_custom_background_key(const tools::wallet2 &wallet)
    {
        return !!wallet.m_custom_background_key;
    }

    static bool watch_only_keys_contain_custom_background_key(tools::wallet2 &wallet,
        const epee::wipeable_string &original_password, const epee::wipeable_string &watch_only_password)
    {
        crypto::chacha_key original_key, watch_only_key;
        wallet.generate_chacha_key_from_password(original_password, original_key);
        wallet.generate_chacha_key_from_password(watch_only_password, watch_only_key);
        const auto keys_file_data = wallet.get_keys_file_data(watch_only_key, original_key, true, false, true);
        if (!keys_file_data)
            return false;
        std::string json(keys_file_data->account_data.size(), '\0');
        crypto::chacha20(keys_file_data->account_data.data(), keys_file_data->account_data.size(),
            watch_only_key, keys_file_data->iv, &json[0]);
        const bool contains_key = json.find("\"custom_background_key\"") != std::string::npos;
        memwipe(&json[0], json.size());
        return contains_key;
    }

    static void set_balance_test_data(tools::wallet2 &wallet)
    {
        while (wallet.m_blockchain.size() <= CRYPTONOTE_DEFAULT_TX_SPENDABLE_AGE)
            wallet.m_blockchain.push_back(crypto::null_hash);
        wallet.m_transfers.clear();
        wallet.m_unconfirmed_txs.clear();
        wallet.m_unconfirmed_payments.clear();

        const auto add_transfer = [&](uint32_t major, uint32_t minor, uint64_t amount,
                                      bool spent = false, uint64_t spent_height = 0,
                                      bool frozen = false, uint64_t block_height = 0)
        {
            tools::wallet2::transfer_details td{};
            td.m_subaddr_index = {major, minor};
            td.m_amount = amount;
            td.m_spent = spent;
            td.m_spent_height = spent_height;
            td.m_frozen = frozen;
            td.m_block_height = block_height;
            wallet.m_transfers.push_back(td);
        };

        add_transfer(0, 0, 100);
        add_transfer(0, 1, 40, true);
        add_transfer(0, 0, 30, true, 1);
        add_transfer(0, 0, 20, false, 0, true);
        add_transfer(0, 0, 5);
        add_transfer(0, 0, 500);
        add_transfer(1, 1, 70, false, 0, false, wallet.get_blockchain_current_height());
        add_transfer(2, 1, 5);
        add_transfer(2, 2, 15, false, 0, true);

        tools::wallet2::unconfirmed_transfer_details pending{};
        pending.m_subaddr_account = 1;
        pending.m_change = 9;
        pending.m_state = tools::wallet2::unconfirmed_transfer_details::pending;
        pending.m_dests.emplace_back(7, wallet.get_subaddress({1, 0}), true);
        pending.m_dests.emplace_back(11, wallet.get_subaddress({2, 0}), true);
        wallet.m_unconfirmed_txs.emplace(crypto::null_hash, pending);

        crypto::hash failed_hash = crypto::null_hash;
        failed_hash.data[0] = 1;
        pending.m_change = 25;
        pending.m_state = tools::wallet2::unconfirmed_transfer_details::failed;
        wallet.m_unconfirmed_txs.emplace(failed_hash, pending);

        tools::wallet2::pool_payment_details incoming{};
        incoming.m_pd.m_amount = 13;
        incoming.m_pd.m_subaddr_index = {2, 0};
        wallet.m_unconfirmed_payments.emplace(crypto::null_hash, incoming);
    }

    static void forget_cached_key_image(tools::wallet2 &wallet, const size_t index)
    {
        crypto::key_image stale_key_image = AUTO_VAL_INIT(stale_key_image);
        tools::wallet2::transfer_details &td = wallet.m_transfers.at(index);
        td.m_key_image = stale_key_image;
        td.m_key_image_known = false;
        td.m_key_image_request = true;
        td.m_key_image_partial = false;
    }

    static crypto::public_key get_public_key(const tools::wallet2 &wallet, const size_t index)
    {
        return wallet.m_transfers.at(index).get_public_key();
    }

    static tools::wallet2::transfer_container &get_transfers(tools::wallet2 &wallet)
    {
        return wallet.m_transfers;
    }

    static std::vector<std::vector<tools::wallet2::multisig_info>> &get_multisig_rescan_info(tools::wallet2 &wallet)
    {
        return wallet.m_multisig_rescan_info;
    }

    static crypto::key_image get_multisig_composite_key_image(const tools::wallet2 &wallet, const size_t n,
        const std::vector<tools::wallet2::multisig_info> &infos)
    {
        return wallet.get_multisig_composite_key_image(n, infos);
    }
};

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
// 2. Redistributions in binary form must reproduce the above copyright notice, this list of
//    conditions and the following disclaimer in the documentation and/or other materials
//    provided with the distribution.
//
// 3. Neither the name of the copyright holder nor the names of its contributors may be
//    used to endorse or promote products derived from this software without specific prior
//    written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND ANY
// EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF
// MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL
// THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
// SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT
// OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
// HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR
// TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
// SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

// Fuzzes the wallet's pending-tx sanity checks (pending_tx_validation.cpp): these guard
// unsigned/pending tx sets handed to a wallet by an untrusted coordinator (exported
// unsigned-tx files or multisig transactions), so the wallet2::pending_tx /
// tx_construction_data structures are built from attacker-controlled bytes and pushed
// through sanity_check_pending_tx(), check_consistent_ins_outs() and
// sanity_check_tx_construction_data().
//
// The pending transaction is built with the real construction path
// (construct_tx_and_get_tx_key) and spends wallet-owned outputs: each source's
// real ring member is the one-time output key of a synthetic incoming
// transaction derived from the wallet keys, and the matching selected transfer
// carries the same output (including its m_tx.vout entry), mask, amount and
// global index.  Only then does key image derivation succeed inside
// construct_tx_and_get_tx_key() and do the validators' re-derivations match,
// so the checks actually run instead of rejecting the fixture up front.
// Mutations of the fuzz input drive the option profile, the amounts, the
// destination count and the wire format knobs; the input amount is fixed and
// change is computed from it, so every configuration stays balanced.

#include <cstring>
#include <string>
#include <vector>

#include <boost/lexical_cast.hpp>

#include "include_base_utils.h"
#include "crypto/crypto.h"
#include "cryptonote_core/cryptonote_tx_utils.h"
#include "ringct/rctOps.h"
#include "wallet/pending_tx_validation.h"
#include "wallet/wallet2_basic/wallet2_types.h"
#include "fuzzer/FuzzedDataProvider.h"
#include "fuzzer.h"

namespace
{
  // Deterministic, valid secret key: hash a fixed label and reduce modulo
  // the group order.  Repeated-byte scalars (e.g. all 0xab) exceed the
  // group order, so secret_key_to_public_key() would fail and every input
  // would return before reaching the validators.
  crypto::secret_key valid_secret_key(const char *label, std::size_t len)
  {
    crypto::hash h;
    crypto::cn_fast_hash(label, len, h);
    crypto::secret_key k;
    memcpy(k.data, h.data, sizeof(k.data));
    sc_reduce32(reinterpret_cast<unsigned char *>(k.data));
    return k;
  }

  // Deterministic valid curve point (for destinations and decoy ring
  // members): invalid points would make the transaction construction fail.
  crypto::public_key valid_public_key(uint64_t seed)
  {
    crypto::secret_key sk;
    crypto::hash_to_scalar(&seed, sizeof(seed), sk);
    crypto::public_key pk;
    if (!crypto::secret_key_to_public_key(sk, pk))
      pk = crypto::null_pkey;
    return pk;
  }
} // anonymous namespace

BEGIN_INIT_SIMPLE_FUZZER()
END_INIT_SIMPLE_FUZZER()

BEGIN_SIMPLE_FUZZER()
  FuzzedDataProvider fdp(buf, len);

  // Configuration from the back.
  const std::size_t n_vin = 1 + fdp.ConsumeIntegralInRange<std::size_t>(0, 1);
  const std::size_t n_dests = fdp.ConsumeIntegralInRange<std::size_t>(0, 3);
  const std::size_t extra_len = fdp.ConsumeIntegralInRange<std::size_t>(0, 48);
  const bool redacted = fdp.ConsumeBool();
  const bool allow_read_only = fdp.ConsumeBool();
  const bool use_view_tags = !fdp.ConsumeBool();
  const cryptonote::network_type nettype = (cryptonote::network_type)
      fdp.ConsumeIntegralInRange<unsigned>(0, 3);

  // Valid deterministic wallet account keys (see valid_secret_key above):
  // key derivation succeeds, so the validators are always reached.
  cryptonote::account_keys account_keys;
  account_keys.m_spend_secret_key = valid_secret_key("spend", 5);
  account_keys.m_view_secret_key = valid_secret_key("view", 4);
  crypto::public_key spend_pub, view_pub;
  if (!crypto::secret_key_to_public_key(account_keys.m_spend_secret_key, spend_pub))
    return 0;
  if (!crypto::secret_key_to_public_key(account_keys.m_view_secret_key, view_pub))
    return 0;
  account_keys.m_account_address.m_spend_public_key = spend_pub;
  account_keys.m_account_address.m_view_public_key = view_pub;

  std::unordered_map<crypto::public_key, cryptonote::subaddress_index> subaddresses;
  subaddresses.emplace(spend_pub, cryptonote::subaddress_index{});

  // Selected transfers: wallet-owned outputs of synthetic incoming
  // transactions.  Each source below spends exactly one of them, so key image
  // derivation inside construct_tx_and_get_tx_key() succeeds and the
  // validators' transfer cross-checks match (amounts, masks, global indices
  // and the one-time output key from the transfer's m_tx.vout).
  static constexpr uint64_t kTransferAmount = 4096;
  std::vector<wallet2_basic::transfer_details> transfers(n_vin);
  std::vector<cryptonote::tx_source_entry> sources(n_vin);
  for (std::size_t i = 0; i < n_vin; ++i)
  {
    // The incoming transaction that created the wallet-owned output.
    const std::string incoming_label = "incoming-tx-" + std::to_string(i);
    const crypto::secret_key incoming_tx_key =
        valid_secret_key(incoming_label.data(), incoming_label.size());
    crypto::public_key incoming_tx_pub;
    if (!crypto::secret_key_to_public_key(incoming_tx_key, incoming_tx_pub))
      return 0;
    crypto::key_derivation derivation;
    if (!crypto::generate_key_derivation(
            incoming_tx_pub, account_keys.m_view_secret_key, derivation))
      return 0;
    const std::string mask_label = "mask-" + std::to_string(i);
    const rct::key mask = rct::sk2rct(valid_secret_key(mask_label.data(), mask_label.size()));

    // The one-time output key owned by the wallet: E = Hs(view*R, 0) + spend.
    crypto::public_key real_output_key;
    if (!crypto::derive_public_key(derivation, 0, spend_pub, real_output_key))
      return 0;

    wallet2_basic::transfer_details &transfer = transfers[i];
    transfer.m_block_height = 1;
    transfer.m_txid = crypto::null_hash;
    transfer.m_internal_output_index = 0;
    transfer.m_global_output_index = fdp.ConsumeIntegralInRange<uint64_t>(0, 64);
    transfer.m_spent = false;
    transfer.m_frozen = false;
    transfer.m_spent_height = 0;
    transfer.m_amount = kTransferAmount;
    transfer.m_rct = true;
    transfer.m_key_image_known = true;
    transfer.m_mask = mask;
    transfer.m_subaddr_index = cryptonote::subaddress_index{};
    // The transfer carries the wallet-owned output it refers to.
    transfer.m_tx.version = 2;
    transfer.m_tx.vout.push_back(cryptonote::tx_out{
        0, cryptonote::txout_to_tagged_key{real_output_key, crypto::view_tag{}}});

    // Transaction sources: a ring of two valid output keys, with the
    // wallet-owned output as the real member and its commitment built from
    // the transfer's mask (what the validators re-derive).
    cryptonote::tx_source_entry &src = sources[i];
    src.outputs.resize(2);
    src.outputs[0].first = transfer.m_global_output_index;
    src.outputs[0].second.dest = rct::pk2rct(real_output_key);
    src.outputs[0].second.mask = rct::commit(transfer.m_amount, mask);
    src.outputs[1].first = 0x100000 + i;
    src.outputs[1].second.dest = rct::pk2rct(valid_public_key(0x60 + i));
    src.outputs[1].second.mask = rct::commit(transfer.m_amount, rct::zero());
    src.real_output = 0;
    src.amount = transfer.m_amount;
    src.rct = true;
    src.mask = mask;
    src.real_out_tx_key = incoming_tx_pub;
    src.real_output_in_tx_index = 0;
  }

  // Destinations: valid addresses owned by distinct derived keys, with the
  // wallet's own view key so the ephemeral key re-derivation in the
  // validator matches the construction.
  std::vector<cryptonote::tx_destination_entry> destinations(n_dests);
  uint64_t sum_dest_amounts = 0;
  for (std::size_t i = 0; i < n_dests; ++i)
  {
    cryptonote::tx_destination_entry d;
    d.amount = fdp.ConsumeIntegralInRange<uint64_t>(0, 512);
    d.addr.m_spend_public_key = valid_public_key(0x40 + i);
    d.addr.m_view_public_key = view_pub;
    d.is_subaddress = fdp.ConsumeBool();
    d.is_integrated = false;
    sum_dest_amounts += d.amount;
    destinations[i] = d;
  }
  const std::vector<uint8_t> tx_extra = fdp.ConsumeBytes<std::uint8_t>(extra_len);

  // The wallet pays the fee out of the fixed input amount and everything left
  // over returns as change, so the transaction stays balanced for any input.
  const uint64_t fee = fdp.ConsumeIntegralInRange<uint64_t>(0, 512);
  const uint64_t change_amount = kTransferAmount * n_vin - sum_dest_amounts - fee;
  const cryptonote::tx_destination_entry change_entry{
      change_amount, account_keys.m_account_address, false};

  // Build a genuinely valid, signed rct transaction with the real
  // construction path: the validators re-derive ephemeral keys, ecdh amounts
  // and commitments from the transaction key, so only a properly constructed
  // transaction can pass their checks.  The change output is part of the
  // destination list, like wallet2's splitted_dsts; construct_tx_and_get_tx_key
  // shuffles that list in place, so it must be captured afterwards to stay in
  // sync with tx.vout (wallet2 records it the same way).
  std::vector<cryptonote::tx_destination_entry> splitted_dsts = destinations;
  splitted_dsts.push_back(change_entry);
  cryptonote::transaction tx;
  crypto::secret_key tx_key;
  std::vector<crypto::secret_key> additional_tx_keys;
  const boost::optional<cryptonote::account_public_address> change_addr(
      account_keys.m_account_address);
  if (!cryptonote::construct_tx_and_get_tx_key(account_keys, subaddresses,
          sources, splitted_dsts, change_addr, tx_extra, tx, tx_key,
          additional_tx_keys, true, {rct::RangeProofPaddedBulletproof, 4}, use_view_tags))
    return 0;

  // Sources and inputs end up sorted by key image; record the key image each
  // transfer's spent output produced, mirroring an imported key image.
  for (std::size_t i = 0; i < sources.size(); ++i)
  {
    const crypto::public_key spent_output = rct::rct2pk(
        sources[i].outputs[sources[i].real_output].second.dest);
    for (auto &transfer : transfers)
    {
      if (transfer.get_public_key() == spent_output)
        transfer.m_key_image = boost::get<cryptonote::txin_to_key>(tx.vin[i]).k_image;
    }
  }

  tools::wallet2::pending_tx ptx{};
  ptx.tx = tx;
  ptx.tx_key = tx_key;
  ptx.additional_tx_keys = additional_tx_keys;
  // Key images in the wallet's format: space-separated, mirroring what
  // sanity_check_pending_tx() re-derives from the transaction's inputs.
  std::string key_images;
  for (const auto &in : tx.vin)
    key_images += boost::to_string(boost::get<cryptonote::txin_to_key>(in).k_image) + " ";
  ptx.key_images = key_images;
  ptx.fee = fee;
  ptx.dust = 0;
  ptx.dust_added_to_fee = false;
  ptx.change_dts = change_entry;
  for (std::size_t i = 0; i < n_vin; ++i)
    ptx.selected_transfers.push_back(i);
  ptx.dests = destinations;

  // construction_data mirroring the tx above.
  tools::wallet2::tx_construction_data &cd = ptx.construction_data;
  cd.use_rct = true;
  cd.rct_config = {rct::RangeProofPaddedBulletproof, 4};
  cd.use_view_tags = use_view_tags;
  cd.unlock_time = 0;
  cd.extra = ptx.tx.extra;
  cd.subaddr_account = 0;
  cd.subaddr_indices.insert(0);
  cd.change_dts = ptx.change_dts;
  cd.selected_transfers = ptx.selected_transfers;
  cd.dests = ptx.dests;
  cd.sources = sources;
  cd.splitted_dsts = splitted_dsts;

  // The checks under test: each validator runs on its own, so a throw from
  // one cannot prevent the others from being exercised on the same input.
  const auto run_validator = [](const char *name, auto &&check) {
    try
    {
      check();
    }
    catch (const std::exception &) {}
  };
  run_validator("pending_tx", [&] {
    tools::wallet::sanity_check_pending_tx(ptx, nettype, account_keys,
        subaddresses, transfers, redacted, std::nullopt, allow_read_only);
  });
  run_validator("ins_outs", [&] {
    tools::wallet::check_consistent_ins_outs(
        std::vector<tools::wallet2::pending_tx>{ptx});
  });
  run_validator("tx_construction_data", [&] {
    tools::wallet::sanity_check_tx_construction_data(ptx.construction_data);
  });
  run_validator("unsigned_tx_set", [&] {
    tools::wallet::sanity_check_unsigned_tx_set(
        std::vector<tools::wallet2::tx_construction_data>{cd},
        account_keys, subaddresses);
  });
  run_validator("pending_tx_set", [&] {
    tools::wallet::sanity_check_pending_tx_set(
        std::vector<tools::wallet2::pending_tx>{ptx},
        nettype, account_keys, subaddresses, transfers, redacted, std::nullopt, allow_read_only);
  });
END_SIMPLE_FUZZER()

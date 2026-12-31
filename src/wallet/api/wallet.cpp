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


#include "wallet.h"
#include "wallet_manager.h"
#include "crypto/crypto.h"
#include "enote_details.h"
#include "device/device.hpp"
#include "net/net_ssl.h"
#include "pending_transaction.h"
#include "string_tools.h"
#include "unsigned_transaction.h"
#include "transaction_history.h"
#include "address_book.h"
#include "subaddress.h"
#include "subaddress_account.h"
#include "common_defines.h"
#include "common/notify.h"
#include "common/util.h"
#include "scope_guard.h"
#include "multisig/multisig_account.h"
#include "memwipe.h"
#include "scope_guard.h"

#include "mnemonics/electrum-words.h"
#include "mnemonics/english.h"
#include <algorithm>
#include "wallet/fee_priority.h"
#include "wallet/wallet_errors.h"
#include <boost/format.hpp>
#include <boost/program_options.hpp>
#include <cstring>
#include <sstream>
#include <unordered_map>

#ifdef _WIN32
#include <boost/locale.hpp>
#endif

#include <boost/filesystem.hpp>

using namespace std;
using namespace cryptonote;

#undef MONERO_DEFAULT_LOG_CATEGORY
#define MONERO_DEFAULT_LOG_CATEGORY "WalletAPI"

#define LOCK_REFRESH() \
    bool refresh_enabled = m_refreshEnabled; \
    m_refreshEnabled = false; \
    stop(); \
    m_refreshCV.notify_one(); \
    boost::mutex::scoped_lock lock(m_refreshMutex); \
    boost::lock_guard<boost::recursive_mutex> lock2(m_refreshMutex2); \
    const epee::scope_guard scope_exit_handler([&](){ \
        /* m_refreshMutex's still locked here */ \
        if (refresh_enabled) \
            startRefresh(); \
    })

#define PRE_VALIDATE_BACKGROUND_SYNC() \
  do \
  { \
    clearStatus(); \
    if (m_wallet->key_on_device()) \
    { \
        setStatusError(tr("HW wallet cannot use background sync")); \
        return false; \
    } \
    if (watchOnly()) \
    { \
        setStatusError(tr("View only wallet cannot use background sync")); \
        return false; \
    } \
    if (m_wallet->get_multisig_status().multisig_is_active) \
    { \
        setStatusError(tr("Multisig wallet cannot use background sync")); \
        return false; \
    } \
  } while (0)

namespace Monero {

namespace {
    // copy-pasted from simplewallet
    static const int    DEFAULT_REFRESH_INTERVAL_MILLIS = 1000 * 10;
    // limit maximum refresh interval as one minute
    static const int    MAX_REFRESH_INTERVAL_MILLIS = 1000 * 60 * 1;
    // Default refresh interval when connected to remote node
    static const int    DEFAULT_REMOTE_NODE_REFRESH_INTERVAL_MILLIS = 1000 * 10;

    std::string get_default_ringdb_path(cryptonote::network_type nettype)
    {
      boost::filesystem::path dir = tools::get_default_data_dir();
      // remove .bitmonero, replace with .shared-ringdb
      dir = dir.remove_filename();
      dir /= ".shared-ringdb";
      if (nettype == cryptonote::TESTNET)
        dir /= "testnet";
      else if (nettype == cryptonote::STAGENET)
        dir /= "stagenet";
      return dir.string();
    }

    void checkMultisigWalletReady(const tools::wallet2* wallet) {
        if (!wallet) {
            throw runtime_error("Wallet is not initialized yet");
        }

        const multisig::multisig_account_status ms_status{wallet->get_multisig_status()};

        if (!ms_status.multisig_is_active) {
            throw runtime_error("Wallet is not multisig");
        }

        if (!ms_status.is_ready) {
            throw runtime_error("Multisig wallet is not finalized yet");
        }
    }
    void checkMultisigWalletReady(const std::unique_ptr<tools::wallet2> &wallet) {
        return checkMultisigWalletReady(wallet.get());
    }

    void checkMultisigWalletNotReady(const tools::wallet2* wallet) {
        if (!wallet) {
            throw runtime_error("Wallet is not initialized yet");
        }

        const multisig::multisig_account_status ms_status{wallet->get_multisig_status()};

        if (!ms_status.multisig_is_active) {
            throw runtime_error("Wallet is not multisig");
        }

        if (ms_status.is_ready) {
            throw runtime_error("Multisig wallet is already finalized");
        }
    }
    void checkMultisigWalletNotReady(const std::unique_ptr<tools::wallet2> &wallet) {
        return checkMultisigWalletNotReady(wallet.get());
    }
}

struct Wallet2CallbackImpl : public tools::i_wallet2_callback
{

    Wallet2CallbackImpl(WalletImpl * wallet)
     : m_listener(nullptr)
     , m_wallet(wallet)
    {

    }

    ~Wallet2CallbackImpl()
    {

    }

    void setListener(WalletListener * listener)
    {
        m_listener = listener;
    }

    WalletListener * getListener() const
    {
        return m_listener;
    }

    virtual void on_new_block(uint64_t height, const cryptonote::block& block)
    {
        // Don't flood the GUI with signals. On fast refresh - send signal every 1000th block
        // get_refresh_from_block_height() returns the blockheight from when the wallet was 
        // created or the restore height specified when wallet was recovered
        if(height >= m_wallet->m_wallet->get_refresh_from_block_height() || height % 1000 == 0) {
            // LOG_PRINT_L3(__FUNCTION__ << ": new block. height: " << height);
            if (m_listener) {
                m_listener->newBlock(height);
            }
        }
    }

    virtual void on_money_received(uint64_t height, const crypto::hash &txid, const cryptonote::transaction& tx, uint64_t amount, uint64_t burnt, const cryptonote::subaddress_index& subaddr_index, const crypto::hash &payment_id, bool is_change, uint64_t unlock_time, const crypto::public_key& enote_pub_key)
    {

        std::string tx_hash =  epee::string_tools::pod_to_hex(txid);
        std::string enote_pub_key_str = epee::string_tools::pod_to_hex(enote_pub_key);

        LOG_PRINT_L3(__FUNCTION__ << ": money received. height:  " << height
                     << ", tx: " << tx_hash
                     << ", amount: " << print_money(amount - burnt)
                     << ", burnt: " << print_money(burnt)
                     << ", raw_output_value: " << print_money(amount)
                     << ", idx: " << subaddr_index);
        // do not signal on received tx if unattended wallet is not synchronized completely
        if (m_listener && (m_wallet->synchronized() || !m_wallet->m_wallet->is_unattended())) {
            m_listener->moneyReceived(tx_hash, amount - burnt, burnt, enote_pub_key_str, is_change, tx.is_coinbase());
            m_listener->updated();
        }
    }

    virtual void on_unconfirmed_money_received(uint64_t height, const crypto::hash &txid, const cryptonote::transaction& tx, uint64_t amount, const cryptonote::subaddress_index& subaddr_index)
    {

        std::string tx_hash =  epee::string_tools::pod_to_hex(txid);

        LOG_PRINT_L3(__FUNCTION__ << ": unconfirmed money received. height:  " << height
                     << ", tx: " << tx_hash
                     << ", amount: " << print_money(amount)
                     << ", idx: " << subaddr_index);
        // do not signal on received tx if unattended wallet is not synchronized completely
        if (m_listener && (m_wallet->synchronized() || !m_wallet->m_wallet->is_unattended())) {
            m_listener->unconfirmedMoneyReceived(tx_hash, amount);
            m_listener->updated();
        }
    }

    virtual void on_money_spent(uint64_t height, const crypto::hash &txid, const cryptonote::transaction& in_tx,
                                uint64_t amount, const cryptonote::transaction& spend_tx, const cryptonote::subaddress_index& subaddr_index,
                                const crypto::public_key& enote_pub_key)
    {
        // TODO;
        std::string tx_hash = epee::string_tools::pod_to_hex(txid);
        std::string enote_pub_key_str = epee::string_tools::pod_to_hex(enote_pub_key);
        LOG_PRINT_L3(__FUNCTION__ << ": money spent. height:  " << height
                     << ", tx: " << tx_hash
                     << ", amount: " << print_money(amount)
                     << ", idx: " << subaddr_index);
        // do not signal on sent tx if unattended wallet is not synchronized completely
        if (m_listener && (m_wallet->synchronized() || !m_wallet->m_wallet->is_unattended())) {
            m_listener->moneySpent(tx_hash, amount, enote_pub_key_str, std::make_pair(subaddr_index.major, subaddr_index.minor));
            m_listener->updated();
        }
    }

    virtual void on_skip_transaction(uint64_t height, const crypto::hash &txid, const cryptonote::transaction& tx)
    {
        // TODO;
    }

    virtual void on_device_button_request(uint64_t code)
    {
      if (m_listener) {
        m_listener->onDeviceButtonRequest(code);
      }
    }

    virtual void on_device_button_pressed()
    {
      if (m_listener) {
        m_listener->onDeviceButtonPressed();
      }
    }

    virtual boost::optional<epee::wipeable_string> on_device_pin_request()
    {
      if (m_listener) {
        auto pin = m_listener->onDevicePinRequest();
        if (pin){
          return boost::make_optional(epee::wipeable_string((*pin).data(), (*pin).size()));
        }
      }
      return boost::none;
    }

    virtual boost::optional<epee::wipeable_string> on_device_passphrase_request(bool & on_device)
    {
      if (m_listener) {
        auto passphrase = m_listener->onDevicePassphraseRequest(on_device);
        if (passphrase) {
          return boost::make_optional(epee::wipeable_string((*passphrase).data(), (*passphrase).size()));
        }
      } else {
        on_device = true;
      }
      return boost::none;
    }

    virtual void on_device_progress(const hw::device_progress & event)
    {
      if (m_listener) {
        m_listener->onDeviceProgress(DeviceProgress(event.progress(), event.indeterminate()));
      }
    }

    virtual void on_reorg(std::uint64_t height, std::uint64_t blocks_detached, std::size_t transfers_detached)
    {
        if (m_listener) {
            m_listener->onReorg(height, blocks_detached, transfers_detached);
        }
    }

    virtual boost::optional<epee::wipeable_string> on_get_password(const char *reason)
    {
        if (m_listener) {
            auto password = m_listener->onGetPassword(reason);
            if (password) {
                auto wipeable_pw = boost::optional<epee::wipeable_string>(*password);
                memwipe(&((*password)[0]), (*password).size());
                return wipeable_pw;
            }
        }
        return boost::none;
    }

    WalletListener * m_listener;
    WalletImpl     * m_wallet;
};

WalletKeysDecryptGuard::~WalletKeysDecryptGuard() {}

struct WalletKeysDecryptGuardImpl: public WalletKeysDecryptGuard
{
    WalletKeysDecryptGuardImpl(tools::wallet2 &w, const epee::wipeable_string &password):
        u(w, &password)
    {}

    ~WalletKeysDecryptGuardImpl() override = default;

    tools::wallet_keys_unlocker u;
};

Wallet::~Wallet() {}

WalletListener::~WalletListener() {}


string Wallet::displayAmount(uint64_t amount)
{
    return cryptonote::print_money(amount);
}

uint64_t Wallet::amountFromString(const string &amount)
{
    uint64_t result = 0;
    cryptonote::parse_amount(result, amount);
    return result;
}

uint64_t Wallet::amountFromDouble(double amount)
{
    std::stringstream ss;
    ss << std::fixed << std::setprecision(CRYPTONOTE_DISPLAY_DECIMAL_POINT) << amount;
    return amountFromString(ss.str());
}

std::string Wallet::genPaymentId()
{
    crypto::hash8 payment_id = crypto::rand<crypto::hash8>();
    return epee::string_tools::pod_to_hex(payment_id);

}

bool Wallet::paymentIdValid(const string &paiment_id)
{
    crypto::hash8 pid8;
    if (tools::wallet2::parse_short_payment_id(paiment_id, pid8))
        return true;
    crypto::hash pid;
    if (tools::wallet2::parse_long_payment_id(paiment_id, pid))
        return true;
    return false;
}

bool Wallet::isSubaddress(const std::string &address, NetworkType nettype)
{
  cryptonote::address_parse_info info;
  return get_account_address_from_str(info, static_cast<cryptonote::network_type>(nettype), address) ? info.is_subaddress : false;
}

std::string Wallet::getAddressFromIntegrated(const std::string &address, NetworkType nettype)
{
  cryptonote::address_parse_info info;
  if (!get_account_address_from_str(info, static_cast<cryptonote::network_type>(nettype), address))
    return "";
  return get_account_address_as_str(static_cast<cryptonote::network_type>(nettype), info.is_subaddress, info.address);
}

bool Wallet::addressValid(const std::string &str, NetworkType nettype)
{
  cryptonote::address_parse_info info;
  return get_account_address_from_str(info, static_cast<cryptonote::network_type>(nettype), str);
}

bool Wallet::keyValid(const std::string &secret_key_string, const std::string &address_string, bool isViewKey, NetworkType nettype, std::string &error)
{
  cryptonote::address_parse_info info;
  if(!get_account_address_from_str(info, static_cast<cryptonote::network_type>(nettype), address_string)) {
      error = tr("Failed to parse address");
      return false;
  }
  
  cryptonote::blobdata key_data;
  if(!epee::string_tools::parse_hexstr_to_binbuff(secret_key_string, key_data) || key_data.size() != sizeof(crypto::secret_key))
  {
      error = tr("Failed to parse key");
      return false;
  }
  crypto::secret_key key;
  memcpy(&unwrap(unwrap(key)), key_data.data(), sizeof(key));

  // check the key match the given address
  crypto::public_key pkey;
  if (!crypto::secret_key_to_public_key(key, pkey)) {
      error = tr("failed to verify key");
      return false;
  }
  bool matchAddress = false;
  if(isViewKey)
      matchAddress = info.address.m_view_public_key == pkey;
  else
      matchAddress = info.address.m_spend_public_key == pkey;

  if(!matchAddress) {
      error = tr("key does not match address");
      return false;
  }
  
  return true;
}

std::string Wallet::paymentIdFromAddress(const std::string &str, NetworkType nettype)
{
  cryptonote::address_parse_info info;
  if (!get_account_address_from_str(info, static_cast<cryptonote::network_type>(nettype), str))
    return "";
  if (!info.has_payment_id)
    return "";
  return epee::string_tools::pod_to_hex(info.payment_id);
}

uint64_t Wallet::maximumAllowedAmount()
{
    return std::numeric_limits<uint64_t>::max();
}

bool Wallet::walletExists(const std::string &path, bool &key_file_exists, bool &wallet_file_exists)
{
    tools::wallet2::wallet_exists(path, key_file_exists, wallet_file_exists);
    return (key_file_exists || wallet_file_exists);
}

void Wallet::init(const char *argv0, const char *default_log_base_name, const std::string &log_path, bool console) {
#ifdef _WIN32
    // Activate UTF-8 support for Boost filesystem classes on Windows
    std::locale::global(boost::locale::generator().generate(""));
    boost::filesystem::path::imbue(std::locale());
#endif
    epee::string_tools::set_module_name_and_folder(argv0);
    mlog_configure(log_path.empty() ? mlog_get_default_log_path(default_log_base_name) : log_path.c_str(), console);
}

void Wallet::debug(const std::string &category, const std::string &str) {
    MCDEBUG(category.empty() ? MONERO_DEFAULT_LOG_CATEGORY : category.c_str(), str);
}

void Wallet::info(const std::string &category, const std::string &str) {
    MCINFO(category.empty() ? MONERO_DEFAULT_LOG_CATEGORY : category.c_str(), str);
}

void Wallet::warning(const std::string &category, const std::string &str) {
    MCWARNING(category.empty() ? MONERO_DEFAULT_LOG_CATEGORY : category.c_str(), str);
}

void Wallet::error(const std::string &category, const std::string &str) {
    MCERROR(category.empty() ? MONERO_DEFAULT_LOG_CATEGORY : category.c_str(), str);
}

///////////////////////// WalletImpl implementation ////////////////////////
WalletImpl::WalletImpl(NetworkType nettype, uint64_t kdf_rounds, const bool unattended /* = true */)
    :m_wallet(nullptr)
    , m_status(Wallet::Status_Ok)
    , m_wallet2Callback(nullptr)
    , m_recoveringFromSeed(false)
    , m_recoveringFromDevice(false)
    , m_synchronized(false)
    , m_rebuildWalletCache(false)
    , m_is_connected(false)
    , m_refreshRescanOptions(0)
    , m_enotesHashBeforeKeepKeyImagesRescan(crypto::null_hash)
    , m_nEnotesBeforeKeepKeyImagesRescan(0)
    , m_kdf_rounds(kdf_rounds)
{
    m_wallet.reset(new tools::wallet2(static_cast<cryptonote::network_type>(nettype), kdf_rounds, unattended));
    m_history.reset(new TransactionHistoryImpl(this));
    m_wallet2Callback.reset(new Wallet2CallbackImpl(this));
    m_wallet->callback(m_wallet2Callback.get());
    m_refreshThreadDone = false;
    m_refreshEnabled = false;
    m_addressBook.reset(new AddressBookImpl(this));
    m_subaddress.reset(new SubaddressImpl(this));
    m_subaddressAccount.reset(new SubaddressAccountImpl(this));


    m_refreshIntervalMillis = DEFAULT_REFRESH_INTERVAL_MILLIS;

    m_refreshThread = boost::thread([this] () {
        this->refreshThreadFunc();
    });

}

WalletImpl::~WalletImpl()
{

    LOG_PRINT_L1(__FUNCTION__);
    // Pause refresh thread - prevents refresh from starting again
    WalletImpl::pauseRefresh(); // Call the method directly (not polymorphically) to protect against UB in destructor.
    // Close wallet - stores cache and stops ongoing refresh operation 
    close(false); // do not store wallet as part of the closing activities
    // Stop refresh thread
    stopRefresh();
    // Clear callback after refresh thread joined
    m_wallet->callback(NULL);

    if (m_wallet2Callback->getListener()) {
      m_wallet2Callback->getListener()->onSetWallet(nullptr);
    }

    LOG_PRINT_L1(__FUNCTION__ << " finished");
}

bool WalletImpl::create(const std::string &path, const std::string &password, const std::string &language, bool create_address_file /* = false */, bool non_deterministic /* = false */)
{

    clearStatus();
    m_recoveringFromSeed = false;
    m_recoveringFromDevice = false;
    bool keys_file_exists;
    bool wallet_file_exists;
    Wallet::walletExists(path, keys_file_exists, wallet_file_exists);
    LOG_PRINT_L3("wallet_path: " << path << "");
    LOG_PRINT_L3("keys_file_exists: " << std::boolalpha << keys_file_exists << std::noboolalpha
                 << "  wallet_file_exists: " << std::boolalpha << wallet_file_exists << std::noboolalpha);


    // add logic to error out if new wallet requested but named wallet file exists
    if (keys_file_exists || wallet_file_exists) {
        std::string error = "attempting to generate or restore wallet, but specified file(s) exist.  Exiting to not risk overwriting.";
        LOG_ERROR(error);
        setStatusCritical(error);
        return false;
    }
    if (!non_deterministic)
        setSeedLanguage(language);
    if (!statusOk())
        return false;
    crypto::secret_key recovery_val, secret_key;
    try {
        recovery_val = m_wallet->generate(path, password, secret_key, /* recover */ false, non_deterministic, create_address_file);
        clearStatus();
    } catch (const std::exception &e) {
        LOG_ERROR("Error creating wallet: " << e.what());
        setStatusCritical(e.what());
        return false;
    }
    m_wallet->set_ring_database(get_default_ringdb_path(m_wallet->nettype()));
    return true;
}

bool WalletImpl::createWatchOnly(const std::string &path, const std::string &password, const std::string &language) const
{
    clearStatus();
    const auto ms_status = m_wallet->get_multisig_status();
    if (ms_status.multisig_is_active && !ms_status.is_ready) {
        setStatusError(tr("This multisig wallet is not yet finalized"));
        return false;
    }
    boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);

    std::unique_ptr<tools::wallet2> view_wallet(new tools::wallet2(m_wallet->nettype()));

    // Store same refresh height as original wallet
    view_wallet->set_refresh_from_block_height(m_wallet->get_refresh_from_block_height());

    bool keys_file_exists;
    bool wallet_file_exists;
    Wallet::walletExists(path, keys_file_exists, wallet_file_exists);
    LOG_PRINT_L3("wallet_path: " << path << "");
    LOG_PRINT_L3("keys_file_exists: " << std::boolalpha << keys_file_exists << std::noboolalpha
                 << "  wallet_file_exists: " << std::boolalpha << wallet_file_exists << std::noboolalpha);

    // add logic to error out if new wallet requested but named wallet file exists
    if (keys_file_exists || wallet_file_exists) {
        std::string error = "attempting to generate view only wallet, but specified file(s) exist.  Exiting to not risk overwriting.";
        LOG_ERROR(error);
        setStatusError(error);
        return false;
    }
    // TODO: validate language
    view_wallet->set_seed_language(language);

    const crypto::secret_key viewkey = m_wallet->get_account().get_keys().m_view_secret_key;
    const cryptonote::account_public_address address = m_wallet->get_account().get_keys().m_account_address;

    try {
        // Generate view only wallet
        view_wallet->generate(path, password, address, viewkey);

        // Preserve complete output metadata
        tools::wallet2::transfer_container transfers;
        m_wallet->get_transfers(transfers);
        for (auto &td : transfers)
        {
            memwipe(td.m_multisig_k.data(), td.m_multisig_k.size() * sizeof(td.m_multisig_k[0]));
            td.m_multisig_k.clear();
        }
        view_wallet->import_outputs(std::make_tuple(uint64_t{0}, uint64_t{transfers.size()}, transfers));

        // Copy scanned blockchain
        auto bc = m_wallet->export_blockchain();
        view_wallet->import_blockchain(bc);

        // copy payments
        auto payments = m_wallet->export_payments();
        view_wallet->import_payments(payments);

        // copy confirmed outgoing payments
        std::list<std::pair<crypto::hash, tools::wallet2::confirmed_transfer_details>> out_payments;
        m_wallet->get_payments_out(out_payments, 0);
        view_wallet->import_payments_out(out_payments);

        // Export/Import key images
        // We already know the spent status from the outputs we exported, thus no need to check them again
        auto key_images = m_wallet->export_key_images(true/*all*/);
        uint64_t spent = 0;
        uint64_t unspent = 0;
        view_wallet->import_key_images(key_images.second, key_images.first, spent, unspent, false);
        clearStatus();
    } catch (const std::exception &e) {
        LOG_ERROR("Error creating view only wallet: " << e.what());
        setStatusError(e.what());
        return false;
    }
    // Store wallet
    view_wallet->store();
    return true;
}

bool WalletImpl::recoverFromKeys(const std::string &path,
                                const std::string &language,
                                const std::string &address_string,
                                const std::string &viewkey_string,
                                const std::string &spendkey_string)
{
    return recoverFromKeysWithPassword(path, "", language, address_string, viewkey_string, spendkey_string);
}

bool WalletImpl::recoverFromKeysWithPassword(const std::string &path,
                                 const std::string &password,
                                 const std::string &language,
                                 const std::string &address_string,
                                 const std::string &viewkey_string,
                                 const std::string &spendkey_string /* = "" */,
                                 const bool create_address_file /* = false */)
{
    clearStatus();
    m_recoveringFromSeed = true;
    m_recoveringFromDevice = false;
    cryptonote::address_parse_info info;
    if(!get_account_address_from_str(info, m_wallet->nettype(), address_string))
    {
        setStatusError(tr("failed to parse address"));
        return false;
    }

    // parse optional spend key
    crypto::secret_key spendkey;
    bool has_spendkey = false;
    if (!spendkey_string.empty()) {
        cryptonote::blobdata spendkey_data;
        if(!epee::string_tools::parse_hexstr_to_binbuff(spendkey_string, spendkey_data) || spendkey_data.size() != sizeof(crypto::secret_key))
        {
            setStatusError(tr("failed to parse secret spend key"));
            return false;
        }
        has_spendkey = true;
        memcpy(&unwrap(unwrap(spendkey)), spendkey_data.data(), sizeof(spendkey));
    }

    // parse view secret key
    bool has_viewkey = true;
    crypto::secret_key viewkey;
    if (viewkey_string.empty()) {
        if(has_spendkey) {
          has_viewkey = false;
        }
        else {
          setStatusError(tr("Neither view key nor spend key supplied, cancelled"));
          return false;
        }
    }
    if(has_viewkey) {
      cryptonote::blobdata viewkey_data;
      if(!epee::string_tools::parse_hexstr_to_binbuff(viewkey_string, viewkey_data) || viewkey_data.size() != sizeof(crypto::secret_key))
      {
          setStatusError(tr("failed to parse secret view key"));
          return false;
      }
      memcpy(&unwrap(unwrap(viewkey)), viewkey_data.data(), sizeof(viewkey));
    }
    // check the spend and view keys match the given address
    crypto::public_key pkey;
    if(has_spendkey) {
        if (!crypto::secret_key_to_public_key(spendkey, pkey)) {
            setStatusError(tr("failed to verify secret spend key"));
            return false;
        }
        if (info.address.m_spend_public_key != pkey) {
            setStatusError(tr("spend key does not match address"));
            return false;
        }
    }
    if(has_viewkey) {
       if (!crypto::secret_key_to_public_key(viewkey, pkey)) {
           setStatusError(tr("failed to verify secret view key"));
           return false;
       }
       if (info.address.m_view_public_key != pkey) {
           setStatusError(tr("view key does not match address"));
           return false;
       }
    }

    try
    {
        if (has_spendkey && has_viewkey) {
            m_wallet->generate(path, password, info.address, spendkey, viewkey, create_address_file);
            LOG_PRINT_L1("Generated new wallet from spend key and view key");
        }
        if(!has_spendkey && has_viewkey) {
            m_wallet->generate(path, password, info.address, viewkey, create_address_file);
            LOG_PRINT_L1("Generated new view only wallet from keys");
        }
        if(has_spendkey && !has_viewkey) {
           m_wallet->generate(path, password, spendkey, /* recover */ true, /* non-deterministic */ false, create_address_file);
           setSeedLanguage(language);
           if (!statusOk())
               return false;
           LOG_PRINT_L1("Generated deterministic wallet from spend key with seed language: " + language);
        }
        
    }
    catch (const std::exception& e) {
        setStatusCritical(string(tr("failed to generate new wallet: ")) + e.what());
        return false;
    }
    m_wallet->set_ring_database(get_default_ringdb_path(m_wallet->nettype()));
    return true;
}

bool WalletImpl::createFromJson(const std::string &json_file_path, std::string &pw_out)
{
    clearStatus();
    m_recoveringFromSeed = true;
    m_recoveringFromDevice = false;
    try
    {
        boost::program_options::variables_map vm;
        std::vector<std::string> args{
                "--offline",
                "--kdf-rounds",
                std::to_string(m_kdf_rounds),
            };
        if (nettype() != MAINNET)
            args.emplace_back(nettype() == TESTNET ? "--testnet" : "--stagenet");
        boost::program_options::store(boost::program_options::command_line_parser(args).options([]{
                boost::program_options::options_description options_description{};
                tools::wallet2::init_options(options_description);
                return options_description;
            }()
            ).run(),
            vm);
        auto r = m_wallet->make_from_json(vm, m_wallet->is_unattended(), json_file_path, /* password_promper */ {});
        if (!r.first) {
            setStatusCritical(tr("failed to generate new wallet from json"));
            return false;
        }
        m_wallet = std::move(r.first);
        m_wallet->callback(m_wallet2Callback.get());
        pw_out = std::string(r.second.password().data(), r.second.password().size());
        LOG_PRINT_L1("Generated new wallet from json");
    }
    catch (const std::exception& e) {
        setStatusCritical(string(tr("failed to generate new wallet from json: ")) + e.what());
        return false;
    }
    m_wallet->set_ring_database(get_default_ringdb_path(m_wallet->nettype()));
    return true;
}

bool WalletImpl::recoverFromMultisigSeed(const std::string &path,
                                         const std::string &password,
                                         const std::string &language,
                                         const std::string &multisig_seed,
                                         const std::string seed_pass /* = "" */,
                                         const bool do_create_address_file /* = false */)
{
    clearStatus();
    m_recoveringFromSeed = true;
    m_recoveringFromDevice = false;
    try
    {
        if (seed_pass.empty())
            m_wallet->generate(path, password, multisig_seed, do_create_address_file);
        else
        {
            crypto::secret_key key;
            crypto::cn_slow_hash(seed_pass.data(), seed_pass.size(), (crypto::hash&)key);
            sc_reduce32((unsigned char*)key.data);
            const epee::wipeable_string &msig_keys = m_wallet->decrypt<epee::wipeable_string>(std::string(multisig_seed.data(), multisig_seed.size()), key, true);
            m_wallet->generate(path, password, msig_keys, do_create_address_file);
        }
        setSeedLanguage(language);
        LOG_PRINT_L1("Generated new multisig wallet from multisig seed");
    }
    catch (const std::exception& e) {
        setStatusCritical(string(tr("failed to generate new multisig wallet: ")) + e.what());
        return false;
    }
    m_wallet->set_ring_database(get_default_ringdb_path(m_wallet->nettype()));
    return true;
}

bool WalletImpl::recoverFromDevice(const std::string &path, const std::string &password, const std::string &device_name, const bool create_address_file /* = false */)
{
    clearStatus();
    m_recoveringFromSeed = false;
    m_recoveringFromDevice = true;
    try
    {
        m_wallet->restore(path, password, device_name, create_address_file);
        LOG_PRINT_L1("Generated new wallet from device: " + device_name);
    }
    catch (const std::exception& e) {
        setStatusCritical(string(tr("failed to generate new wallet: ")) + e.what());
        return false;
    }
    return true;
}

bool WalletImpl::createFromPolyseed(const std::string &path, const std::string &password, const std::string &seed,
                                    const std::string &passphrase, bool newWallet, uint64_t restoreHeight, const bool create_address_file /* = false */)
{
    clearStatus();
    m_recoveringFromSeed = !newWallet;
    m_recoveringFromDevice = false;

    polyseed::data polyseed(POLYSEED_MONERO);

    try {
        auto normalized_seed = crypto::ElectrumWords::normalize_mnemonic(seed);
        normalized_seed.push_back('\0');
        auto lang = polyseed.decode(normalized_seed.data());
        m_wallet->set_seed_language(lang.name());
        m_wallet->generate(path, password, polyseed, passphrase, !newWallet, restoreHeight, create_address_file);
    }
    catch (const std::exception &e) {
        setStatusCritical(e.what());
        return false;
    }
    m_wallet->set_ring_database(get_default_ringdb_path(m_wallet->nettype()));
    return true;
}

Wallet::Device WalletImpl::getDeviceType() const
{
    return static_cast<Wallet::Device>(m_wallet->get_device_type());
}

bool WalletImpl::open(const std::string &path, const std::string &password)
{
    clearStatus();
    m_recoveringFromSeed = false;
    m_recoveringFromDevice = false;
    try {
        // TODO: handle "deprecated"
        // Check if wallet cache exists
        bool keys_file_exists;
        bool wallet_file_exists;
        Wallet::walletExists(path, keys_file_exists, wallet_file_exists);
        if(!wallet_file_exists){
            // Rebuilding wallet cache, using refresh height from .keys file
            m_rebuildWalletCache = true;
        }
        m_wallet->set_ring_database(get_default_ringdb_path(m_wallet->nettype()));
        m_wallet->load(path, epee::wipeable_string(password));
    } catch (const std::exception &e) {
        LOG_ERROR("Error opening wallet: " << e.what());
        setStatusCritical(e.what());
    }
    return statusOk();
}

bool WalletImpl::recover(const std::string &path, const std::string &seed)
{
    return recover(path, "", seed);
}

bool WalletImpl::recover(const std::string &path,
                         const std::string &password,
                         const std::string &seed,
                         const std::string &seed_offset/* = {}*/,
                         const std::string &seed_language /* = {} */,
                         const bool create_address_file /* false */)
{
    clearStatus();
    if (seed.empty()) {
        LOG_ERROR("Mnemonic seed is empty");
        setStatusError(tr("Mnemonic seed is empty"));
        return false;
    }

    m_recoveringFromSeed = true;
    m_recoveringFromDevice = false;
    crypto::secret_key recovery_key;
    std::string old_language;
    bool is_polyseed;
    polyseed::data polyseed(POLYSEED_MONERO);
    if (!crypto::ElectrumWords::words_to_bytes_ex(seed, recovery_key, old_language, is_polyseed, polyseed, seed_language)) {
        setStatusError(tr("Mnemonic seed failed verification"));
        return false;
    }
    if (is_polyseed) {
        try {
            const polyseed::language &lang = polyseed::get_lang_by_name(old_language);
            m_wallet->set_seed_language(lang.name());
            m_wallet->generate(path, password, polyseed, seed_offset, true, m_wallet->get_refresh_from_block_height(), create_address_file);
            // Note to callers of this 'recover' method: Having a need to OVERRIDE the refresh height derived
            // from the Polyseed birthday should be an exception, usually you do NOT set the restore height
            // yourself beforehand if a Polyseed gets used.
        }
        catch (const std::exception &e) {
            setStatusCritical(e.what());
            return false;
        }
    }
    else {
        if (!seed_offset.empty())
            recovery_key = cryptonote::decrypt_key(recovery_key, seed_offset);

        if (old_language == crypto::ElectrumWords::old_language_name)
            old_language = Language::English().get_language_name();

        try {
            setSeedLanguage(seed_language.empty() ? old_language : seed_language);
            if (!statusOk())
                return false;
            m_wallet->generate(path, password, recovery_key, /*recover*/ true, /*non_deterministic*/ false, create_address_file);
        } catch (const std::exception &e) {
            setStatusCritical(e.what());
        }
    }
    m_wallet->set_ring_database(get_default_ringdb_path(m_wallet->nettype()));
    return statusOk();
}

bool WalletImpl::close(bool do_store)
{

    bool result = false;
    LOG_PRINT_L1("closing wallet...");
    try {
        if (do_store) {
            // Do not store wallet with invalid status
            // Status Critical refers to errors on opening or creating wallets.
            if (status() != Status_Critical)
            {
                pauseRefresh();
                m_wallet->shutdown();
                boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
                m_wallet->store();
            }
            else
                LOG_ERROR("Status_Critical - not saving wallet");
            LOG_PRINT_L1("wallet::store done");
        }
        LOG_PRINT_L1("Calling wallet::stop...");
        stop();
        LOG_PRINT_L1("wallet::stop done");
        m_wallet->deinit();
        result = true;
        clearStatus();
    } catch (const std::exception &e) {
        setStatusCritical(e.what());
        LOG_ERROR("Error closing wallet: " << e.what());
    }
    return result;
}

std::string WalletImpl::seed(const std::string& seed_offset, const optional<std::string_view> &password /* = {} */)
{
    if (checkBackgroundSync("cannot get seed"))
        return std::string();
    std::optional<std::unique_lock<std::recursive_timed_mutex>> key_encryption_lock{};
    if (checkPasswordForUnlocker(password, key_encryption_lock))
        return std::string();

    epee::wipeable_string seed;
    try
    {
        epee::wipeable_string tmp_pw{};
        if (password)
            tmp_pw = {(*password).data(), (*password).size()};
        tools::wallet_keys_unlocker unlocker(*m_wallet.get(), password ? &tmp_pw : nullptr);
        m_wallet->get_seed(seed, seed_offset, m_wallet->is_polyseed());
    }
    catch (const std::exception &e)
    {
        setStatusError(std::string(tr("failed to get seed: ")) + e.what());
        return std::string();
    }
    return std::string(seed.data(), seed.size()); // TODO
}

bool WalletImpl::getPolyseed(std::string &seed_words, uint64_t &birthday, bool &is_encrypted, const optional<std::string_view> &password /* = {} */)
{
    if (checkBackgroundSync("cannot get polyseed"))
        return false;
    std::optional<std::unique_lock<std::recursive_timed_mutex>> key_encryption_lock{};
    if (checkPasswordForUnlocker(password, key_encryption_lock))
        return false;

    epee::wipeable_string seed_words_epee;
    bool result = false;
    try
    {
        epee::wipeable_string tmp_pw{};
        if (password)
            tmp_pw = {(*password).data(), (*password).size()};
        tools::wallet_keys_unlocker unlocker(*m_wallet.get(), password ? &tmp_pw : nullptr);
        result = m_wallet->get_polyseed(seed_words_epee, birthday, is_encrypted);
    }
    catch (const std::exception &e)
    {
        setStatusError(std::string(tr("failed to get polyseed: ")) + e.what());
        return false;
    }

    seed_words.assign(seed_words_epee.data(), seed_words_epee.size());

    return result;
}

bool WalletImpl::setPolyseed(const std::string_view &polyseed_storage, const optional<std::string_view> &password /* = {} */, bool verify /* = false */)
{
    if (checkBackgroundSync("cannot set polyseed"))
        return false;
    std::optional<std::unique_lock<std::recursive_timed_mutex>> key_encryption_lock{};
    if (checkPasswordForUnlocker(password, key_encryption_lock))
        return false;

    crypto::secret_key polyseed_storage_sk = crypto::null_skey;
    try
    {
        epee::wipeable_string tmp_pw{};
        if (password)
            tmp_pw = {(*password).data(), (*password).size()};
        tools::wallet_keys_unlocker unlocker(*m_wallet.get(), password ? &tmp_pw : nullptr);

        std::string tmp_polyseed_storage = std::string(polyseed_storage.data(), polyseed_storage.size());
        const epee::scope_guard scope_exit_handler([&](){
            memwipe(&tmp_polyseed_storage[0], tmp_polyseed_storage.size());
        });
        if (!epee::string_tools::hex_to_pod(tmp_polyseed_storage, polyseed_storage_sk))
        {
            setStatusError("failed to parse polyseed");
            return false;
        }

        crypto::secret_key ssk_restored = crypto::null_skey;
        polyseed::data polyseed_check(POLYSEED_MONERO);
        polyseed_check.load(polyseed_storage_sk);
        if (verify)
        {
            polyseed_check.keygen(&ssk_restored, sizeof(crypto::secret_key));
            if (ssk_restored != m_wallet->get_account().get_keys().m_spend_secret_key)
                throw runtime_error("restored secret key does not match known secret key");
        }

        m_wallet->get_account().set_polyseed(polyseed_storage_sk);
    }
    catch (const std::exception &e)
    {
        setStatusError(std::string(tr("failed to set polyseed: ")) + e.what());
        return false;
    }
    m_wallet->set_is_polyseed(polyseed_storage_sk != crypto::null_skey);
    return true;
}

std::vector<std::pair<std::string, std::string>> Wallet::getPolyseedLanguages()
{
    std::vector<std::pair<std::string, std::string>> languages;

    auto langs = polyseed::get_langs();
    for (const auto &lang : langs) {
        languages.emplace_back(std::pair<std::string, std::string>(lang.name_en(), lang.name()));
    }

    return languages;
}

bool Wallet::createPolyseed(std::string &seed_words, std::string &err, const std::string &language)
{
    epee::wipeable_string seed_words_epee(seed_words.c_str(), seed_words.size());

    try {
        polyseed::data polyseed(POLYSEED_MONERO);
        const polyseed::language &lang = polyseed::get_lang_by_name(language);
        if (!lang.valid()) {
            throw std::runtime_error("invalid Polyseed language");
        }
        polyseed.create(0, lang);
        polyseed.encode(lang, seed_words_epee);
        seed_words.assign(seed_words_epee.data(), seed_words_epee.size());
    }
    catch (const std::exception &e) {
        err = e.what();
        return false;
    }

    return true;
}

int WalletImpl::status() const
{
    boost::lock_guard<boost::mutex> l(m_statusMutex);
    return m_status;
}

std::string WalletImpl::errorString() const
{
    boost::lock_guard<boost::mutex> l(m_statusMutex);
    return m_errorString;
}

void WalletImpl::statusWithErrorString(int& status, std::string& errorString, int* extendedStatusOut /* = nullptr */) const {
    boost::lock_guard<boost::mutex> l(m_statusMutex);
    status = m_status;
    errorString = m_errorString;
    if (extendedStatusOut)
        *extendedStatusOut = m_extendedStatus;
}

bool WalletImpl::setPassword(const std::string_view &old_password, const std::string_view &new_password)
{
    if (checkBackgroundSync("cannot change password"))
        return false;
    clearStatus();
    if (!verifyPassword(old_password))
        return false;
    try {
        m_wallet->change_password(m_wallet->get_wallet_file(),
                                  epee::wipeable_string(old_password.data(), old_password.size()),
                                  epee::wipeable_string(new_password.data(), new_password.size()));
    } catch (const std::exception &e) {
        setStatusError(e.what());
    }
    return statusOk();
}

bool WalletImpl::setDevicePin(const std::string &pin)
{
    clearStatus();
    try {
        m_wallet->get_account().get_device().set_pin(epee::wipeable_string(pin.data(), pin.size()));
    } catch (const std::exception &e) {
        setStatusError(e.what());
    }
    return statusOk();
}

bool WalletImpl::setDevicePassphrase(const std::string &passphrase)
{
    clearStatus();
    try {
        m_wallet->get_account().get_device().set_passphrase(epee::wipeable_string(passphrase.data(), passphrase.size()));
    } catch (const std::exception &e) {
        setStatusError(e.what());
    }
    return statusOk();
}

std::string WalletImpl::address(uint32_t accountIndex, uint32_t addressIndex) const
{
    const auto ms_status = m_wallet->get_multisig_status();
    if (ms_status.multisig_is_active && !ms_status.is_ready)
        return "";
    return m_wallet->get_subaddress_as_str({accountIndex, addressIndex});
}

std::string WalletImpl::integratedAddress(const std::string &payment_id) const
{
    const auto ms_status = m_wallet->get_multisig_status();
    if (ms_status.multisig_is_active && !ms_status.is_ready)
        return "";
    crypto::hash8 pid;
    if (!tools::wallet2::parse_short_payment_id(payment_id, pid)) {
        return "";
    }
    return m_wallet->get_integrated_address_as_str(pid);
}

std::string WalletImpl::secretViewKey() const
{
    crypto::secret_key viewkey = m_wallet->get_account().get_keys().m_view_secret_key;
    bool available = viewkey != crypto::null_skey;
    if (!available && getDeviceState().key_on_device)
        available = m_wallet->get_account().get_device().get_cached_view_key(viewkey);
    return available ? epee::string_tools::pod_to_hex(unwrap(unwrap(viewkey))) : "";
}

std::string WalletImpl::publicViewKey() const
{
    return epee::string_tools::pod_to_hex(m_wallet->get_account().get_keys().m_account_address.m_view_public_key);
}

std::string WalletImpl::secretSpendKey(const optional<std::string_view> &password /* = {} */, bool verify /* = false */)
{
    if (checkBackgroundSync("cannot get secret spend key"))
        return std::string();
    std::optional<std::unique_lock<std::recursive_timed_mutex>> key_encryption_lock{};
    if (checkPasswordForUnlocker(password, key_encryption_lock))
        return std::string();

    crypto::secret_key ssk = crypto::null_skey;
    try
    {
        epee::wipeable_string tmp_pw{};
        if (password)
            tmp_pw = {(*password).data(), (*password).size()};
        tools::wallet_keys_unlocker unlocker(*m_wallet.get(), password ? &tmp_pw : nullptr);
        ssk = m_wallet->get_account().get_keys().m_spend_secret_key;
        if (verify)
        {
            crypto::public_key pkey;
            if (!crypto::secret_key_to_public_key(ssk, pkey))
            {
                setStatusError(tr("failed to verify key"));
                return std::string();
            }
            if (m_wallet->get_account().get_keys().m_account_address.m_spend_public_key != pkey)
            {
                setStatusError(tr("generated public key from secret key does not match actual public key"));
                return std::string();
            }
        }
    }
    catch (const std::exception &e)
    {
        setStatusError(std::string(tr("failed to get secret spend key: ")) + e.what());
        return std::string();
    }

    return epee::string_tools::pod_to_hex(unwrap(unwrap(ssk)));
}

std::string WalletImpl::publicSpendKey() const
{
    return epee::string_tools::pod_to_hex(m_wallet->get_account().get_keys().m_account_address.m_spend_public_key);
}

std::string WalletImpl::publicMultisigSignerKey() const
{
    try {
        crypto::public_key signer = m_wallet->get_multisig_signer_public_key();
        return epee::string_tools::pod_to_hex(signer);
    } catch (const std::exception&) {
        return "";
    }
}

std::string WalletImpl::path() const
{
    return m_wallet->path();
}

void WalletImpl::stop()
{
    m_wallet->stop();
}

void WalletImpl::shutdown()
{ m_wallet->shutdown(); }

bool WalletImpl::store(const std::string &path,
                       const optional<std::string_view> &password /* = empty optional */)
{
    clearStatus();
    try {
        boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
        if (path.empty()) {
            m_wallet->store();
        } else if (password) {
            if (!verifyPassword(*password))
                return false;
            m_wallet->store_to(path, epee::wipeable_string((*password).data(), (*password).size()));
        } else {
            setStatusError(tr("saving the wallet to a new path requires a password."));
            return false;
        }
    } catch (const std::exception &e) {
        LOG_ERROR("Error saving wallet: " << e.what());
        setStatusError(e.what());
        return false;
    }

    return true;
}

string WalletImpl::filename() const
{
    return m_wallet->get_wallet_file();
}

string WalletImpl::keysFilename() const
{
    return m_wallet->get_keys_file();
}

bool WalletImpl::init(const std::string &daemon_address, uint64_t upper_transaction_size_limit, const std::string &daemon_username, const std::string &daemon_password, const SSLOptions &ssl, bool lightWallet, const std::string &proxy_address)
{
    clearStatus();
    if(daemon_username != "")
        m_daemon_login.emplace(daemon_username, daemon_password);
    else
        m_daemon_login = std::nullopt;
    return doInit(daemon_address, proxy_address, upper_transaction_size_limit, ssl);
}

void WalletImpl::setRingDatabase(const std::string &path)
{
    m_wallet->set_ring_database(path);
}

void WalletImpl::setRecoveringFromSeed(bool recoveringFromSeed)
{
    m_recoveringFromSeed = recoveringFromSeed;
}

void WalletImpl::setRecoveringFromDevice(bool recoveringFromDevice)
{
    m_recoveringFromDevice = recoveringFromDevice;
}

std::vector<Wallet::AccountBalance> WalletImpl::balancesPerAccount(const std::vector<uint32_t> &accountIndices, bool is_strict /* = false */) const
{
    boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
    const auto &bpa = m_wallet->balances_per_account(accountIndices, is_strict);
    std::vector<AccountBalance> balances_out;
    balances_out.reserve(bpa.size());
    for (size_t i = 0; i < bpa.size(); ++i)
        balances_out.push_back({(uint32_t) i, bpa[i].balance, bpa[i].unlocked_balance});
    return balances_out;
}

std::vector<std::map<std::uint32_t, Wallet::SubaddressBalance>> WalletImpl::balancesPerSubaddressAll(bool is_strict /* = false */) const
{
    boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
    const auto &bps = m_wallet->balances_per_subaddress_all(is_strict);
    std::vector<std::map<std::uint32_t, SubaddressBalance>> balances_out;
    balances_out.reserve(bps.size());
    for (size_t major_i = 0; major_i < bps.size(); ++major_i)
    {
        balances_out.push_back({});
        for (const auto &subaddress : bps[major_i])
        {
            std::uint32_t minor_i = subaddress.first;
            const auto &sa = subaddress.second;
            balances_out[major_i][minor_i] = {(uint32_t) major_i,
                                              minor_i,
                                              sa.balance,
                                              sa.unlocked_balance,
                                              sa.blocks_to_unlock,
                                              sa.time_to_unlock,
                                              sa.num_unspent_outputs};
        }
    }
    return balances_out;
}

uint64_t WalletImpl::balance(uint32_t accountIndex, bool is_strict /* = false */) const
{
    boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
    return m_wallet->balance(accountIndex, is_strict);
}

std::map<uint32_t, uint64_t> WalletImpl::balancePerSubaddress(uint32_t accountIndex /* = 0 */, bool is_strict /* = false */) const
{
    boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
    return m_wallet->balance_per_subaddress(accountIndex, is_strict);
}

uint64_t WalletImpl::unlockedBalance(uint32_t accountIndex /* = 0 */,
                                     uint64_t *blocks_to_unlock /* = NULL */,
                                     uint64_t *time_to_unlock /* = NULL */,
                                     bool is_strict /* = false */) const
{
    boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
    return m_wallet->unlocked_balance(accountIndex, is_strict, blocks_to_unlock, time_to_unlock);
}

std::map<uint32_t, std::pair<uint64_t, std::pair<uint64_t, uint64_t>>> WalletImpl::unlockedBalancePerSubaddress(uint32_t accountIndex /* = 0 */, bool is_strict /* = false */) const
{
    boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
    return m_wallet->unlocked_balance_per_subaddress(accountIndex, is_strict);
}

uint64_t WalletImpl::blockChainHeight() const
{
    return m_wallet->get_blockchain_current_height();
}
uint64_t WalletImpl::approximateBlockChainHeight() const
{
    return m_wallet->get_approximate_blockchain_height();
}

uint64_t WalletImpl::estimateBlockChainHeight(std::uint64_t timestamp /* = 0 */) const
{
    return m_wallet->estimate_blockchain_height(timestamp);
}

uint64_t WalletImpl::daemonBlockChainHeight() const
{
    if (!m_is_connected)
        return 0;
    std::string err;
    uint64_t result = m_wallet->get_daemon_blockchain_height(err);
    if (!err.empty()) {
        LOG_ERROR(__FUNCTION__ << ": " << err);
        result = 0;
        setStatusError(err);
    } else {
        clearStatus();
    }
    return result;
}

uint64_t WalletImpl::daemonBlockChainTargetHeight() const
{
    if (!m_is_connected)
        return 0;
    std::string err;
    uint64_t result = m_wallet->get_daemon_blockchain_target_height(err);
    if (!err.empty()) {
        LOG_ERROR(__FUNCTION__ << ": " << err);
        result = 0;
        setStatusError(err);
    } else {
        clearStatus();
    }
    // Target height can be 0 when daemon is synced. Use blockchain height instead. 
    if(result == 0)
        result = daemonBlockChainHeight();
    return result;
}

bool WalletImpl::daemonSynced() const
{   
    if(connected() == Wallet::ConnectionStatus_Disconnected)
        return false;
    uint64_t blockChainHeight = daemonBlockChainHeight();
    return (blockChainHeight >= daemonBlockChainTargetHeight() && blockChainHeight > 1);
}

bool WalletImpl::synchronized() const
{
    return m_synchronized;
}

bool WalletImpl::refresh(std::uint64_t start_height /* = 0 */,
                         bool check_pool /* = true */,
                         bool try_incremental /* = true */,
                         std::uint64_t max_blocks /* = std::numeric_limits<uint64_t>::max() */,
                         bool skip_refresh_if_daemon_not_synced /* = true */,
                         std::uint64_t *blocks_fetched_out /* = nullptr */,
                         bool *received_money_out /* = nullptr */)
{
    clearStatus();
    bool did_error_occur;
    doRefresh(start_height, check_pool, try_incremental, max_blocks, skip_refresh_if_daemon_not_synced, &did_error_occur, blocks_fetched_out, received_money_out);
    return !did_error_occur;
}

void WalletImpl::refreshAsync()
{
    LOG_PRINT_L3(__FUNCTION__ << ": Refreshing asynchronously..");
    clearStatus();
    m_refreshCV.notify_one();
}

bool WalletImpl::rescanBlockchain(bool do_hard_rescan /* = false */, bool do_keep_key_images /* = false */, bool do_skip_refresh /* = false */)
{
    if (checkBackgroundSync("cannot rescan blockchain"))
        return false;
    clearStatus();
    if (do_hard_rescan && do_keep_key_images)
    {
        setStatusError("cannot keep key images on hard rescan");
        return false;
    }
    std::uint8_t refresh_options = RescanFlags::Rescan;
    if (do_hard_rescan)
        refresh_options |= RescanFlags::HardRescan;
    if (do_keep_key_images)
        refresh_options |= RescanFlags::KeepKeyImages;
    m_refreshRescanOptions.store(refresh_options);
    if (!do_skip_refresh)
        doRefresh();
    return statusOk();
}

void WalletImpl::rescanBlockchainAsync(bool do_hard_rescan /* = false */, bool do_keep_key_images /* = false */)
{
    if (checkBackgroundSync("cannot rescan blockchain"))
        return;
    if (do_hard_rescan && do_keep_key_images)
    {
        setStatusError("cannot keep key images on hard rescan");
        return;
    }
    std::uint8_t refresh_options = RescanFlags::Rescan;
    if (do_hard_rescan)
        refresh_options |= RescanFlags::HardRescan;
    if (do_keep_key_images)
        refresh_options |= RescanFlags::KeepKeyImages;
    m_refreshRescanOptions.store(refresh_options);
    refreshAsync();
}

void WalletImpl::setAutoRefreshInterval(int millis)
{
    if (millis > MAX_REFRESH_INTERVAL_MILLIS) {
        LOG_ERROR(__FUNCTION__<< ": invalid refresh interval " << millis
                  << " ms, maximum allowed is " << MAX_REFRESH_INTERVAL_MILLIS << " ms");
        m_refreshIntervalMillis = MAX_REFRESH_INTERVAL_MILLIS;
    } else {
        m_refreshIntervalMillis = millis;
    }
}

int WalletImpl::autoRefreshInterval() const
{
    return m_refreshIntervalMillis;
}

UnsignedTransaction *WalletImpl::loadUnsignedTx(const std::string &unsigned_filename) {
  clearStatus();
  UnsignedTransactionImpl * transaction = new UnsignedTransactionImpl(*this);
  boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
  if (checkBackgroundSync("cannot load tx") || !m_wallet->load_unsigned_tx(unsigned_filename, transaction->m_unsigned_tx_set)){
    setStatusError(tr("Failed to load unsigned transactions"));
    transaction->m_status = UnsignedTransaction::Status::Status_Error;
    transaction->m_errorString = errorString();

    return transaction;
  }
  
  // Check tx data and construct confirmation message
  std::string extra_message;
  if (!std::get<2>(transaction->m_unsigned_tx_set.transfers).empty())
    extra_message = (boost::format("%u outputs to import. ") % (unsigned)std::get<2>(transaction->m_unsigned_tx_set.transfers).size()).str();
  if (!transaction->checkLoadedTx([&transaction](){return transaction->m_unsigned_tx_set.txes.size();}, [&transaction](size_t n)->const tools::wallet2::tx_construction_data&{return transaction->m_unsigned_tx_set.txes[n];}, extra_message))
    setStatus(transaction->status(), transaction->errorString());
    
  return transaction;
}

UnsignedTransaction *WalletImpl::loadUnsignedTxFromStr(const std::string &unsigned_tx_str)
{
    clearStatus();
    std::unique_ptr<UnsignedTransactionImpl> transaction(new UnsignedTransactionImpl(*this));
    boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
    if (checkBackgroundSync("cannot load tx") || !m_wallet->parse_unsigned_tx_from_str(unsigned_tx_str, transaction->m_unsigned_tx_set))
    {
        setStatusError(tr("Failed to load unsigned transaction"));
        transaction->m_status = UnsignedTransaction::Status::Status_Error;
        transaction->m_errorString = errorString();

        return transaction.release();
    }

    // Check tx data and construct confirmation message
    std::string extra_message;
    if (!std::get<2>(transaction->m_unsigned_tx_set.transfers).empty())
        extra_message = (boost::format("%u outputs to import. ") % (unsigned)std::get<2>(transaction->m_unsigned_tx_set.transfers).size()).str();
    if (!transaction->checkLoadedTx([&transaction](){return transaction->m_unsigned_tx_set.txes.size();}, [&transaction](size_t n)->const tools::wallet2::tx_construction_data&{return transaction->m_unsigned_tx_set.txes[n];}, extra_message))
      setStatus(transaction->status(), transaction->errorString());

    return transaction.release();
}

bool WalletImpl::submitTransaction(const string &fileName) {
  clearStatus();
  if (checkBackgroundSync("cannot submit tx"))
    return false;
  std::unique_ptr<PendingTransactionImpl> transaction(new PendingTransactionImpl(*this));
  boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);

  bool r = m_wallet->load_tx(fileName, transaction->m_pending_tx);
  if (!r) {
    setStatusError(tr("Failed to load transaction from file"));
    return false;
  }

  if(!transaction->commit()) {
    setStatusError(transaction->m_errorString);
    return false;
  }

  return true;
}

bool WalletImpl::exportKeyImages(const string &filename, bool all) 
{
  if (watchOnly())
  {
    setStatusError(tr("Wallet is view only"));
    return false;
  }
  if (checkBackgroundSync("cannot export key images"))
    return false;
  
  try
  {
    boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
    if (!m_wallet->export_key_images(filename, all))
    {
      setStatusError(tr("failed to save file ") + filename);
      return false;
    }
  }
  catch (const std::exception &e)
  {
    LOG_ERROR("Error exporting key images: " << e.what());
    setStatusError(e.what());
    return false;
  }
  return true;
}

std::string WalletImpl::exportKeyImagesAsString(bool all /* = false */)
{
    clearStatus();
    if (watchOnly())
    {
        setStatusError(tr("Wallet is view only"));
        return "";
    }
    if (checkBackgroundSync("cannot export key images"))
        return "";

    try
    {
        boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
        return m_wallet->export_key_images_to_str(all);
    }
    catch (const std::exception &e)
    {
        LOG_ERROR("Error exporting key images: " << e.what());
        setStatusError(e.what());
        return "";
    }
    return "";
}

void WalletImpl::exportKeyImages(bool all, std::uint64_t &offset_out, std::vector<std::pair<std::string, std::string>> &key_images_and_signatures_out)
{
    clearStatus();
    if (watchOnly())
    {
        setStatusError(tr("Wallet is view only"));
        return;
    }
    if (checkBackgroundSync("cannot export key images"))
        return;

    try
    {
        boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
        auto ski = m_wallet->export_key_images(all);
        offset_out = ski.first;
        key_images_and_signatures_out.resize(ski.second.size());
        for (size_t i = 0; i < ski.second.size(); ++i)
        {
            key_images_and_signatures_out[i].first = epee::string_tools::pod_to_hex(ski.second[i].first);
            key_images_and_signatures_out[i].second = epee::string_tools::pod_to_hex(ski.second[i].second);
        }
    }
    catch (const std::exception &e)
    {
        LOG_ERROR("Error exporting key images: " << e.what());
        setStatusError(e.what());
    }
}

bool WalletImpl::importKeyImages(const std::string &filename, std::uint64_t *spent_out /* = nullptr */, std::uint64_t *unspent_out /* = nullptr */, std::uint64_t *import_height /* = nullptr */)
{
  if (checkBackgroundSync("cannot import key images"))
    return false;
  if (!trustedDaemon()) {
    setStatusError(tr("Key images can only be imported with a trusted daemon"));
    return false;
  }
  try
  {
    boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
    uint64_t spent = 0, unspent = 0, height;
    if (!spent_out)
        spent_out = &spent;
    if (!unspent_out)
        unspent_out = &unspent;
    if (!import_height)
        import_height = &height;
    *import_height = m_wallet->import_key_images(filename, *spent_out, *unspent_out);
    LOG_PRINT_L2("Signed key images imported to height " << *import_height << ", "
        << print_money(*spent_out) << " spent, " << print_money(*unspent_out) << " unspent");
  }
  catch (const std::exception &e)
  {
    LOG_ERROR("Error exporting key images: " << e.what());
    setStatusError(string(tr("Failed to import key images: ")) + e.what());
    return false;
  }

  return true;
}

bool WalletImpl::importKeyImagesFromStr(const std::string &data)
{
    clearStatus();
    if (checkBackgroundSync("cannot import key images"))
        return false;
    if (!trustedDaemon()) {
        setStatusError(tr("Key images can only be imported with a trusted daemon"));
        return false;
    }
    try
    {
        boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
        uint64_t spent = 0, unspent = 0;
        uint64_t height = m_wallet->import_key_images_from_str(data, spent, unspent);
        LOG_PRINT_L2("Signed key images imported to height " << height << ", "
                << print_money(spent) << " spent, " << print_money(unspent) << " unspent");
    }
    catch (const std::exception &e)
    {
        LOG_ERROR("Error importing key images: " << e.what());
        setStatusError(string(tr("Failed to import key images: ")) + e.what());
        return false;
    }

    return true;
}

bool WalletImpl::exportOutputs(const string &filename, bool all)
{
    if (checkBackgroundSync("cannot export outputs"))
        return false;
    if (m_wallet->key_on_device())
    {
        setStatusError(string(tr("Not supported on HW wallets.")) + filename);
        return false;
    }

    try
    {
        boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
        std::string data = m_wallet->export_outputs_to_str(all);
        bool r = m_wallet->save_to_file(filename, data);
        if (!r)
        {
            LOG_ERROR("Failed to save file " << filename);
            setStatusError(string(tr("Failed to save file: ")) + filename);
            return false;
        }
    }
    catch (const std::exception &e)
    {
        LOG_ERROR("Error exporting outputs: " << e.what());
        setStatusError(string(tr("Error exporting outputs: ")) + e.what());
        return false;
    }

    LOG_PRINT_L2("Outputs exported to " << filename);
    return true;
}

bool WalletImpl::importOutputs(const string &filename)
{
    if (checkBackgroundSync("cannot import outputs"))
        return false;
    if (m_wallet->key_on_device())
    {
        setStatusError(string(tr("Not supported on HW wallets.")) + filename);
        return false;
    }

    std::string data;
    bool r = m_wallet->load_from_file(filename, data);
    if (!r)
    {
        LOG_ERROR("Failed to read file: " << filename);
        setStatusError(string(tr("Failed to read file: ")) + filename);
        return false;
    }

    try
    {
        boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
        size_t n_outputs = m_wallet->import_outputs_from_str(data);
        if (!statusOk())
            throw runtime_error(errorString());
        LOG_PRINT_L2(std::to_string(n_outputs) << " outputs imported");
    }
    catch (const std::exception &e)
    {
        LOG_ERROR("Failed to import outputs: " << e.what());
        setStatusError(string(tr("Failed to import outputs: ")) + e.what());
        return false;
    }

    return true;
}

bool WalletImpl::scanTransactions(const std::vector<std::string> &txids, bool *wont_reprocess_recent_txs_via_untrusted_daemon /* = nullptr */ )
{
    if (checkBackgroundSync("cannot scan transactions"))
        return false;
    if (txids.empty())
    {
        setStatusError(string(tr("Failed to scan transactions: no transaction ids provided.")));
        return false;
    }

    // Parse and dedup args
    std::unordered_set<crypto::hash> txids_u;
    for (const auto &s : txids)
    {
        crypto::hash txid;
        if (!epee::string_tools::hex_to_pod(s, txid))
        {
            setStatusError(string(tr("Invalid txid specified: ")) + s);
            return false;
        }
        txids_u.insert(txid);
    }

    try
    {
        boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
        m_wallet->scan_tx(txids_u);
    }
    catch (const tools::error::wont_reprocess_recent_txs_via_untrusted_daemon &e)
    {
        if (wont_reprocess_recent_txs_via_untrusted_daemon)
            *wont_reprocess_recent_txs_via_untrusted_daemon = true;
        setStatusError(e.what());
        return false;
    }
    catch (const std::exception &e)
    {
        LOG_ERROR("Failed to scan transaction: " << e.what());
        setStatusError(string(tr("Failed to scan transaction: ")) + e.what());
        return false;
    }

    return true;
}

bool WalletImpl::setupBackgroundSync(const Wallet::BackgroundSyncType background_sync_type, const std::string &wallet_password, const optional<std::string> &background_cache_password)
{
    try
    {
        PRE_VALIDATE_BACKGROUND_SYNC();

        tools::wallet2::BackgroundSyncType bgs_type;
        switch (background_sync_type)
        {
            case Wallet::BackgroundSync_Off: bgs_type = tools::wallet2::BackgroundSyncOff; break;
            case Wallet::BackgroundSync_ReusePassword: bgs_type = tools::wallet2::BackgroundSyncReusePassword; break;
            case Wallet::BackgroundSync_CustomPassword: bgs_type = tools::wallet2::BackgroundSyncCustomPassword; break;
            default: setStatusError(tr("Unknown background sync type")); return false;
        }

        boost::optional<epee::wipeable_string> bgc_password = background_cache_password
            ? boost::optional<epee::wipeable_string>(*background_cache_password)
            : boost::none;

        LOCK_REFRESH();
        m_wallet->setup_background_sync(bgs_type, wallet_password, bgc_password);
    }
    catch (const std::exception &e)
    {
        LOG_ERROR("Failed to setup background sync: " << e.what());
        setStatusError(string(tr("Failed to setup background sync: ")) + e.what());
        return false;
    }
    return true;
}

Wallet::BackgroundSyncType WalletImpl::getBackgroundSyncType() const
{
    switch (m_wallet->background_sync_type())
    {
        case tools::wallet2::BackgroundSyncOff: return Wallet::BackgroundSync_Off;
        case tools::wallet2::BackgroundSyncReusePassword: return Wallet::BackgroundSync_ReusePassword;
        case tools::wallet2::BackgroundSyncCustomPassword: return Wallet::BackgroundSync_CustomPassword;
        default: setStatusError(tr("Unknown background sync type")); return Wallet::BackgroundSync_Off;
    }
}

bool WalletImpl::startBackgroundSync()
{
    try
    {
        PRE_VALIDATE_BACKGROUND_SYNC();
        LOCK_REFRESH();
        m_wallet->start_background_sync();
    }
    catch (const std::exception &e)
    {
        LOG_ERROR("Failed to start background sync: " << e.what());
        setStatusError(string(tr("Failed to start background sync: ")) + e.what());
        return false;
    }
    return true;
}

bool WalletImpl::stopBackgroundSync(const std::string &wallet_password, const std::string_view *spend_secret_key /* = nullptr */)
{
    try
    {
        PRE_VALIDATE_BACKGROUND_SYNC();
        LOCK_REFRESH();
        crypto::secret_key spendkey = crypto::null_skey;
        if (spend_secret_key) {
            std::string tmp_spend_key = std::string(spend_secret_key->data(), spend_secret_key->size());
            const epee::scope_guard ssk_scope_exit_handler([&](){
                memwipe(&tmp_spend_key[0], tmp_spend_key.size());
            });
            if(!epee::string_tools::hex_to_pod(tmp_spend_key, spendkey))
            {
                setStatusError(tr("failed to parse secret spend key"));
                return false;
            }
        }
        m_wallet->stop_background_sync(epee::wipeable_string(wallet_password), spendkey);
    }
    catch (const std::exception &e)
    {
        LOG_ERROR("Failed to stop background sync: " << e.what());
        setStatusError(string(tr("Failed to stop background sync: ")) + e.what());
        return false;
    }
    return true;
}

void WalletImpl::addSubaddressAccount(const std::string& label)
{
    if (checkBackgroundSync("cannot add account"))
        return;
    try
    {
        m_wallet->add_subaddress_account(label);
    }
    catch (const std::exception &e)
    {
        LOG_ERROR("Error adding subaddress account: " << e.what());
        setStatusError(string(tr("Failed to add subaddress account: ")) + e.what());
    }
}
size_t WalletImpl::numSubaddressAccounts() const
{
    return m_wallet->get_num_subaddress_accounts();
}
size_t WalletImpl::numSubaddresses(uint32_t accountIndex) const
{
    return m_wallet->get_num_subaddresses(accountIndex);
}
void WalletImpl::addSubaddress(uint32_t accountIndex, const std::string& label)
{
    if (checkBackgroundSync("cannot add subaddress"))
        return;
    try
    {
        m_wallet->add_subaddress(accountIndex, label);
    }
    catch (const tools::error::account_index_outofbound &e)
    {
        LOG_ERROR("Error adding subaddress: " << e.what());
        int extended_error = ExtendedStatus_AccountIndexOutOfBounds;
        setStatusError(string(tr("Failed to add subaddress: ")) + e.what(), &extended_error);
    }
    catch (const std::exception &e)
    {
        LOG_ERROR("Error adding subaddress: " << e.what());
        setStatusError(string(tr("Failed to add subaddress: ")) + e.what());
    }
}
std::string WalletImpl::getSubaddressLabel(uint32_t accountIndex, uint32_t addressIndex) const
{
    if (checkBackgroundSync("cannot get subaddress label"))
        return "";
    try
    {
        return m_wallet->get_subaddress_label({accountIndex, addressIndex});
    }
    catch (const std::exception &e)
    {
        LOG_ERROR("Error getting subaddress label: " << e.what());
        setStatusError(string(tr("Failed to get subaddress label: ")) + e.what());
        return "";
    }
}
void WalletImpl::setSubaddressLabel(uint32_t accountIndex, uint32_t addressIndex, const std::string &label)
{
    if (checkBackgroundSync("cannot set subaddress label"))
        return;
    try
    {
        return m_wallet->set_subaddress_label({accountIndex, addressIndex}, label);
    }
    catch (const std::exception &e)
    {
        LOG_ERROR("Error setting subaddress label: " << e.what());
        setStatusError(string(tr("Failed to set subaddress label: ")) + e.what());
    }
}

MultisigState WalletImpl::multisig() const {
    MultisigState state;
    if (checkBackgroundSync("cannot use multisig"))
        return state;

    const multisig::multisig_account_status ms_status{m_wallet->get_multisig_status()};

    state.isMultisig = ms_status.multisig_is_active;
    state.kexIsDone = ms_status.kex_is_done;
    state.isReady = ms_status.is_ready;
    state.threshold = ms_status.threshold;
    state.total = ms_status.total;

    return state;
}

string WalletImpl::getMultisigInfo() const {
    if (checkBackgroundSync("cannot use multisig"))
        return string();
    try {
        clearStatus();
        return m_wallet->get_multisig_first_kex_msg();
    } catch (const exception& e) {
        LOG_ERROR("Error on generating multisig info: " << e.what());
        setStatusError(string(tr("Failed to get multisig info: ")) + e.what());
    }

    return string();
}

string WalletImpl::makeMultisig(const vector<string>& info, const uint32_t threshold, const std::string_view &password) {
    if (!filename().empty() && !verifyPassword(password))
        return string();
    if (checkBackgroundSync("cannot make multisig"))
        return string();
    try {
        clearStatus();

        if (multisig().isMultisig) {
            throw runtime_error("Wallet is already multisig");
        }

        return m_wallet->make_multisig(epee::wipeable_string(password.data(), password.size()), info, threshold);
    } catch (const exception& e) {
        LOG_ERROR("Error on making multisig wallet: " << e.what());
        setStatusError(string(tr("Failed to make multisig: ")) + e.what());
    }

    return string();
}

string WalletImpl::makeMultisigNofNFastNoninteractive(const vector<string>& info, const std::string_view &password) {
    if (!filename().empty() && !verifyPassword(password))
        return string();
    if (checkBackgroundSync("cannot make multisig"))
        return string();
    try {
        clearStatus();

        if (m_wallet->get_multisig_status().multisig_is_active) {
            throw runtime_error("Wallet is already multisig");
        }

        return m_wallet->multisig_nofn_fast_noninteractive_setup(epee::wipeable_string(password.data(), password.size()), info);
    } catch (const exception& e) {
        LOG_ERROR("Error on making N-of-N multisig wallet (fast setup): " << e.what());
        setStatusError(string(tr("Failed to make multisig: ")) + e.what());
    }

    return string();
}

std::string WalletImpl::exchangeMultisigKeys(const std::vector<std::string> &info, const std::string_view &password, const bool force_update_use_with_caution /*= false*/) {
    if (!filename().empty() && !verifyPassword(password))
        return string();
    try {
        clearStatus();
        checkMultisigWalletNotReady(m_wallet);

        return m_wallet->exchange_multisig_keys(epee::wipeable_string(password.data(), password.size()), info, force_update_use_with_caution);
    } catch (const exception& e) {
        LOG_ERROR("Error on exchanging multisig keys: " << e.what());
        setStatusError(string(tr("Failed to exchange multisig keys: ")) + e.what());
    }

    return string();
}

std::string WalletImpl::getMultisigKeyExchangeBooster(const std::vector<std::string> &info,
    const std::uint32_t threshold,
    const std::uint32_t num_signers,
    const std::string_view &password) {
    try {
        clearStatus();

        return m_wallet->get_multisig_key_exchange_booster(epee::wipeable_string(password.data(), password.size()), info, threshold, num_signers);
    } catch (const exception& e) {
        LOG_ERROR("Error on boosting multisig key exchange: " << e.what());
        setStatusError(string(tr("Failed to boost multisig key exchange: ")) + e.what());
    }

    return string();
}

bool WalletImpl::exportMultisigImages(string& images) {
    try {
        clearStatus();
        checkMultisigWalletReady(m_wallet);

        boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
        auto blob = m_wallet->export_multisig();
        images = epee::string_tools::buff_to_hex_nodelimer(blob);
        return true;
    } catch (const exception& e) {
        LOG_ERROR("Error on exporting multisig images: " << e.what());
        setStatusError(string(tr("Failed to export multisig images: ")) + e.what());
    }

    return false;
}

size_t WalletImpl::importMultisigImages(const vector<string>& images) {
    try {
        clearStatus();
        checkMultisigWalletReady(m_wallet);

        boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
        std::vector<std::string> blobs;
        blobs.reserve(images.size());

        for (const auto& image: images) {
            std::string blob;
            if (!epee::string_tools::parse_hexstr_to_binbuff(image, blob)) {
                LOG_ERROR("Failed to parse imported multisig images");
                setStatusError(tr("Failed to parse imported multisig images"));
                return 0;
            }

            blobs.emplace_back(std::move(blob));
        }

        return m_wallet->import_multisig(blobs);
    } catch (const exception& e) {
        LOG_ERROR("Error on importing multisig images: " << e.what());
        setStatusError(string(tr("Failed to import multisig images: ")) + e.what());
    }

    return 0;
}

bool WalletImpl::hasMultisigPartialKeyImages() const {
    try {
        clearStatus();
        checkMultisigWalletReady(m_wallet);

        boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
        return m_wallet->has_multisig_partial_key_images();
    } catch (const exception& e) {
        LOG_ERROR("Error on checking for partial multisig key images: " << e.what());
        setStatusError(string(tr("Failed to check for partial multisig key images: ")) + e.what());
    }

    return false;
}

PendingTransaction* WalletImpl::restoreMultisigTransaction(const string& signData, bool ask_for_confirmation /* = false */) {
    try {
        clearStatus();
        checkMultisigWalletReady(m_wallet);

        string binary;
        if (!epee::string_tools::parse_hexstr_to_binbuff(signData, binary)) {
            throw runtime_error("Failed to deserialize multisig transaction");
        }

        tools::wallet2::multisig_tx_set txSet;
        boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
        if (!m_wallet->load_multisig_tx(binary, txSet, {}, ask_for_confirmation)) {
          throw runtime_error("couldn't parse multisig transaction data");
        }

        std::unique_ptr<PendingTransactionImpl> ptx(new PendingTransactionImpl(*this, /* needs_finish_loading */ true));
        ptx->m_pending_tx = txSet.m_ptx;
        ptx->m_signers = txSet.m_signers;

        // Check tx data and construct confirmation message
        if (ask_for_confirmation) {
            std::string extra_message;
            if (!ptx->checkLoadedTx([&ptx](){return ptx->txCount();}, [&ptx](size_t n)->const tools::wallet2::tx_construction_data&{return ptx->m_pending_tx[n].construction_data;}, extra_message))
                setStatus(ptx->status(), ptx->errorString());
        }
        // skip user confirmation - sanity check and add tx keys and additional tx keys
        else if (!ptx->finishRestoringMultisigTransaction())
            setStatusError(tr("failed sanity check for adding tx keys"));

        return ptx.release();
    } catch (exception& e) {
        LOG_ERROR("Error on restoring multisig transaction: " << e.what());
        setStatusError(string(tr("Failed to restore multisig transaction: ")) + e.what());
    }

    return nullptr;
}

// TODO:
// 1 - properly handle payment id (add another method with explicit 'payment_id' param)
// 2 - check / design how "Transaction" can be single interface
// (instead of few different data structures within wallet2 implementation:
//    - pending_tx;
//    - transfer_details;
//    - payment_details;
//    - unconfirmed_transfer_details;
//    - confirmed_transfer_details)

PendingTransaction *WalletImpl::createTransactionMultDest(const std::vector<string> &dst_addr, const string &payment_id, optional<std::vector<uint64_t>> amount, uint32_t mixin_count, PendingTransaction::Priority priority, uint32_t subaddr_account, std::set<uint32_t> subaddr_indices /* = {} */, std::set<uint32_t> subtract_fee_from_outputs /* = {} */, const std::string key_image /* = "" */, const size_t outputs /* = 1 */, const std::uint64_t below /* = 0 */)

{
    clearStatus();
    // Pause refresh thread while creating transaction
    bool was_refresh_enabled = m_refreshEnabled;
    pauseRefresh();
      
    cryptonote::address_parse_info info{};

    const auto adjusted_priority = m_wallet->adjust_priority(static_cast<uint32_t>(priority));

    PendingTransactionImpl * transaction = new PendingTransactionImpl(*this);

    do {
        if (checkBackgroundSync("cannot create transactions"))
            break;

        std::vector<uint8_t> extra;
        std::string extra_nonce;
        vector<cryptonote::tx_destination_entry> dsts;
        if (dst_addr.empty()) {
            setStatusError(tr("Destination address required"));
            break;
        }
        if (!amount && dst_addr.size() > 1) {
            setStatusError(tr("Sending all requires one destination address"));
            break;
        }
        if (amount && (dst_addr.size() != (*amount).size())) {
            setStatusError(tr("Destinations and amounts are unequal"));
            break;
        }
        if (!payment_id.empty()) {
            setStatusError(tr("Standalone payment IDs are obsolete. Use subaddresses or integrated addresses instead"));
            break;
        }
        bool error = false;
        for (size_t i = 0; i < dst_addr.size() && !error; i++) {
            if(!cryptonote::get_account_address_from_str(info, m_wallet->nettype(), dst_addr[i])) {
                // TODO: copy-paste 'if treating as an address fails, try as url' from simplewallet.cpp:1982
                setStatusError(tr("Invalid destination address"));
                error = true;
                break;
            }
            if (info.has_payment_id) {
                if (!extra_nonce.empty()) {
                    setStatusError(tr("a single transaction cannot use more than one payment id"));
                    error = true;
                    break;
                }
                set_encrypted_payment_id_to_tx_extra_nonce(extra_nonce, info.payment_id);
            }

            if (amount) {
                cryptonote::tx_destination_entry de;
                de.original = dst_addr[i];
                de.addr = info.address;
                de.amount = (*amount)[i];
                de.is_subaddress = info.is_subaddress;
                de.is_integrated = info.has_payment_id;
                dsts.push_back(de);
            } else {
                if (subaddr_indices.empty()) {
                    for (uint32_t index = 0; index < numSubaddresses(subaddr_account); ++index)
                        subaddr_indices.insert(index);
                }
            }
        }
        if (error) {
            break;
        }
        if (!extra_nonce.empty() && !add_extra_nonce_to_tx_extra(extra, extra_nonce)) {
            setStatusError(tr("failed to set up payment id, though it was decoded correctly"));
            break;
        }
        try {
            size_t fake_outs_count = mixin_count > 0 ? mixin_count : defaultMixin();
            fake_outs_count = m_wallet->adjust_mixin(mixin_count);

            boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);

            if (amount) {
                transaction->m_pending_tx = m_wallet->create_transactions_2(dsts, fake_outs_count,
                                                                            adjusted_priority,
                                                                            extra, subaddr_account, subaddr_indices, subtract_fee_from_outputs);
            }
            else if (!key_image.empty()) { // sweep_single
                crypto::key_image ki;
                if (!epee::string_tools::hex_to_pod(key_image, ki))
                {
                    setStatusError(tr("Failed to parse key image"));
                    break;
                }
                transaction->m_pending_tx = m_wallet->create_transactions_single(ki,
                                                                                 info.address,
                                                                                 info.is_subaddress,
                                                                                 outputs,
                                                                                 fake_outs_count,
                                                                                 adjusted_priority,
                                                                                 extra);
            }
            else { // sweep_account, sweep_all, sweep_below
                transaction->m_pending_tx = m_wallet->create_transactions_all(below, info.address, info.is_subaddress, outputs, fake_outs_count,
                                                                              adjusted_priority,
                                                                              extra, subaddr_account, subaddr_indices);
            }
            pendingTxPostProcess(transaction);

            if (multisig().isMultisig) {
                auto tx_set = m_wallet->make_multisig_tx_set(transaction->m_pending_tx);
                transaction->m_pending_tx = tx_set.m_ptx;
                transaction->m_signers = tx_set.m_signers;
            }
        } catch (const tools::error::daemon_busy&) {
            int extended_error = ExtendedStatus_DaemonIsBusy;
            setStatusError(tr("daemon is busy. Please try again later."), &extended_error);
        } catch (const tools::error::no_connection_to_daemon&) {
            int extended_error = ExtendedStatus_NoDaemonConnection;
            setStatusError(tr("no connection to daemon. Please make sure daemon is running."), &extended_error);
        } catch (const tools::error::wallet_rpc_error& e) {
            setStatusError(tr("RPC error: ") +  e.to_string());
        } catch (const tools::error::get_outs_error &e) {
            setStatusError((boost::format(tr("failed to get outputs to mix: %s")) % e.what()).str());
        } catch (const tools::error::not_enough_unlocked_money& e) {
            int extended_error = ExtendedStatus_NotEnoughUnlockedMoney;
            if (!amount)
                setStatusError(tr("insufficient unlocked funds to cover the transaction fee"), &extended_error);
            else
                setStatusError((boost::format(tr("insufficient unlocked funds to send %s plus the transaction fee (available %s)")) %
                                print_money(e.tx_amount()) % print_money(e.available())).str(), &extended_error);
        } catch (const tools::error::not_enough_money& e) {
            int extended_error = ExtendedStatus_NotEnoughMoney;
            setStatusError((boost::format(tr("insufficient funds to send %s plus the transaction fee (balance %s)")) %
                            print_money(e.tx_amount()) % print_money(e.available())).str(), &extended_error);
        } catch (const tools::error::tx_not_possible& e) {
            std::ostringstream writer;

            writer << boost::format(tr("not enough money to transfer, available only %s, transaction amount %s = %s + %s (fee)")) %
                      print_money(e.available()) %
                      print_money(e.tx_amount() + e.fee())  %
                      print_money(e.tx_amount()) %
                      print_money(e.fee());
            int extended_error = ExtendedStatus_TxNotPossible;
            setStatusError(writer.str(), &extended_error);
        } catch (const tools::error::not_enough_outs_to_mix& e) {
            std::ostringstream writer;
            writer << tr("not enough outputs for specified ring size") << " = " << (e.mixin_count() + 1) << ":";
            for (const std::pair<uint64_t, uint64_t> outs_for_amount : e.scanty_outs()) {
                writer << "\n" << tr("output amount") << " = " << print_money(outs_for_amount.first) << ", " << tr("found outputs to use") << " = " << outs_for_amount.second;
            }
            writer << "\n" << tr("Please sweep unmixable outputs.");
            int extended_error = ExtendedStatus_NotEnoughOutsToMix;
            setStatusError(writer.str(), &extended_error);
        } catch (const tools::error::tx_not_constructed&) {
            setStatusError(tr("transaction was not constructed"));
        } catch (const tools::error::tx_rejected& e) {
            std::ostringstream writer;
            writer << (boost::format(tr("transaction %s was rejected by daemon with status: ")) % get_transaction_hash(e.tx())) <<  e.status();
            setStatusError(writer.str());
        } catch (const tools::error::tx_sum_overflow& e) {
            setStatusError(e.what());
        } catch (const tools::error::zero_amount&) {
            int extended_error = ExtendedStatus_ZeroAmount;
            setStatusError(tr("destination amount is zero"), &extended_error);
        } catch (const tools::error::zero_destination&) {
            int extended_error = ExtendedStatus_ZeroDestination;
            setStatusError(tr("transaction has no destination"), &extended_error);
        } catch (const tools::error::tx_too_big& e) {
            setStatusError(tr("failed to find a suitable way to split transactions"));
        } catch (const tools::error::transfer_error& e) {
            setStatusError(string(tr("unknown transfer error: ")) + e.what());
        } catch (const tools::error::wallet_internal_error& e) {
            setStatusError(string(tr("internal error: ")) + e.what());
        } catch (const std::exception& e) {
            setStatusError(string(tr("unexpected error: ")) + e.what());
        } catch (...) {
            setStatusError(tr("unknown error"));
        }
    } while (false);

    statusWithErrorString(transaction->m_status, transaction->m_errorString);
    // Resume refresh thread
    if (was_refresh_enabled)
        startRefresh();
    return transaction;
}

PendingTransaction *WalletImpl::createTransaction(const string &dst_addr, const string &payment_id, optional<uint64_t> amount, uint32_t mixin_count,
                                                  PendingTransaction::Priority priority, uint32_t subaddr_account, std::set<uint32_t> subaddr_indices)

{
    return createTransactionMultDest(std::vector<string> {dst_addr}, payment_id, amount ? (std::vector<uint64_t> {*amount}) : (optional<std::vector<uint64_t>>()), mixin_count, priority, subaddr_account, subaddr_indices);
}

PendingTransaction *WalletImpl::createSweepUnmixableTransaction()

{
    clearStatus();
    // Pause refresh thread while creating transaction
    bool was_refresh_enabled = m_refreshEnabled;
    pauseRefresh();
    cryptonote::tx_destination_entry de;

    PendingTransactionImpl * transaction = new PendingTransactionImpl(*this);

    do {
        if (checkBackgroundSync("cannot sweep"))
            break;

        try {
            boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
            transaction->m_pending_tx = m_wallet->create_unmixable_sweep_transactions();
            pendingTxPostProcess(transaction);

        } catch (const tools::error::daemon_busy&) {
            int extended_error = ExtendedStatus_DaemonIsBusy;
            setStatusError(tr("daemon is busy. Please try again later."), &extended_error);
        } catch (const tools::error::no_connection_to_daemon&) {
            int extended_error = ExtendedStatus_NoDaemonConnection;
            setStatusError(tr("no connection to daemon. Please make sure daemon is running."), &extended_error);
        } catch (const tools::error::wallet_rpc_error& e) {
            setStatusError(tr("RPC error: ") +  e.to_string());
        } catch (const tools::error::get_outs_error&) {
            setStatusError(tr("failed to get outputs to mix"));
        } catch (const tools::error::not_enough_unlocked_money& e) {
            setStatusError("");
            std::ostringstream writer;

            writer << boost::format(tr("not enough unlocked money to transfer, available only %s, sent amount %s")) %
                      print_money(e.available()) %
                      print_money(e.tx_amount());
            setStatusError(writer.str());
        } catch (const tools::error::not_enough_money& e) {
            setStatusError("");
            std::ostringstream writer;

            writer << boost::format(tr("not enough money to transfer, overall balance only %s, sent amount %s")) %
                      print_money(e.available()) %
                      print_money(e.tx_amount());
            setStatusError(writer.str());
        } catch (const tools::error::tx_not_possible& e) {
            setStatusError("");
            std::ostringstream writer;

            writer << boost::format(tr("not enough money to transfer, available only %s, transaction amount %s = %s + %s (fee)")) %
                      print_money(e.available()) %
                      print_money(e.tx_amount() + e.fee())  %
                      print_money(e.tx_amount()) %
                      print_money(e.fee());
            setStatusError(writer.str());
        } catch (const tools::error::not_enough_outs_to_mix& e) {
            std::ostringstream writer;
            writer << tr("not enough outputs for specified ring size") << " = " << (e.mixin_count() + 1) << ":";
            for (const std::pair<uint64_t, uint64_t> outs_for_amount : e.scanty_outs()) {
                writer << "\n" << tr("output amount") << " = " << print_money(outs_for_amount.first) << ", " << tr("found outputs to use") << " = " << outs_for_amount.second;
            }
            setStatusError(writer.str());
        } catch (const tools::error::tx_not_constructed&) {
            setStatusError(tr("transaction was not constructed"));
        } catch (const tools::error::tx_rejected& e) {
            std::ostringstream writer;
            writer << (boost::format(tr("transaction %s was rejected by daemon with status: ")) % get_transaction_hash(e.tx())) <<  e.status();
            setStatusError(writer.str());
        } catch (const tools::error::tx_sum_overflow& e) {
            setStatusError(e.what());
        } catch (const tools::error::zero_destination&) {
            setStatusError(tr("one of destinations is zero"));
        } catch (const tools::error::tx_too_big& e) {
            setStatusError(tr("failed to find a suitable way to split transactions"));
        } catch (const tools::error::transfer_error& e) {
            setStatusError(string(tr("unknown transfer error: ")) + e.what());
        } catch (const tools::error::wallet_internal_error& e) {
            setStatusError(string(tr("internal error: ")) + e.what());
        } catch (const std::exception& e) {
            setStatusError(string(tr("unexpected error: ")) + e.what());
        } catch (...) {
            setStatusError(tr("unknown error"));
        }
    } while (false);

    statusWithErrorString(transaction->m_status, transaction->m_errorString);
    // Resume refresh thread
    if (was_refresh_enabled)
        startRefresh();
    return transaction;
}

void WalletImpl::disposeTransaction(PendingTransaction *t)
{
    delete t;
}

uint64_t WalletImpl::estimateTransactionFee(const std::vector<std::pair<std::string, uint64_t>> &destinations,
                                            PendingTransaction::Priority priority) const
{
    const size_t pubkey_size = 33;
    const size_t encrypted_paymentid_size = 11;
    const size_t extra_size = pubkey_size + encrypted_paymentid_size;
    uint64_t tx_fee_estimate = 0;

    try
    {
        const bool use_per_byte_fee = m_wallet->use_fork_rules(HF_VERSION_PER_BYTE_FEE, 0);
        tx_fee_estimate = m_wallet->estimate_fee(
                use_per_byte_fee,
                m_wallet->use_fork_rules(4, 0),
                1,
                std::max<uint64_t>(m_wallet->get_min_ring_size(), 1) - 1,
                destinations.size() + 1,
                extra_size,
                m_wallet->use_fork_rules(8, 0),
                m_wallet->use_fork_rules(HF_VERSION_CLSAG, 0),
                m_wallet->use_fork_rules(HF_VERSION_BULLETPROOF_PLUS, 0),
                m_wallet->use_fork_rules(HF_VERSION_VIEW_TAGS, 0),
                m_wallet->get_base_fee(static_cast<uint32_t>(priority), use_per_byte_fee),
                m_wallet->get_fee_quantization_mask());

    }
    catch (const std::exception &e)
    {
        setStatusError(std::string(tr("failed to get fee estimate: ")) + e.what());
    }

    return tx_fee_estimate;
}

TransactionHistory *WalletImpl::history()
{
    return m_history.get();
}

AddressBook *WalletImpl::addressBook()
{
    return m_addressBook.get();
}

Subaddress *WalletImpl::subaddress()
{
    return m_subaddress.get();
}

SubaddressAccount *WalletImpl::subaddressAccount()
{
    return m_subaddressAccount.get();
}

void WalletImpl::setListener(WalletListener *l)
{
    // TODO thread synchronization;
    m_wallet2Callback->setListener(l);
}

uint32_t WalletImpl::defaultMixin() const
{
    return m_wallet->default_mixin();
}

void WalletImpl::setDefaultMixin(uint32_t arg)
{
    if (checkBackgroundSync("cannot set default mixin"))
        return;
    m_wallet->default_mixin(arg);
}

bool WalletImpl::setCacheAttribute(const std::string &key, const std::string &val)
{
    if (checkBackgroundSync("cannot set cache attribute"))
        return false;
    m_wallet->set_attribute(key, val);
    return true;
}

std::string WalletImpl::getCacheAttribute(const std::string &key) const
{
    std::string value;
    m_wallet->get_attribute(key, value);
    return value;
}

bool WalletImpl::setUserNote(const std::string &txid, const std::string &note)
{
    if (checkBackgroundSync("cannot set user note"))
        return false;
    cryptonote::blobdata txid_data;
    if(!epee::string_tools::parse_hexstr_to_binbuff(txid, txid_data) || txid_data.size() != sizeof(crypto::hash))
    {
      setStatusError(tr("failed to parse tx_id"));
      return false;
    }
    crypto::hash htxid;
    memcpy(&htxid, txid_data.data(), sizeof(htxid));

    m_wallet->set_tx_note(htxid, note);
    return true;
}

std::string WalletImpl::getUserNote(const std::string &txid) const
{
    if (checkBackgroundSync("cannot get user note"))
        return "";
    cryptonote::blobdata txid_data;
    if(!epee::string_tools::parse_hexstr_to_binbuff(txid, txid_data) || txid_data.size() != sizeof(crypto::hash))
    {
      setStatusError(tr("failed to parse tx_id"));
      return "";
    }
    crypto::hash htxid;
    memcpy(&htxid, txid_data.data(), sizeof(htxid));

    return m_wallet->get_tx_note(htxid);
}

std::string WalletImpl::getTxKey(const std::string &txid_str) const
{
    if (checkBackgroundSync("cannot get tx key"))
        return "";

    crypto::hash txid;
    if(!epee::string_tools::hex_to_pod(txid_str, txid))
    {
        setStatusError(tr("Failed to parse txid"));
        return "";
    }

    crypto::secret_key tx_key;
    std::vector<crypto::secret_key> additional_tx_keys;
    try
    {
        clearStatus();
        if (m_wallet->get_tx_key(txid, tx_key, additional_tx_keys))
        {
            clearStatus();
            std::ostringstream oss;
            oss << epee::string_tools::pod_to_hex(unwrap(unwrap(tx_key)));
            for (size_t i = 0; i < additional_tx_keys.size(); ++i)
                oss << epee::string_tools::pod_to_hex(unwrap(unwrap(additional_tx_keys[i])));
            return oss.str();
        }
        else
        {
            setStatusError(tr("no tx keys found for this txid"));
            return "";
        }
    }
    catch (const std::exception &e)
    {
        setStatusError(e.what());
        return "";
    }
}

bool WalletImpl::checkTxKey(const std::string &txid_str, std::string tx_key_str, const std::string &address_str, uint64_t &received, bool &in_pool, uint64_t &confirmations)
{
    crypto::hash txid;
    if (!epee::string_tools::hex_to_pod(txid_str, txid))
    {
        setStatusError(tr("Failed to parse txid"));
        return false;
    }

    crypto::secret_key tx_key;
    std::vector<crypto::secret_key> additional_tx_keys;
    if (!epee::string_tools::hex_to_pod(tx_key_str.substr(0, 64), tx_key))
    {
        setStatusError(tr("Failed to parse tx key"));
        return false;
    }
    tx_key_str = tx_key_str.substr(64);
    while (!tx_key_str.empty())
    {
        additional_tx_keys.resize(additional_tx_keys.size() + 1);
        if (!epee::string_tools::hex_to_pod(tx_key_str.substr(0, 64), additional_tx_keys.back()))
        {
            setStatusError(tr("Failed to parse tx key"));
            return false;
        }
        tx_key_str = tx_key_str.substr(64);
    }

    cryptonote::address_parse_info info;
    if (!cryptonote::get_account_address_from_str(info, m_wallet->nettype(), address_str))
    {
        setStatusError(tr("Failed to parse address"));
        return false;
    }

    try
    {
        m_wallet->check_tx_key(txid, tx_key, additional_tx_keys, info.address, received, in_pool, confirmations);
        clearStatus();
        return true;
    }
    catch (const std::exception &e)
    {
        setStatusError(e.what());
        return false;
    }
}

std::string WalletImpl::getTxProof(const std::string &txid_str, const std::string &address_str, const std::string &message) const
{
    if (checkBackgroundSync("cannot get tx proof"))
        return "";

    crypto::hash txid;
    if (!epee::string_tools::hex_to_pod(txid_str, txid))
    {
        setStatusError(tr("Failed to parse txid"));
        return "";
    }

    cryptonote::address_parse_info info;
    if (!cryptonote::get_account_address_from_str(info, m_wallet->nettype(), address_str))
    {
        setStatusError(tr("Failed to parse address"));
        return "";
    }

    try
    {
        clearStatus();
        return m_wallet->get_tx_proof(txid, info.address, info.is_subaddress, message);
    }
    catch (const std::exception &e)
    {
        setStatusError(e.what());
        return "";
    }
}

bool WalletImpl::checkTxProof(const std::string &txid_str, const std::string &address_str, const std::string &message, const std::string &signature, bool &good, uint64_t &received, bool &in_pool, uint64_t &confirmations)
{
    crypto::hash txid;
    if (!epee::string_tools::hex_to_pod(txid_str, txid))
    {
        setStatusError(tr("Failed to parse txid"));
        return false;
    }

    cryptonote::address_parse_info info;
    if (!cryptonote::get_account_address_from_str(info, m_wallet->nettype(), address_str))
    {
        setStatusError(tr("Failed to parse address"));
        return false;
    }

    try
    {
        good = m_wallet->check_tx_proof(txid, info.address, info.is_subaddress, message, signature, received, in_pool, confirmations);
        clearStatus();
        return true;
    }
    catch (const std::exception &e)
    {
        setStatusError(e.what());
        return false;
    }
}

std::string WalletImpl::getSpendProof(const std::string &txid_str, const std::string &message) const {
    if (checkBackgroundSync("cannot get spend proof"))
        return "";

    crypto::hash txid;
    if(!epee::string_tools::hex_to_pod(txid_str, txid))
    {
        setStatusError(tr("Failed to parse txid"));
        return "";
    }

    try
    {
        clearStatus();
        return m_wallet->get_spend_proof(txid, message);
    }
    catch (const std::exception &e)
    {
        setStatusError(e.what());
        return "";
    }
}

bool WalletImpl::checkSpendProof(const std::string &txid_str, const std::string &message, const std::string &signature, bool &good) const {
    good = false;
    crypto::hash txid;
    if(!epee::string_tools::hex_to_pod(txid_str, txid))
    {
        setStatusError(tr("Failed to parse txid"));
        return false;
    }

    try
    {
        clearStatus();
        good = m_wallet->check_spend_proof(txid, message, signature);
        return true;
    }
    catch (const std::exception &e)
    {
        setStatusError(e.what());
        return false;
    }
}

std::string WalletImpl::getReserveProof(bool all, uint32_t account_index, uint64_t amount, const std::string &message) const {
    if (checkBackgroundSync("cannot get reserve proof"))
        return "";

    try
    {
        clearStatus();
        boost::optional<std::pair<uint32_t, uint64_t>> account_minreserve;
        if (!all)
        {
            account_minreserve = std::make_pair(account_index, amount);
        }
        return m_wallet->get_reserve_proof(account_minreserve, message);
    }
    catch (const std::exception &e)
    {
        setStatusError(e.what());
        return "";
    }
}

bool WalletImpl::checkReserveProof(const std::string &address, const std::string &message, const std::string &signature, bool &good, uint64_t &total, uint64_t &spent) const {
    cryptonote::address_parse_info info;
    if (!cryptonote::get_account_address_from_str(info, m_wallet->nettype(), address))
    {
        setStatusError(tr("Failed to parse address"));
        return false;
    }
    if (info.is_subaddress)
    {
        setStatusError(tr("Address must not be a subaddress"));
        return false;
    }

    good = false;
    try
    {
        clearStatus();
        good = m_wallet->check_reserve_proof(info.address, message, signature, total, spent);
        return true;
    }
    catch (const std::exception &e)
    {
        setStatusError(e.what());
        return false;
    }
}

std::string WalletImpl::signMessage(const std::string &message, const std::string &address, bool sign_with_view_key)
{
    if (checkBackgroundSync("cannot sign message"))
        return "";

    try
    {
        tools::wallet2::message_signature_type_t sig_type = sign_with_view_key ? tools::wallet2::sign_with_view_key : tools::wallet2::sign_with_spend_key;
        if (address.empty()) {
            return m_wallet->sign(message, sig_type);
        }

        cryptonote::address_parse_info info;
        if (!cryptonote::get_account_address_from_str(info, m_wallet->nettype(), address)) {
            setStatusError(tr("Failed to parse address"));
            return "";
        }
        auto index = m_wallet->get_subaddress_index(info.address);
        if (!index) {
            setStatusError(tr("Address doesn't belong to the wallet"));
            return "";
        }
        const cryptonote::account_public_address wallet_address = index->is_zero()
            ? m_wallet->get_account().get_keys().m_account_address : m_wallet->get_subaddress(*index);
        if (wallet_address != info.address) {
            setStatusError(tr("Address doesn't belong to the wallet"));
            return "";
        }

        return m_wallet->sign(message, sig_type, *index);
    }
    catch (const std::exception &e)
    {
        setStatusError(e.what());
        return "";
    }
}

bool WalletImpl::verifySignedMessage(const std::string &message, const std::string &address, const std::string &signature) const
{
  return verifySignedMessageWithDetails(message, address, signature).valid;
}

Wallet::MessageSignatureResult WalletImpl::verifySignedMessageWithDetails(const std::string &message, const std::string &address, const std::string &signature) const
{
  cryptonote::address_parse_info info;

  if (!cryptonote::get_account_address_from_str(info, m_wallet->nettype(), address))
    return {};

  const tools::wallet2::message_signature_result_t result = m_wallet->verify(message, info.address, signature);
  MessageSignatureType type = MessageSignatureType_Invalid;
  switch (result.type)
  {
    case tools::wallet2::sign_with_spend_key: type = MessageSignatureType_Spend; break;
    case tools::wallet2::sign_with_view_key: type = MessageSignatureType_View; break;
    default: break;
  }
  return {result.valid, result.version, result.old, type};
}

std::string WalletImpl::signMultisigParticipant(const std::string &message) const
{
    clearStatus();

    const multisig::multisig_account_status ms_status{m_wallet->get_multisig_status()};
    if (!ms_status.multisig_is_active || !ms_status.is_ready) {
        m_status = Status_Error;
        m_errorString = tr("The wallet must be in multisig ready state");
        return {};
    }

    try {
        return m_wallet->sign_multisig_participant(message);
    } catch (const std::exception& e) {
        m_status = Status_Error;
        m_errorString = e.what();
    }

    return {};
}

bool WalletImpl::verifyMessageWithPublicKey(const std::string &message, const std::string &publicKey, const std::string &signature) const
{
    clearStatus();

    cryptonote::blobdata pkeyData;
    if(!epee::string_tools::parse_hexstr_to_binbuff(publicKey, pkeyData) || pkeyData.size() != sizeof(crypto::public_key))
    {
        m_status = Status_Error;
        m_errorString = tr("Given string is not a key");
        return false;
    }

    try {
        crypto::public_key pkey = *reinterpret_cast<const crypto::public_key*>(pkeyData.data());
        return m_wallet->verify_with_public_key(message, pkey, signature);
    } catch (const std::exception& e) {
        m_status = Status_Error;
        m_errorString = e.what();
    }

    return false;
}

bool WalletImpl::connectToDaemon(uint32_t *version /* = NULL*/,
                                 bool *ssl /* = NULL */,
                                 uint32_t timeout /* = DEFAULT_CONNECTION_TIMEOUT_MILLIS */,
                                 bool *wallet_is_outdated /* = NULL */,
                                 bool *daemon_is_outdated /* = NULL */)
{
    bool result = m_wallet->check_connection(version, ssl, timeout, wallet_is_outdated, daemon_is_outdated);
    if (!result) {
        setStatusError("Error connecting to daemon at " + m_wallet->get_daemon_address());
    } else {
        clearStatus();
        // start refreshing here
    }
    return result;
}

Wallet::ConnectionStatus WalletImpl::connected() const
{
    uint32_t version = 0;
    bool wallet_is_outdated = false, daemon_is_outdated = false;
    m_is_connected = m_wallet->check_connection(&version, NULL, DEFAULT_CONNECTION_TIMEOUT_MILLIS, &wallet_is_outdated, &daemon_is_outdated);
    if (!m_is_connected)
    {
        if (wallet_is_outdated || daemon_is_outdated)
            return Wallet::ConnectionStatus_WrongVersion;
        else
            return Wallet::ConnectionStatus_Disconnected;
    }
    if ((version >> 16) != CORE_RPC_VERSION_MAJOR)
        return Wallet::ConnectionStatus_WrongVersion;
    return Wallet::ConnectionStatus_Connected;
}

bool WalletImpl::daemonNettype(NetworkType &nettype) const
{
    const cryptonote::network_type daemon_nettype = m_wallet->get_daemon_nettype();
    switch (daemon_nettype)
    {
    case cryptonote::MAINNET:
    case cryptonote::TESTNET:
    case cryptonote::STAGENET:
        nettype = static_cast<NetworkType>(daemon_nettype);
        return true;
    default:
        return false;
    }
}

void WalletImpl::setTrustedDaemon(bool arg)
{
    m_wallet->set_trusted_daemon(arg);
}

bool WalletImpl::trustedDaemon() const
{
    return m_wallet->is_trusted_daemon();
}

bool WalletImpl::setProxy(const std::string &address)
{
    return m_wallet->set_proxy(address);
}

bool WalletImpl::watchOnly() const
{
    return m_wallet->watch_only();
}

bool WalletImpl::isDeterministic() const
{
    return m_wallet->is_deterministic();
}

bool WalletImpl::isBackgroundSyncing() const
{
    return m_wallet->is_background_syncing();
}

bool WalletImpl::isBackgroundWallet() const
{
    return m_wallet->is_background_wallet();
}

void WalletImpl::clearStatus() const
{
    boost::lock_guard<boost::mutex> l(m_statusMutex);
    m_status = Status_Ok;
    m_errorString.clear();
    m_extendedStatus = ExtendedStatus_Ok;
}

void WalletImpl::setStatusError(const std::string& message, const int* extended_status /* = nullptr */) const
{
    setStatus(Status_Error, message, extended_status);
}

void WalletImpl::setStatusCritical(const std::string& message) const
{
    setStatus(Status_Critical, message);
}

void WalletImpl::setStatus(int status, const std::string& message, const int* extended_status /* = nullptr */) const
{
    boost::lock_guard<boost::mutex> l(m_statusMutex);
    m_status = status;
    m_errorString = message;
    m_extendedStatus = (extended_status ? *extended_status : status == Status_Ok ? ExtendedStatus_Ok : ExtendedStatus_Unknown_Error);
}

void WalletImpl::refreshThreadFunc()
{
    LOG_PRINT_L3(__FUNCTION__ << ": starting refresh thread");

    while (true) {
        boost::mutex::scoped_lock lock(m_refreshMutex);
        if (m_refreshThreadDone) {
            break;
        }
        LOG_PRINT_L3(__FUNCTION__ << ": waiting for refresh...");
        // if auto refresh enabled, we wait for the "m_refreshIntervalSeconds" interval.
        // if not - we wait forever
        if (m_refreshIntervalMillis > 0) {
            boost::posix_time::milliseconds wait_for_ms(m_refreshIntervalMillis.load());
            m_refreshCV.timed_wait(lock, wait_for_ms);
        } else {
            m_refreshCV.wait(lock);
        }

        LOG_PRINT_L3(__FUNCTION__ << ": refresh lock acquired...");
        LOG_PRINT_L3(__FUNCTION__ << ": m_refreshEnabled: " << m_refreshEnabled);
        LOG_PRINT_L3(__FUNCTION__ << ": m_status: " << status());
        LOG_PRINT_L3(__FUNCTION__ << ": m_refreshRescanOptions: " << m_refreshRescanOptions);
        if (m_refreshEnabled) {
            LOG_PRINT_L3(__FUNCTION__ << ": refreshing...");
            doRefresh();
        }
    }
    LOG_PRINT_L3(__FUNCTION__ << ": refresh thread stopped");
}

void WalletImpl::doRefresh(std::uint64_t start_height /* = 0 */,
                           bool check_pool /* = true */,
                           bool try_incremental /* = true */,
                           std::uint64_t max_blocks /* = std::numeric_limits<uint64_t>::max() */,
                           bool skip_refresh_if_daemon_not_synced /* = true */,
                           bool *error_out /* = nullptr */,
                           std::uint64_t *blocks_fetched_out /* = nullptr */,
                           bool *received_money_out /* = nullptr */)
{
    if (error_out)
        *error_out = false;
    std::uint8_t rescan_options = m_refreshRescanOptions.exchange(0);
    // synchronizing async and sync refresh calls
    boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
    do try {
        bool rescan = rescan_options & RescanFlags::Rescan;
        bool do_hard_rescan = rescan_options & RescanFlags::HardRescan;
        bool do_keep_key_images_on_rescan = rescan_options & RescanFlags::KeepKeyImages;
        LOG_PRINT_L3(__FUNCTION__ << ": doRefresh, rescan = "<<rescan
                     << " (hard = " << do_hard_rescan << ", keep_ki = " << do_keep_key_images_on_rescan << ")");
        // Syncing daemon and refreshing wallet simultaneously is very resource intensive.
        // Disable refresh if wallet is disconnected or daemon isn't synced.
        if (!skip_refresh_if_daemon_not_synced || daemonSynced()) {
            if(rescan) {
                if (!do_hard_rescan && do_keep_key_images_on_rescan)
                {
                    m_nEnotesBeforeKeepKeyImagesRescan = getWalletState().n_enotes;
                    auto idx = m_nEnotesBeforeKeepKeyImagesRescan == 0 ? boost::none : boost::optional<std::uint64_t>(m_nEnotesBeforeKeepKeyImagesRescan);
                    m_wallet->hash_m_transfers(idx, m_enotesHashBeforeKeepKeyImagesRescan);
                }
                m_wallet->rescan_blockchain(do_hard_rescan, /* refresh */ false, do_keep_key_images_on_rescan);
            }
            std::uint64_t blocks_fetched_ignored;
            bool received_money_ignored;
            m_wallet->refresh(trustedDaemon(),
                              start_height,
                              (blocks_fetched_out ? *blocks_fetched_out : blocks_fetched_ignored),
                              (received_money_out ? *received_money_out : received_money_ignored),
                              check_pool,
                              try_incremental,
                              max_blocks);
            if (m_nEnotesBeforeKeepKeyImagesRescan > 0)
            {
                m_wallet->finish_rescan_bc_keep_key_images(m_nEnotesBeforeKeepKeyImagesRescan, m_enotesHashBeforeKeepKeyImagesRescan);
                m_nEnotesBeforeKeepKeyImagesRescan = 0;
                m_enotesHashBeforeKeepKeyImagesRescan = crypto::null_hash;
            }
            m_synchronized = m_wallet->is_synced();
            // assuming if we have empty history, it wasn't initialized yet
            // for further history changes client need to update history in
            // "on_money_received" and "on_money_sent" callbacks
            if (m_history->count() == 0) {
                m_history->refresh();
            }
        } else {
            LOG_PRINT_L3(__FUNCTION__ << ": skipping refresh - daemon is not synced");
            m_refreshRescanOptions = rescan_options;
            if (error_out) *error_out = true;
            if (blocks_fetched_out) *blocks_fetched_out = 0;
            if (received_money_out) *received_money_out = false;
            return;
        }
    } catch (const tools::error::daemon_busy&) {
        int extended_error = ExtendedStatus_DaemonIsBusy;
        setStatusError(tr("daemon is busy. Please try again later."), &extended_error);
        break;
    } catch (const tools::error::no_connection_to_daemon&) {
        int extended_error = ExtendedStatus_NoDaemonConnection;
        setStatusError(tr("no connection to daemon. Please make sure daemon is running."), &extended_error);
        break;
    } catch (const tools::error::deprecated_rpc_access&) {
        setStatusError(tr("Daemon requires deprecated RPC payment. See https://github.com/monero-project/monero/issues/8722"));
        break;
    } catch (const tools::error::wallet_rpc_error& e) {
        LOG_ERROR("RPC error: " << e.to_string());
        setStatusError(std::string(tr("RPC error: ")) + e.what());
        break;
    } catch (const tools::error::refresh_error& e) {
        LOG_ERROR("refresh error: " << e.to_string());
        setStatusError(std::string(tr("refresh error: ")) + e.what());
        break;
    } catch (const tools::error::wallet_internal_error& e) {
        LOG_ERROR("internal error: " << e.to_string());
        setStatusError(std::string(tr("internal error: ")) + e.what());
        break;
    } catch (const std::exception& e) {
        LOG_ERROR("unexpected error: " << e.what());
        setStatusError(std::string(tr("unexpected error: ")) + e.what());
        break;
    } catch (...) {
        LOG_ERROR("unknown error");
        setStatusError(tr("unknown error"));
        break;
    }while(rescan_options == 0 && (rescan_options=m_refreshRescanOptions.exchange(0))); // repeat if not rescanned and rescan was requested

   if (error_out)
       *error_out = !statusOk();

    if (m_wallet2Callback->getListener()) {
        m_wallet2Callback->getListener()->refreshed();
    }
}


void WalletImpl::startRefresh()
{
    if (!m_refreshEnabled) {
        LOG_PRINT_L2(__FUNCTION__ << ": refresh started/resumed...");
        m_refreshEnabled = true;
        m_refreshCV.notify_one();
    }
}



void WalletImpl::stopRefresh()
{
    if (!m_refreshThreadDone) {
        m_refreshEnabled = false;
        m_refreshThreadDone = true;
        m_refreshCV.notify_one();
        m_refreshThread.join();
    }
}

void WalletImpl::pauseRefresh()
{
    LOG_PRINT_L2(__FUNCTION__ << ": refresh paused...");
    // TODO synchronize access
    if (!m_refreshThreadDone) {
        m_refreshEnabled = false;
    }
}


bool WalletImpl::isNewWallet() const
{
    // in case wallet created without daemon connection, closed and opened again,
    // it's the same case as if it created from scratch, i.e. we need "fast sync"
    // with the daemon (pull hashes instead of pull blocks).
    // If wallet cache is rebuilt, creation height stored in .keys is used.
    // Watch only wallet is a copy of an existing wallet. 
    return !(blockChainHeight() > 1 || m_recoveringFromSeed || m_recoveringFromDevice || m_rebuildWalletCache) && !watchOnly();
}

void WalletImpl::pendingTxPostProcess(PendingTransactionImpl * pending)
{
  // If the device being used is HW device with cold signing protocol, cold sign then.
  if (!m_wallet->get_account().get_device().has_tx_cold_sign()){
    return;
  }

  tools::wallet2::signed_tx_set exported_txs;
  std::vector<cryptonote::address_parse_info> dsts_info;

  // NOTE: We expect `cold_sign_tx` to validate `pending->m_pending_tx` with `sanity_check_pending_tx`.
  // It is not possible to pre-validate here because the pending tx may be 'half-formed' at this point (e.g.
  // trezor makes a tx proposal with no key images and the cold wallet has to supply those).
  m_wallet->cold_sign_tx(pending->m_pending_tx, exported_txs, dsts_info, pending->m_tx_device_aux);
  pending->m_key_images = exported_txs.key_images;
  pending->m_pending_tx = exported_txs.ptx;

  std::string extra_message;
  if (!exported_txs.key_images.empty())
    extra_message = (boost::format("%u key images to import. ") % (unsigned)exported_txs.key_images.size()).str();
  if (!pending->checkLoadedTx([&pending](){return pending->txCount();}, [&pending](size_t n)->const tools::wallet2::tx_construction_data&{return pending->m_pending_tx[n].construction_data;}, extra_message))
    setStatus(pending->status(), pending->errorString());
}


bool WalletImpl::doInit(const string &daemon_address, const std::string &proxy_address, uint64_t upper_transaction_size_limit /* = 0 */, const SSLOptions &ssl /* = {} */)
{
    clearStatus();
    bool trusted_daemon = false;
    if (Utils::isAddressLocal(daemon_address)) {
        trusted_daemon = true;
        m_refreshIntervalMillis = DEFAULT_REFRESH_INTERVAL_MILLIS;
    } else {
        m_refreshIntervalMillis = DEFAULT_REMOTE_NODE_REFRESH_INTERVAL_MILLIS;
    }
    epee::net_utils::ssl_options_t ssl_options{epee::net_utils::ssl_support_t::e_ssl_support_autodetect};
    std::string error_msg_out;
    if (!WalletManagerImpl::sslOptionsToEpeeSslOptions(ssl, ssl_options, daemon_address, proxy_address, error_msg_out))
    {
        setStatusError(error_msg_out);
        return false;
    }

    if (!m_wallet->init(daemon_address, m_daemon_login, proxy_address, upper_transaction_size_limit, trusted_daemon, ssl_options))
       return false;

    // in case new wallet, this will force fast-refresh (pulling hashes instead of blocks)
    // If daemon isn't synced a calculated block height will be used instead
    // TODO : Currently I think there is one issue with this remaining:
    //        - When creating a wallet offline, let's say you open it for example 3 months later, the code-block below will cause the restore height to be set to the current blockchain height at that time. So there would be 3 months worth of blocks where you could have received enotes which do not get scanned.
    if (isNewWallet() && daemonSynced() && getRefreshFromBlockHeight() == 0 && !m_wallet->explicit_refresh_from_block_height()) {
        LOG_PRINT_L2(__FUNCTION__ << ":New Wallet - fast refresh until " << daemonBlockChainHeight());
        setRefreshFromBlockHeight(daemonBlockChainHeight());
    }

    if (m_rebuildWalletCache)
      LOG_PRINT_L2(__FUNCTION__ << ": Rebuilding wallet cache, fast refresh until block " << getRefreshFromBlockHeight());

    return true;
}

bool WalletImpl::checkBackgroundSync(const std::string &message) const
{
    clearStatus();
    if (m_wallet->is_background_wallet())
    {
        LOG_ERROR("Background wallets " + message);
        setStatusError(tr("Background wallets ") + message);
        return true;
    }
    if (m_wallet->is_background_syncing())
    {
        LOG_ERROR(message + " while background syncing");
        setStatusError(message + tr(" while background syncing. Stop background syncing first."));
        return true;
    }
    return false;
}

bool WalletImpl::checkPasswordForUnlocker(const optional<std::string_view> &password,
                                          std::optional<std::unique_lock<std::recursive_timed_mutex>> &key_encryption_lock_out)
{
    bool r = m_wallet->is_key_encryption_enabled_try_with_lock(key_encryption_lock_out);
    if (!key_encryption_lock_out)
    {
        setStatusError(tr("failed to acquire key encryption lock"));
        return true;
    }
    if (r)
    {
        if (!password)
        {
            setStatusError(tr("password needed"));
            return true;
        }
        if (!verifyPassword(*password))
            return true;
    }
    return false;
}


bool WalletImpl::parse_uri(const std::string &uri, std::string &address, std::string &payment_id, uint64_t &amount, std::string &tx_description, std::string &recipient_name, std::vector<std::string> &unknown_parameters, std::string &error)
{
    return m_wallet->parse_uri(uri, address, payment_id, amount, tx_description, recipient_name, unknown_parameters, error);
}

std::string WalletImpl::make_uri(const std::string &address, const std::string &payment_id, uint64_t amount, const std::string &tx_description, const std::string &recipient_name, std::string &error) const
{
    return m_wallet->make_uri(address, payment_id, amount, tx_description, recipient_name, error);
}

std::string WalletImpl::getDefaultDataDir() const
{
 return tools::get_default_data_dir();
}

bool WalletImpl::rescanSpent()
{
    clearStatus();
    if (checkBackgroundSync("cannot rescan spent"))
        return false;
    if (!trustedDaemon()) {
        setStatusError(tr("Rescan spent can only be used with a trusted daemon"));
        return false;
    }
    try {
        boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
        m_wallet->rescan_spent();
    }
    catch (const tools::error::daemon_busy&)
    {
        int extended_error = ExtendedStatus_DaemonIsBusy;
        setStatusError(tr("daemon is busy. Please try again later."), &extended_error);
        return false;
    }
    catch (const tools::error::no_connection_to_daemon&)
    {
        int extended_error = ExtendedStatus_NoDaemonConnection;
        setStatusError(tr("no connection to daemon. Please make sure daemon is running."), &extended_error);
        return false;
    }
    catch (const tools::error::deprecated_rpc_access&)
    {
        setStatusError(tr("Daemon requires deprecated RPC payment. See https://github.com/monero-project/monero/issues/8722"));
        return false;
    }
    catch (const tools::error::is_key_image_spent_error&)
    {
        setStatusError(tr("failed to get spent status"));
        return false;
    }
    catch (const tools::error::wallet_rpc_error& e)
    {
        LOG_ERROR("RPC error: " << e.to_string());
        setStatusError(std::string(tr("RPC error: ")) + e.to_string());
        return false;
    }
    catch (const std::exception& e)
    {
        LOG_ERROR(__FUNCTION__ << "unexpected error: " << e.what());
        setStatusError(std::string(tr("unexpected error: ")) + e.what());
        return false;
    }
    catch (...)
    {
        LOG_ERROR(__FUNCTION__ << "unknown error");
        setStatusError(tr("unknonw error: "));
        return false;
    }

    return true;
}

NetworkType WalletImpl::nettype() const
{
    return static_cast<NetworkType>(m_wallet->nettype());
}

void WalletImpl::setOffline(bool offline)
{
    m_wallet->set_offline(offline);
}

bool WalletImpl::isOffline() const
{
    return m_wallet->is_offline();
}

void WalletImpl::hardForkInfo(uint8_t &version, uint64_t &earliest_height) const
{
    m_wallet->get_hard_fork_info(version, earliest_height);
}

bool WalletImpl::useForkRules(uint8_t version, int64_t early_blocks) const 
{
    clearStatus();

    try
    {
        return m_wallet->use_fork_rules(version, early_blocks);
    }
    catch (const std::exception &e)
    {
        setStatusError((boost::format(tr("Failed to check if fork rules for version `%u` with `%d` early blocks should be used: %s")) % version % early_blocks % e.what()).str());
    }
    return false;
}
//-------------------------------------------------------------------------------------------------------------------

bool WalletImpl::getRing(const std::string &key_image, std::vector<uint64_t> &ring) const
{
    crypto::key_image raw_key_image;
    if (!epee::string_tools::hex_to_pod(key_image, raw_key_image))
    {
        setStatusError(tr("Failed to parse key image"));
        return false;
    }
    bool ret = m_wallet->get_ring(raw_key_image, ring);
    if (!ret)
    {
        setStatusError(tr("Failed to get ring"));
        return false;
    }
    return true;
}

bool WalletImpl::getRings(const std::string &txid, std::vector<std::pair<std::string, std::vector<uint64_t>>> &rings) const
{
    crypto::hash raw_txid;
    if (!epee::string_tools::hex_to_pod(txid, raw_txid))
    {
        setStatusError(tr("Failed to parse txid"));
        return false;
    }
    std::vector<std::pair<crypto::key_image, std::vector<uint64_t>>> raw_rings;
    bool ret = m_wallet->get_rings(raw_txid, raw_rings);
    if (!ret)
    {
        setStatusError(tr("Failed to get rings"));
        return false;
    }
    for (const auto &r: raw_rings)
    {
      rings.push_back(std::make_pair(epee::string_tools::pod_to_hex(r.first), r.second));
    }
    return true;
}

bool WalletImpl::setRing(const std::string &key_image, const std::vector<uint64_t> &ring, bool relative)
{
    crypto::key_image raw_key_image;
    if (!epee::string_tools::hex_to_pod(key_image, raw_key_image))
    {
        setStatusError(tr("Failed to parse key image"));
        return false;
    }
    bool ret = m_wallet->set_ring(raw_key_image, ring, relative);
    if (!ret)
    {
        setStatusError(tr("Failed to set ring"));
        return false;
    }
    return true;
}

void WalletImpl::segregatePreForkOutputs(bool segregate)
{
    m_wallet->segregate_pre_fork_outputs(segregate);
}

void WalletImpl::segregationHeight(uint64_t height)
{
    m_wallet->segregation_height(height);
}

void WalletImpl::keyReuseMitigation2(bool mitigation)
{
    m_wallet->key_reuse_mitigation2(mitigation);
}

std::unique_ptr<WalletKeysDecryptGuard> WalletImpl::createKeysDecryptGuard(const std::string_view &password)
{
    std::optional<std::unique_lock<std::recursive_timed_mutex>> key_encryption_lock{};
    if (checkPasswordForUnlocker(password, key_encryption_lock))
        return nullptr;
    try {
        return std::unique_ptr<WalletKeysDecryptGuard>(new WalletKeysDecryptGuardImpl(*m_wallet, epee::wipeable_string(password.data(), password.size())));
    }
    catch (const std::exception &e) {
        setStatusError(std::string(tr("failed to create WalletKeysDecryptGuard: ")) + e.what());
        return nullptr;
    }
}

uint64_t WalletImpl::coldKeyImageSync(uint64_t &spent, uint64_t &unspent)
{
    boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
    return m_wallet->cold_key_image_sync(spent, unspent);
}

void WalletImpl::deviceShowAddress(uint32_t accountIndex, uint32_t addressIndex, const std::string &paymentId)
{
    clearStatus();
    boost::optional<crypto::hash8> payment_id_param = boost::none;
    if (!paymentId.empty())
    {
        crypto::hash8 payment_id;
        bool res = tools::wallet2::parse_short_payment_id(paymentId, payment_id);
        if (!res)
        {
            setStatusError(tr("Invalid payment ID"));
            return;
        }
        payment_id_param = payment_id;
    }

    m_wallet->device_show_address(accountIndex, addressIndex, payment_id_param);
}

bool WalletImpl::reconnectDevice()
{
    clearStatus();

    bool r;
    try {
        r = m_wallet->reconnect_device();
    }
    catch (const std::exception &e) {
        LOG_ERROR(__FUNCTION__ << " error: " << e.what());
        setStatusError(e.what());
        return false;
    }

    return r;
}

uint64_t WalletImpl::getBytesReceived()
{
    return m_wallet->get_bytes_received();
}

uint64_t WalletImpl::getBytesSent()
{
    return m_wallet->get_bytes_sent();
}

//-------------------------------------------------------------------------------------------------------------------
std::string WalletImpl::getMultisigSeed(const std::string &seed_offset /* = "" */, const optional<std::string_view> &password /* = {} */)
{
    clearStatus();

    if (checkBackgroundSync("cannot get multisig seed"))
        return std::string();
    std::optional<std::unique_lock<std::recursive_timed_mutex>> key_encryption_lock{};
    if (checkPasswordForUnlocker(password, key_encryption_lock))
        return std::string();

    try
    {
        checkMultisigWalletReady(m_wallet);

        epee::wipeable_string tmp_pw{};
        if (password)
            tmp_pw = {(*password).data(), (*password).size()};
        tools::wallet_keys_unlocker unlocker(*m_wallet.get(), password ? &tmp_pw : nullptr);
        epee::wipeable_string seed;
        if (m_wallet->get_multisig_seed(seed, seed_offset))
            return std::string(seed.data(), seed.size());
    }
    catch (const std::exception &e)
    {
        LOG_ERROR(__FUNCTION__ << " error: " << e.what());
        setStatusError(string(tr("Failed to get multisig seed: ")) + e.what());
    }
    return "";
}
//-------------------------------------------------------------------------------------------------------------------
std::pair<std::uint32_t, std::uint32_t> WalletImpl::getSubaddressIndex(const std::string &address) const
{
    clearStatus();

    cryptonote::address_parse_info info;
    std::pair<std::uint32_t, std::uint32_t> indices{0, 0};
    if (!cryptonote::get_account_address_from_str(info, m_wallet->nettype(), address))
    {
        setStatusError(string(tr("Failed to parse address: ") + address));
        return indices;
    }

    auto index = m_wallet->get_subaddress_index(info.address);
    if (!index)
        setStatusError(string(tr("Address doesn't belong to the wallet: ") + address));
    else
        indices = std::make_pair((*index).major, (*index).minor);

    return indices;
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::freeze(const std::string &key_image)
{
    clearStatus();

    crypto::key_image ki_pod;
    if (!epee::string_tools::hex_to_pod(key_image, ki_pod))
    {
        setStatusError((boost::format(tr("Failed to parse key image `%s`")) % key_image).str());
        return;
    }

    try
    {
        boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
        m_wallet->freeze(ki_pod);
    }
    catch (const std::exception &e)
    {
        LOG_ERROR(__FUNCTION__ << " error: " << e.what());
        setStatusError((boost::format(tr("Failed to freeze enote with key image `%s`: %s")) % key_image % e.what()).str());
    }
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::freezeByPubKey(const std::string &enote_pub_key)
{
    clearStatus();

    crypto::public_key pk;
    if (!epee::string_tools::hex_to_pod(enote_pub_key, pk))
    {
        setStatusError((boost::format(tr("Failed to parse public key `%s`")) % enote_pub_key).str());
        return;
    }

    try
    {
        boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
        m_wallet->freeze(m_wallet->get_output_index(pk));
    }
    catch (const std::exception &e)
    {
        LOG_ERROR(__FUNCTION__ << " error: " << e.what());
        setStatusError((boost::format(tr("Failed to freeze enote with public key `%s`: %s")) % enote_pub_key % e.what()).str());
    }
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::thaw(const std::string &key_image)
{
    clearStatus();

    crypto::key_image ki_pod;
    if (!epee::string_tools::hex_to_pod(key_image, ki_pod))
    {
        setStatusError((boost::format(tr("Failed to parse key image `%s`")) % key_image).str());
        return;
    }

    try
    {
        boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
        m_wallet->thaw(ki_pod);
    }
    catch (const std::exception &e)
    {
        LOG_ERROR(__FUNCTION__ << " error: " << e.what());
        setStatusError((boost::format(tr("Failed to thaw enote with key image `%s`: %s")) % key_image % e.what()).str());
    }
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::thawByPubKey(const std::string &enote_pub_key)
{
    clearStatus();

    crypto::public_key pk;
    if (!epee::string_tools::hex_to_pod(enote_pub_key, pk))
    {
        setStatusError((boost::format(tr("Failed to parse public key `%s`")) % enote_pub_key).str());
        return;
    }

    try
    {
        boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
        m_wallet->thaw(m_wallet->get_output_index(pk));
    }
    catch (const std::exception &e)
    {
        LOG_ERROR(__FUNCTION__ << " error: " << e.what());
        setStatusError((boost::format(tr("Failed to thaw enote with public key `%s`: %s")) % enote_pub_key % e.what()).str());
    }
}
//-------------------------------------------------------------------------------------------------------------------
bool WalletImpl::isFrozen(const std::string &key_image) const
{
    clearStatus();

    crypto::key_image ki_pod;
    if (!epee::string_tools::hex_to_pod(key_image, ki_pod))
    {
        setStatusError((boost::format(tr("Failed to parse key image `%s`")) % key_image).str());
        return false;
    }

    try
    {
        boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
        return m_wallet->frozen(ki_pod);
    }
    catch (const std::exception &e)
    {
        LOG_ERROR(__FUNCTION__ << " error: " << e.what());
        setStatusError((boost::format(tr("Failed to determine if enote with key image `%s` is frozen: %s")) % key_image % e.what()).str());
    }

    return false;
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::createOneOffSubaddress(std::uint32_t account_index, std::uint32_t address_index)
{
    boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
    m_wallet->create_one_off_subaddress({account_index, address_index});
}
//-------------------------------------------------------------------------------------------------------------------
Wallet::WalletState WalletImpl::getWalletState() const
{
    WalletState wallet_state{};

    wallet_state.is_polyseed    = m_wallet->is_polyseed();
    wallet_state.is_deprecated  = m_wallet->is_deprecated();
    wallet_state.is_unattended  = m_wallet->is_unattended();
    wallet_state.daemon_address = m_wallet->get_daemon_address();
    wallet_state.proxy_address  = m_wallet->get_proxy();
    wallet_state.ring_database  = m_wallet->get_ring_database();
    wallet_state.n_enotes       = m_wallet->get_num_transfer_details();

    return wallet_state;
}
//-------------------------------------------------------------------------------------------------------------------
Wallet::DeviceState WalletImpl::getDeviceState() const
{
    DeviceState device_state{};
    auto &device = m_wallet->get_account().get_device();

    device_state.key_on_device       = m_wallet->key_on_device();
    device_state.device_name         = device.get_name();
    device_state.has_tx_cold_sign    = device.has_tx_cold_sign();
    device_state.has_ki_live_refresh = device.has_ki_live_refresh();
    device_state.has_ki_cold_sync    = device.has_ki_cold_sync();
    device_state.last_ki_sync        = m_wallet->get_device_last_key_image_sync();
    device_state.protocol            = static_cast<DeviceState::DeviceProtocol>(device.device_protocol());
    device_state.device_type         = static_cast<DeviceState::DeviceType>(device.get_type());

    return device_state;
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::rewriteWalletFile(const std::string &wallet_name, const std::string_view &password)
{
    clearStatus();

    try
    {
        boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
        m_wallet->rewrite(wallet_name, epee::wipeable_string(password.data(), password.size()));
    }
    catch (const std::exception &e)
    {
        LOG_ERROR(__FUNCTION__ << " error: " << e.what());
        setStatusError((boost::format(tr("Failed to rewrite wallet file with wallet name `%s`: %s")) % wallet_name % e.what()).str());
    }
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::writeWatchOnlyWallet(const std::string_view &original_password,const std::string_view &new_password, std::string &new_keys_file_name)
{
    clearStatus();

    try
    {
        m_wallet->write_watch_only_wallet(m_wallet->get_wallet_file(),
                                          epee::wipeable_string(original_password.data(), original_password.size()),
                                          epee::wipeable_string(new_password.data(), new_password.size()),
                                          new_keys_file_name);
    }
    catch (const std::exception &e)
    {
        LOG_ERROR(__FUNCTION__ << " error: " << e.what());
        setStatusError(string(tr("Failed to write watch only wallet: ")) + e.what());
    }
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::refreshPoolOnly(bool refreshed /* = false */, bool try_incremental /* = false */, bool do_ignore_status /* = false */)
{
    boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
    if (!do_ignore_status)
        clearStatus();

    // Update pool state
    std::vector<std::tuple<cryptonote::transaction, crypto::hash, bool>> process_txs_pod;
    try
    {
        m_wallet->update_pool_state(process_txs_pod, refreshed, try_incremental);
    }
    catch (const tools::error::daemon_busy&)
    {
        int extended_error = ExtendedStatus_DaemonIsBusy;
        if (!do_ignore_status)
            setStatusError(string(tr("Failed to update pool state: daemon is busy")), &extended_error);
        return;
    }
    catch (const std::exception &e)
    {
        LOG_ERROR(__FUNCTION__ << " error: " << e.what());
        if (!do_ignore_status)
            setStatusError(string(tr("Failed to update pool state: ")) + e.what());
        return;
    }

    if (process_txs_pod.empty())
        return;

    // Process pool state
    try
    {
        m_wallet->process_pool_state(process_txs_pod);
    }
    catch (const std::exception &e)
    {
        LOG_ERROR(__FUNCTION__ << " error: " << e.what());
        if (!do_ignore_status)
            setStatusError(string(tr("Failed to process pool state: ")) + e.what());
    }
}
//-------------------------------------------------------------------------------------------------------------------
std::vector<std::unique_ptr<EnoteDetails>> WalletImpl::getEnoteDetails() const
{
    clearStatus();

    std::vector<std::unique_ptr<EnoteDetails>> enotes_details{};
    boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
    std::size_t n_transfers = m_wallet->get_num_transfer_details();
    enotes_details.reserve(n_transfers);

    for (std::size_t i = 0; i < n_transfers; ++i)
    {
        auto ed = getEnoteDetails(i);
        if (ed == nullptr)
            return {};
        enotes_details.push_back(std::move(ed));
    }
    return enotes_details;
}
//-------------------------------------------------------------------------------------------------------------------
std::unique_ptr<EnoteDetails> WalletImpl::getEnoteDetails(const std::string &enote_pub_key) const
{
    clearStatus();

    crypto::public_key pk{};
    if (!epee::string_tools::hex_to_pod(enote_pub_key, pk))
    {
        setStatusError((boost::format(tr("Failed to parse public key `%s`")) % enote_pub_key).str());
        return nullptr;
    }

    boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
    std::size_t enote_index{};
    try { enote_index = m_wallet->get_output_index(pk); }
    catch (const exception &e)
    {
        setStatusError(std::string(tr("Could not find index of enote: ")) + e.what());
        return nullptr;
    }
    return getEnoteDetails(enote_index);
}
//-------------------------------------------------------------------------------------------------------------------
std::unique_ptr<EnoteDetails> WalletImpl::getEnoteDetails(const std::size_t enote_index) const
{
    clearStatus();

    std::unique_ptr<EnoteDetails> enote_details = nullptr;
    tools::wallet2::transfer_details td{};
    boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
    try {
        td = m_wallet->get_transfer_details(enote_index);
    }
    catch (const exception &e)
    {
        setStatusError(std::string(tr("Could not find enote details for index: ")) + std::to_string(enote_index));
        return nullptr;
    }

    std::unique_ptr<EnoteDetailsImpl> ed(new EnoteDetailsImpl());
    crypto::public_key enote_pub_key{};
    if (td.m_internal_output_index >= td.m_tx.vout.size())
    {
        setStatusError(tr("Enotes internal_output_index out of bounds"));
        return nullptr;
    }
    cryptonote::get_output_public_key(td.m_tx.vout[td.m_internal_output_index], enote_pub_key);
    auto view_tag = cryptonote::get_output_view_tag(td.m_tx.vout[td.m_internal_output_index]);

    ed->m_onetime_address = epee::string_tools::pod_to_hex(enote_pub_key);
    ed->m_view_tag = view_tag ? epee::string_tools::pod_to_hex(*view_tag) : "";
    ed->m_payment_id = !td.m_tx.vout.empty() ? getPaymentIdFromExtra(td.m_tx.extra) : "";
    ed->m_block_height = td.m_block_height;
    ed->m_unlock_time = td.m_tx.unlock_time;
    ed->m_is_unlocked = m_wallet->is_transfer_unlocked(td);
    ed->m_tx_id = epee::string_tools::pod_to_hex(td.m_txid);
    ed->m_internal_enote_index = td.m_internal_output_index;
    ed->m_global_enote_index = td.m_global_output_index;
    ed->m_spent = td.m_spent;
    ed->m_frozen = td.m_frozen;
    ed->m_spent_height = td.m_spent_height;
    ed->m_key_image = epee::string_tools::pod_to_hex(td.m_key_image);
    ed->m_mask = epee::string_tools::pod_to_hex(td.m_mask);
    ed->m_amount = td.m_amount;
    ed->m_protocol_version = td.m_rct ? EnoteDetails::TxProtocol::TxProtocol_RingCT : EnoteDetails::TxProtocol::TxProtocol_CryptoNote;
    ed->m_key_image_known = td.m_key_image_known;
    ed->m_key_image_request = td.m_key_image_request;
    ed->m_pk_index = td.m_pk_index;
    ed->m_uses.reserve(td.m_uses.size());
    ed->m_subaddress_index_major = td.m_subaddr_index.major;
    ed->m_subaddress_index_minor = td.m_subaddr_index.minor;
    for (auto &u : td.m_uses)
        ed->m_uses.push_back(std::make_pair(u.first, epee::string_tools::pod_to_hex(u.second)));
    ed->m_key_image_partial = td.m_key_image_partial;

    enote_details = std::move(ed);
    return enote_details;
}
//-------------------------------------------------------------------------------------------------------------------
bool WalletImpl::saveMultisigTx(const PendingTransaction &multisig_ptx, const std::string &filename) const
{
    clearStatus();

    if (checkBackgroundSync("cannot save multisig tx"))
        return false;

    try
    {
        checkMultisigWalletReady(m_wallet);
        boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);

        const PendingTransactionImpl *ptx_impl = dynamic_cast<const PendingTransactionImpl*>(&multisig_ptx);
        if (!ptx_impl->finishedLoadingSuccessfully())
        {
            setStatusError(ptx_impl->errorString());
            return false;
        }

        tools::wallet2::multisig_tx_set multisig_tx_set;
        multisig_tx_set.m_ptx = ptx_impl->m_pending_tx;
        multisig_tx_set.m_signers = ptx_impl->m_signers;

        return m_wallet->save_multisig_tx(multisig_tx_set, filename);
    }
    catch (const exception &e)
    {
        setStatusError((boost::format(tr("Failed to save multisig tx to file with filename `%s`: %s")) % filename % e.what()).str());
    }

    return false;
}
//-------------------------------------------------------------------------------------------------------------------
std::unique_ptr<PendingTransaction> WalletImpl::parseTxFromStr(const std::string &signed_tx_str)
{
    clearStatus();
    std::unique_ptr<PendingTransactionImpl> ptx(new PendingTransactionImpl(*this, /* needs_finish_loading */ true));
    std::shared_ptr<tools::wallet2::signed_tx_set> signed_tx_set_out = std::make_shared<tools::wallet2::signed_tx_set>();
    boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
    bool r = m_wallet->parse_tx_from_str(signed_tx_str,
                                         ptx->m_pending_tx,
                                         /* accept_func = */ NULL,
                                         signed_tx_set_out.get(),
                                         /* do_handle_key_images = */ false);
    if (!r)
    {
        setStatusError(tr("Failed to parse signed tx from str"));
        return nullptr;
    }

    ptx->m_tx_key_images = signed_tx_set_out->tx_key_images;
    ptx->m_key_images = signed_tx_set_out->key_images;

    // Check tx data and construct confirmation message
    std::string extra_message;
    if (!ptx->m_key_images.empty())
        extra_message = (boost::format("%u key images to import. ") % (unsigned)ptx->m_key_images.size()).str();
    if (!ptx->checkLoadedTx([&ptx](){return ptx->txCount();}, [&ptx](size_t n)->const tools::wallet2::tx_construction_data & {return ptx->m_pending_tx[n].construction_data;}, extra_message))
        setStatus(ptx->status(), ptx->errorString());

    return statusOk() ? std::move(ptx) : nullptr;
}
//-------------------------------------------------------------------------------------------------------------------
std::unique_ptr<PendingTransaction> WalletImpl::parseMultisigTxFromStr(const std::string &multisig_tx_str, bool ask_for_confirmation /* = false */)
{
    clearStatus();

    std::unique_ptr<PendingTransactionImpl> ptx(new PendingTransactionImpl(*this, /* needs_finish_loading */ true));
    boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
    try
    {
        checkMultisigWalletReady(m_wallet);

        tools::wallet2::multisig_tx_set multisig_tx;

        if (!m_wallet->parse_multisig_tx_from_str(multisig_tx_str, multisig_tx))
            throw runtime_error(tr("Failed to parse multisig transaction from string."));

        ptx->m_pending_tx = multisig_tx.m_ptx;
        ptx->m_signers = multisig_tx.m_signers;
    }
    catch (const exception &e)
    {
        setStatusError(e.what());
        return nullptr;
    }

    // Check tx data and construct confirmation message
    if (ask_for_confirmation) {
        std::string extra_message;
        if (!ptx->checkLoadedTx([&ptx](){return ptx->txCount();}, [&ptx](size_t n)->const tools::wallet2::tx_construction_data&{return ptx->m_pending_tx[n].construction_data;}, extra_message))
          setStatus(ptx->status(), ptx->errorString());
    }
    // skip user confirmation - sanity check and add tx keys and additional tx keys
    else if (!ptx->finishRestoringMultisigTransaction())
    {
        setStatusError(tr("Failed to parse multisig transaction: failed sanity check for adding tx keys"));
        return nullptr;
    }

    return statusOk() ? std::move(ptx) : nullptr;
}
//-------------------------------------------------------------------------------------------------------------------
std::unique_ptr<PendingTransaction> WalletImpl::deserializePtxFromBlobStr(const std::string &tx_blob)
{
    clearStatus();

    std::unique_ptr<PendingTransactionImpl> pending_tx(new PendingTransactionImpl(*this));
    auto &ptx = pending_tx->m_pending_tx.emplace_back();
    try
    {
        binary_archive<false> ar{epee::strspan<std::uint8_t>(tx_blob)};
        if (!::serialization::serialize(ar, ptx))
            throw runtime_error("Failed to parse tx metadata");

    }
    catch(const exception &e) {
        setStatusError(e.what());
        return nullptr;
    }

    try
    {
        boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
        m_wallet->sanity_check_pending_tx(ptx,
                /* redacted */ false,
                /* expect_imported_key_images */ true,
                /* transfer_ki_resolver */ std::nullopt,
                /* allow_read_only */ true);
    }
    catch (const std::exception &e)
    {
        LOG_PRINT_L0("Failed to validate deserialized transaction: " << e.what());
        setStatusError(std::string(tr("failed to validate deserialized transaction: ")) + e.what());
        return nullptr;
    }

    return statusOk() ? std::move(pending_tx) : nullptr;
}
//-------------------------------------------------------------------------------------------------------------------
std::uint64_t WalletImpl::getFeeMultiplier(std::uint32_t priority, int fee_algorithm) const
{
    clearStatus();

    try
    {
        return m_wallet->get_fee_multiplier(tools::fee_priority_utilities::from_integral(priority),
                                            static_cast<tools::fee_algorithm>(fee_algorithm));
    }
    catch (const exception &e)
    {
        setStatusError((boost::format(tr("Failed to get fee multiplier for priority `%u` and fee algorithm `%d`: %s")) % priority % fee_algorithm % e.what()).str());
    }
    return 0;
}
//-------------------------------------------------------------------------------------------------------------------
std::uint64_t WalletImpl::getBaseFee() const
{
    clearStatus();
    try
    {
        return m_wallet->get_base_fee();
    }
    catch (const exception &e)
    {
        setStatusError(string(tr("Failed to get base fee: ")) + e.what());
    }
    return 0;
}
//-------------------------------------------------------------------------------------------------------------------
std::uint32_t WalletImpl::adjustPriority(std::uint32_t priority)
{
    return tools::fee_priority_utilities::as_integral(m_wallet->adjust_priority(priority));
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::coldTxAuxImport(const PendingTransaction &ptx, const std::vector<std::string> &tx_device_aux) const
{
    clearStatus();

    const PendingTransactionImpl *ptx_impl = dynamic_cast<const PendingTransactionImpl*>(&ptx);

    try
    {
        boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
        m_wallet->cold_tx_aux_import(ptx_impl->m_pending_tx, tx_device_aux);
    }
    catch (const std::exception &e)
    {
        setStatusError(string(tr("Failed to import cold tx aux: ")) + e.what());
    }
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::coldSignTx(const PendingTransaction &ptx_in, PendingTransaction &exported_txs_out) const
{
    clearStatus();

    try
    {
        const PendingTransactionImpl *ptx_impl_in = dynamic_cast<const PendingTransactionImpl*>(&ptx_in);
        PendingTransactionImpl *ptx_impl_out = dynamic_cast<PendingTransactionImpl*>(&exported_txs_out);
        tools::wallet2::signed_tx_set signed_txs;
        std::vector<cryptonote::address_parse_info> dsts_info;

        boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
        m_wallet->cold_sign_tx(ptx_impl_in->m_pending_tx, signed_txs, dsts_info, ptx_impl_out->m_tx_device_aux);
        ptx_impl_out->m_key_images = signed_txs.key_images;
        ptx_impl_out->m_pending_tx = signed_txs.ptx;
        ptx_impl_out->m_tx_key_images = signed_txs.tx_key_images;
    }
    catch (const std::exception &e)
    {
        setStatusError(string(tr("Failed to cold sign tx: ")) + e.what());
    }
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::discardUnmixableEnotes()
{
    clearStatus();

    try
    {
        boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
        m_wallet->discard_unmixable_outputs();
    }
    catch (const std::exception &e)
    {
        setStatusError(string(tr("Failed to discard unmixable enotes: ")) + e.what());
    }
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::setTxKey(const std::string &txid, const std::string &tx_key, const std::vector<std::string> &additional_tx_keys, const std::string &single_destination_subaddress)
{
    clearStatus();

    crypto::hash txid_pod;
    if (!epee::string_tools::hex_to_pod(txid, txid_pod))
    {
        setStatusError(string(tr("Failed to parse tx id: ")) + txid);
        return;
    }

    crypto::secret_key tx_key_pod;
    if (!epee::string_tools::hex_to_pod(tx_key, tx_key_pod))
    {
        setStatusError(tr("Failed to parse tx key"));
        return;
    }

    std::vector<crypto::secret_key> additional_tx_keys_pod;
    crypto::secret_key tmp_additional_tx_key_pod;
    additional_tx_keys_pod.reserve(additional_tx_keys.size());
    for (std::string additional_tx_key : additional_tx_keys)
    {
        if (!epee::string_tools::hex_to_pod(additional_tx_key, tmp_additional_tx_key_pod))
        {
            setStatusError(string(tr("Failed to parse additional tx key: ")) + additional_tx_key);
            return;
        }
        additional_tx_keys_pod.push_back(std::move(tmp_additional_tx_key_pod));
    }

    boost::optional<cryptonote::account_public_address> single_destination_subaddress_pod = boost::none;
    cryptonote::address_parse_info info;
    if (!single_destination_subaddress.empty())
    {
        if (!cryptonote::get_account_address_from_str(info, m_wallet->nettype(), single_destination_subaddress))
        {
            setStatusError(string(tr("Failed to get account address from string: ")) + single_destination_subaddress);
            return;
        }
        if (!info.is_subaddress)
        {
            setStatusError(tr("given address is not a subaddress"));
            return;
        }
        single_destination_subaddress_pod = info.address;
    }

    try
    {
        boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
        m_wallet->set_tx_key(txid_pod, tx_key_pod, additional_tx_keys_pod, single_destination_subaddress_pod);
    }
    catch (const std::exception &e)
    {
        setStatusError(string(tr("Failed to set tx key: ")) + e.what());
    }
}
//-------------------------------------------------------------------------------------------------------------------
const std::pair<std::map<std::string, std::string>, std::vector<std::string>> WalletImpl::getAccountTags() const
{
    boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
    return m_wallet->get_account_tags();
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::setAccountTag(const std::set<uint32_t> &account_indices, const std::string &tag)
{
    clearStatus();

    try
    {
        boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
        m_wallet->set_account_tag(account_indices, tag);
    }
    catch (const std::exception &e)
    {
        setStatusError(string(tr("Failed to set account tag: ")) + e.what());
    }
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::setAccountTagDescription(const std::string &tag, const std::string &description)
{
    clearStatus();

    try
    {
        boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
        m_wallet->set_account_tag_description(tag, description);
    }
    catch (const std::exception &e)
    {
        setStatusError(string(tr("Failed to set account tag description: ")) + e.what());
    }
}
//-------------------------------------------------------------------------------------------------------------------
std::string WalletImpl::exportEnotesToStr(bool all, std::uint32_t start, std::uint32_t count) const
{
    clearStatus();
    if (checkBackgroundSync("cannot export enotes"))
        return "";
    if (m_wallet->key_on_device())
    {
        setStatusError(string(tr("Not supported on HW wallets.")));
        return "";
    }

    try
    {
        boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
        return m_wallet->export_outputs_to_str(all, start, count);
    }
    catch (const std::exception &e)
    {
        setStatusError(string(tr("Failed to export enotes to string: ")) + e.what());
    }
    return "";
}
//-------------------------------------------------------------------------------------------------------------------
std::size_t WalletImpl::importEnotesFromStr(const std::string &enotes_str)
{
    clearStatus();
    if (checkBackgroundSync("cannot import enotes"))
        return 0;
    if (m_wallet->key_on_device())
    {
        setStatusError(string(tr("Not supported on HW wallets.")));
        return 0;
    }

    try
    {
        boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
        return m_wallet->import_outputs_from_str(enotes_str);
    }
    catch (const std::exception &e)
    {
        setStatusError(string(tr("Failed to import enotes from string: ")) + e.what());
    }
    return 0;
}
//-------------------------------------------------------------------------------------------------------------------
std::uint64_t WalletImpl::getBlockchainHeightByDate(std::uint16_t year, std::uint8_t month, std::uint8_t day) const
{
    clearStatus();

    try
    {
        return m_wallet->get_blockchain_height_by_date(year, month, day);
    }
    catch (const std::exception &e)
    {
        setStatusError(string(tr("Failed to get blockchain height by date: ")) + e.what());
    }
    return 0;
}
//-------------------------------------------------------------------------------------------------------------------
std::vector<std::pair<std::uint64_t, std::uint64_t>> WalletImpl::estimateBacklog(const std::vector<std::pair<double, double>> &fee_levels) const
{
    clearStatus();

    try
    {
        return m_wallet->estimate_backlog(fee_levels);
    }
    catch (const std::exception &e)
    {
        setStatusError(string(tr("Failed to estimate backlog: ")) + e.what());
    }
    return { std::make_pair(0, 0) };
}
//-------------------------------------------------------------------------------------------------------------------
std::uint64_t WalletImpl::hashEnotes(std::uint64_t enote_idx, std::string &hash) const
{
    clearStatus();

    try
    {
        boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
        crypto::hash hash_pod;
        boost::optional<std::uint64_t> idx = enote_idx == 0 ? boost::none : boost::optional<std::uint64_t>(enote_idx);
        std::uint64_t current_height = m_wallet->hash_m_transfers(idx, hash_pod);
        hash = epee::string_tools::pod_to_hex(hash_pod);
        return current_height;
    }
    catch (const std::exception &e)
    {
        setStatusError(string(tr("Failed to hash enotes: ")) + e.what());
    }
    return 0;
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::finishRescanBcKeepKeyImages(std::uint64_t enote_idx, const std::string &hash)
{
    clearStatus();

    try
    {
        boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
        crypto::hash hash_pod;
        if (!epee::string_tools::hex_to_pod(hash, hash_pod))
            setStatusError(tr("Failed to parse hash"));
        else
            m_wallet->finish_rescan_bc_keep_key_images(enote_idx, hash_pod);
    }
    catch (const std::exception &e)
    {
        setStatusError(string(tr("Failed to finish rescan blockchain: ")) + e.what());
    }
}
//-------------------------------------------------------------------------------------------------------------------
std::vector<std::tuple<std::string, std::uint16_t, std::uint64_t>> WalletImpl::getPublicNodes(bool white_only /* = true */) const
{
    clearStatus();

    std::vector<cryptonote::public_node> public_nodes;
    std::vector<std::tuple<std::string, std::uint16_t, std::uint64_t>> public_nodes_out;
    try
    {
        public_nodes = m_wallet->get_public_nodes(white_only);
    }
    catch (const std::exception &e)
    {
        setStatusError(string(tr("Failed to get public nodes: ")) + e.what());
        return std::vector<std::tuple<std::string, std::uint16_t, std::uint64_t>>{};
    }

    for (auto pub_node : public_nodes)
        public_nodes_out.push_back(std::tuple<std::string, std::uint16_t, std::uint64_t>{pub_node.host, pub_node.rpc_port, pub_node.last_seen});

    return public_nodes_out;
}
//-------------------------------------------------------------------------------------------------------------------
std::pair<std::size_t, std::uint64_t> WalletImpl::estimateTxSizeAndWeight(bool use_rct, int n_inputs, int ring_size, int n_outputs, std::size_t extra_size) const
{
    clearStatus();

    try
    {
        return m_wallet->estimate_tx_size_and_weight(use_rct, n_inputs, ring_size, n_outputs, extra_size);
    }
    catch (const std::exception &e)
    {
        setStatusError(string(tr("Failed to estimate transaction size and weight: ")) + e.what());
    }
    return std::make_pair(0, 0);
}
//-------------------------------------------------------------------------------------------------------------------
std::uint64_t WalletImpl::importKeyImages(const std::vector<std::pair<std::string, std::string>> &signed_key_images, std::size_t offset, std::uint64_t &spent, std::uint64_t &unspent, bool check_spent)
{
    clearStatus();
    if (checkBackgroundSync("cannot import key images"))
        return false;
    if (check_spent && !trustedDaemon()) {
        setStatusError(tr("Key images can only be imported with a trusted daemon"));
        return false;
    }

    std::vector<std::pair<crypto::key_image, crypto::signature>> signed_key_images_pod;
    crypto::key_image tmp_key_image_pod;
    crypto::signature tmp_signature_pod{};

    signed_key_images_pod.reserve(signed_key_images.size());

    for (auto ski : signed_key_images)
    {
        if (!epee::string_tools::hex_to_pod(ski.first, tmp_key_image_pod))
        {
            setStatusError(string(tr("Failed to parse key image: ")) + ski.first);
            return 0;
        }
        if (!epee::string_tools::hex_to_pod(ski.second, tmp_signature_pod))
        {
            setStatusError(string(tr("Failed to parse signature: ")) + ski.second);
            return 0;
        }
        signed_key_images_pod.push_back(std::make_pair(tmp_key_image_pod, tmp_signature_pod));
    }

    try
    {
        boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
        return m_wallet->import_key_images(signed_key_images_pod, offset, spent, unspent, check_spent);
    }
    catch (const std::exception &e)
    {
        setStatusError(string(tr("Failed to import key images: ")) + e.what());
    }
    return 0;
}
//-------------------------------------------------------------------------------------------------------------------
bool WalletImpl::getAllowMismatchedDaemonVersion() const
{
    return m_wallet->is_mismatched_daemon_version_allowed();
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::setAllowMismatchedDaemonVersion(bool allow_mismatch)
{
    m_wallet->allow_mismatched_daemon_version(allow_mismatch);
}
//-------------------------------------------------------------------------------------------------------------------
std::string WalletImpl::getDeviceDerivationPath() const
{
    return m_wallet->device_derivation_path();
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::setDeviceDerivationPath(std::string device_derivation_path)
{
    m_wallet->device_derivation_path(device_derivation_path);
}
//-------------------------------------------------------------------------------------------------------------------
bool WalletImpl::verifyPassword(const std::string_view &password)
{
    boost::lock_guard<boost::mutex> guarg(m_verifyPasswordMutex);
    clearStatus();

    bool r = false;
    bool was_locked = false;

    if (m_wallet->is_keys_file_locked())
    {
        was_locked = true;
        m_wallet->unlock_keys_file();
    }

    try
    {
        bool no_spend_key = getDeviceState().protocol == DeviceState::DeviceProtocol::DeviceProtocol_Cold || watchOnly() || multisig().isMultisig || isBackgroundWallet();
        r = tools::wallet2::verify_password(keysFilename(),
                                            epee::wipeable_string(password.data(), password.size()),
                                            no_spend_key,
                                            m_wallet->get_account().get_device(),
                                            m_kdf_rounds);
    }
    catch (const std::exception &e)
    {
        setStatusError(string(tr("Failed to verify password: ")) + e.what());
    }

    if (was_locked)
        m_wallet->lock_keys_file();

    if (!r)
        setStatusError(tr("invalid password"));

    return r;
}
//-------------------------------------------------------------------------------------------------------------------
std::uint64_t WalletImpl::getMinRingSize() const
{
    clearStatus();
    try { return m_wallet->get_min_ring_size(); }
    catch (const std::exception &e)
    { setStatusError(std::string(tr("failed to get min ring size: ")) + e.what()); }
    return 0;
}
std::uint64_t WalletImpl::getMaxRingSize() const
{
    clearStatus();
    try { return m_wallet->get_max_ring_size(); }
    catch (const std::exception &e)
    { setStatusError(std::string(tr("failed to get max ring size: ")) + e.what()); }
    return 0;
}
std::uint64_t WalletImpl::adjustMixin(const std::uint64_t fake_outs_count) const
{
    clearStatus();
    try { return m_wallet->adjust_mixin(fake_outs_count); }
    catch (const std::exception &e)
    { setStatusError(std::string(tr("failed to adjust mixin: ")) + e.what()); }
    return 0;
}
//-------------------------------------------------------------------------------------------------------------------
std::uint64_t WalletImpl::getDaemonAdjustedTime() const
{
    clearStatus();
    try { return m_wallet->get_daemon_adjusted_time(); }
    catch (const std::exception &e)
    { setStatusError(std::string(tr("failed to get daemon adjusted time: ")) + e.what()); }
    return 0;
}
//-------------------------------------------------------------------------------------------------------------------
std::uint64_t WalletImpl::getLastBlockReward() const
{
    return m_wallet->get_last_block_reward();
}
//-------------------------------------------------------------------------------------------------------------------
bool WalletImpl::hasUnknownKeyImages() const
{
    boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
    return m_wallet->has_unknown_key_images();
}
//-------------------------------------------------------------------------------------------------------------------
bool WalletImpl::getExplicitRefreshFromBlockHeight() const
{
    return m_wallet->explicit_refresh_from_block_height();
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::setExplicitRefreshFromBlockHeight(bool do_explicit_refresh)
{
    m_wallet->explicit_refresh_from_block_height(do_explicit_refresh);
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::setTxNotify(const std::string &tx_notify)
{
    m_wallet->set_tx_notify(std::shared_ptr<tools::Notify>(new tools::Notify(tx_notify.c_str())));
}
//-------------------------------------------------------------------------------------------------------------------
// Wallet Settings getter/setter
//-------------------------------------------------------------------------------------------------------------------
std::string WalletImpl::getSeedLanguage() const
{
    return m_wallet->get_seed_language();
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::setSeedLanguage(const std::string &arg)
{
    if (checkBackgroundSync("cannot set seed language"))
        return;

    if (arg.empty() || crypto::ElectrumWords::is_valid_language(arg, m_wallet->is_polyseed()))
        m_wallet->set_seed_language(arg);
    else
        setStatusError(string(tr("Failed to set seed language. Language not valid: ")) + arg);
}
//-------------------------------------------------------------------------------------------------------------------
bool WalletImpl::getAlwaysConfirmTransfers() const
{
    return m_wallet->always_confirm_transfers();
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::setAlwaysConfirmTransfers(bool do_always_confirm)
{
    m_wallet->always_confirm_transfers(do_always_confirm);
}
//-------------------------------------------------------------------------------------------------------------------
bool WalletImpl::getPrintRingMembers() const
{
    return m_wallet->print_ring_members();
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::setPrintRingMembers(bool do_print_ring_members)
{
    m_wallet->print_ring_members(do_print_ring_members);
}
//-------------------------------------------------------------------------------------------------------------------
bool WalletImpl::getStoreTxInfo() const
{
    return m_wallet->store_tx_info();
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::setStoreTxInfo(bool do_store_tx_info)
{
    m_wallet->store_tx_info(do_store_tx_info);
}
//-------------------------------------------------------------------------------------------------------------------
bool WalletImpl::getAutoRefresh() const
{
    return m_wallet->auto_refresh();
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::setAutoRefresh(bool do_auto_refresh)
{
    m_wallet->auto_refresh(do_auto_refresh);
}
//-------------------------------------------------------------------------------------------------------------------
Wallet::RefreshType WalletImpl::getRefreshType() const
{
    return static_cast<Wallet::RefreshType>(m_wallet->get_refresh_type());
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::setRefreshType(Wallet::RefreshType refresh_type)
{
    m_wallet->set_refresh_type(static_cast<tools::wallet2::RefreshType>(refresh_type));
}
//-------------------------------------------------------------------------------------------------------------------
std::uint32_t WalletImpl::getDefaultPriority() const
{
    return tools::fee_priority_utilities::as_integral(m_wallet->get_default_priority());
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::setDefaultPriority(std::uint32_t default_priority)
{
    m_wallet->set_default_priority(tools::fee_priority_utilities::from_integral(default_priority));
}
//-------------------------------------------------------------------------------------------------------------------
Wallet::AskPasswordType WalletImpl::getAskPasswordType() const
{
    return static_cast<AskPasswordType>(m_wallet->ask_password());
}
//-------------------------------------------------------------------------------------------------------------------
bool WalletImpl::setAskPasswordType(AskPasswordType ask_password_type, const std::string_view &password /* = "" */)
{
    boost::lock_guard<boost::recursive_mutex> guarg(m_refreshMutex2);
    const AskPasswordType cur_ask = getAskPasswordType();
    std::optional<std::unique_lock<std::recursive_timed_mutex>> key_encryption_lock = std::nullopt;
    // we only care about the lock here
    (void)m_wallet->is_key_encryption_enabled_try_with_lock(key_encryption_lock);
    if (!m_wallet->is_unattended() && !watchOnly() && !isBackgroundWallet())
    {
        if (!verifyPassword(password))
            return false;
        if (!key_encryption_lock)
        {
            setStatusError(tr("failed to acquire key encryption lock"));
            return false;
        }
        try {
            if (cur_ask == Wallet::AskPasswordType::AskPassword_ToDecrypt && ask_password_type != Wallet::AskPasswordType::AskPassword_ToDecrypt)
                m_wallet->decrypt_keys(epee::wipeable_string(password.data(), password.size()));
            else if (cur_ask != Wallet::AskPasswordType::AskPassword_ToDecrypt && ask_password_type == Wallet::AskPasswordType::AskPassword_ToDecrypt)
                m_wallet->encrypt_keys(epee::wipeable_string(password.data(), password.size()));
        }
        catch (const std::exception &e)
        {
            setStatusError(std::string(tr("failed to set ask_password_type: ")) + e.what());
            return false;
        }
    }

    m_wallet->ask_password(static_cast<tools::wallet2::AskPasswordType>(ask_password_type));
    return true;
}
//-------------------------------------------------------------------------------------------------------------------
std::uint64_t WalletImpl::getMaxReorgDepth() const
{
    return m_wallet->max_reorg_depth();
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::setMaxReorgDepth(std::uint64_t max_reorg_depth)
{
    m_wallet->max_reorg_depth(max_reorg_depth);
}
//-------------------------------------------------------------------------------------------------------------------
std::uint32_t WalletImpl::getMinOutputCount() const
{
    return m_wallet->get_min_output_count();
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::setMinOutputCount(std::uint32_t min_output_count)
{
    m_wallet->set_min_output_count(min_output_count);
}
//-------------------------------------------------------------------------------------------------------------------
std::uint64_t WalletImpl::getMinOutputValue() const
{
    return m_wallet->get_min_output_value();
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::setMinOutputValue(std::uint64_t min_output_value)
{
    m_wallet->set_min_output_value(min_output_value);
}
//-------------------------------------------------------------------------------------------------------------------
bool WalletImpl::getMergeDestinations() const
{
    return m_wallet->merge_destinations();
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::setMergeDestinations(bool do_merge_destinations)
{
    m_wallet->merge_destinations(do_merge_destinations);
}
//-------------------------------------------------------------------------------------------------------------------
bool WalletImpl::getConfirmBacklog() const
{
    return m_wallet->confirm_backlog();
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::setConfirmBacklog(bool do_confirm_backlog)
{
    m_wallet->confirm_backlog(do_confirm_backlog);
}
//-------------------------------------------------------------------------------------------------------------------
std::uint32_t WalletImpl::getConfirmBacklogThreshold() const
{
    return m_wallet->get_confirm_backlog_threshold();
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::setConfirmBacklogThreshold(std::uint32_t confirm_backlog_threshold)
{
    m_wallet->set_confirm_backlog_threshold(confirm_backlog_threshold);
}
//-------------------------------------------------------------------------------------------------------------------
bool WalletImpl::getConfirmExportOverwrite() const
{
    return m_wallet->confirm_export_overwrite();
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::setConfirmExportOverwrite(bool do_confirm_export_overwrite)
{
    m_wallet->confirm_export_overwrite(do_confirm_export_overwrite);
}
//-------------------------------------------------------------------------------------------------------------------
uint64_t WalletImpl::getRefreshFromBlockHeight() const
{
    return m_wallet->get_refresh_from_block_height();
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::setRefreshFromBlockHeight(uint64_t refresh_from_block_height)
{
    if (checkBackgroundSync("cannot change refresh height"))
        return;
    m_wallet->set_refresh_from_block_height(refresh_from_block_height);
}
//-------------------------------------------------------------------------------------------------------------------
bool WalletImpl::getAutoLowPriority() const
{
    return m_wallet->auto_low_priority();
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::setAutoLowPriority(bool use_auto_low_priority)
{
    m_wallet->auto_low_priority(use_auto_low_priority);
}
//-------------------------------------------------------------------------------------------------------------------
bool WalletImpl::getSegregatePreForkOutputs() const
{
    return m_wallet->segregate_pre_fork_outputs();
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::setSegregatePreForkOutputs(bool do_segregate)
{
    m_wallet->segregate_pre_fork_outputs(do_segregate);
}
//-------------------------------------------------------------------------------------------------------------------
bool WalletImpl::getKeyReuseMitigation2() const
{
    return m_wallet->key_reuse_mitigation2();
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::setKeyReuseMitigation2(bool mitigation)
{
    m_wallet->key_reuse_mitigation2(mitigation);
}
//-------------------------------------------------------------------------------------------------------------------
std::pair<std::uint32_t, std::uint32_t> WalletImpl::getSubaddressLookahead() const
{
    return m_wallet->get_subaddress_lookahead();
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::setSubaddressLookahead(uint32_t major, uint32_t minor)
{
    clearStatus();
    try {
        m_wallet->set_subaddress_lookahead(major, minor);
    }
    catch (const std::exception &e) {
        setStatusError((boost::format(tr("failed to set subaddresss lookahead: %s")) % e.what()).str());
    }
}
//-------------------------------------------------------------------------------------------------------------------
std::uint64_t WalletImpl::getSegregationHeight() const
{
    return m_wallet->segregation_height();
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::setSegregationHeight(std::uint64_t height)
{
    m_wallet->segregation_height(height);
}
//-------------------------------------------------------------------------------------------------------------------
bool WalletImpl::getIgnoreFractionalOutputs() const
{
    return m_wallet->ignore_fractional_outputs();
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::setIgnoreFractionalOutputs(bool do_ignore_fractional_outputs)
{
    m_wallet->ignore_fractional_outputs(do_ignore_fractional_outputs);
}
//-------------------------------------------------------------------------------------------------------------------
std::uint64_t WalletImpl::getIgnoreOutputsAbove() const
{
    return m_wallet->ignore_outputs_above();
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::setIgnoreOutputsAbove(std::uint64_t ignore_outputs_above)
{
    m_wallet->ignore_outputs_above(ignore_outputs_above);
}
//-------------------------------------------------------------------------------------------------------------------
std::uint64_t WalletImpl::getIgnoreOutputsBelow() const
{
    return m_wallet->ignore_outputs_below();
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::setIgnoreOutputsBelow(std::uint64_t ignore_outputs_below)
{
    m_wallet->ignore_outputs_below(ignore_outputs_below);
}
//-------------------------------------------------------------------------------------------------------------------
bool WalletImpl::getTrackUses() const
{
    return m_wallet->track_uses();
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::setTrackUses(bool do_track_uses)
{
    m_wallet->track_uses(do_track_uses);
}
//-------------------------------------------------------------------------------------------------------------------
Wallet::BackgroundMiningSetupType WalletImpl::getSetupBackgroundMining() const
{
    return static_cast<Wallet::BackgroundMiningSetupType>(m_wallet->setup_background_mining());
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::setSetupBackgroundMining(Wallet::BackgroundMiningSetupType background_mining_setup)
{
    m_wallet->setup_background_mining(static_cast<tools::wallet2::BackgroundMiningSetupType>(background_mining_setup));
}
//-------------------------------------------------------------------------------------------------------------------
std::string WalletImpl::getDeviceName() const
{
    return m_wallet->device_name();
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::setDeviceName(const std::string &device_name)
{
    m_wallet->device_name(device_name);
}
//-------------------------------------------------------------------------------------------------------------------
Wallet::ExportFormat WalletImpl::getExportFormat() const
{
    return static_cast<Wallet::ExportFormat>(m_wallet->export_format());
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::setExportFormat(Wallet::ExportFormat export_format)
{
    return m_wallet->set_export_format(static_cast<tools::wallet2::ExportFormat>(export_format));
}
//-------------------------------------------------------------------------------------------------------------------
bool WalletImpl::getShowWalletNameWhenLocked() const
{
    return m_wallet->show_wallet_name_when_locked();
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::setShowWalletNameWhenLocked(bool do_show_wallet_name)
{
    m_wallet->show_wallet_name_when_locked(do_show_wallet_name);
}
//-------------------------------------------------------------------------------------------------------------------
std::uint32_t WalletImpl::getInactivityLockTimeout() const
{
    return m_wallet->inactivity_lock_timeout();
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::setInactivityLockTimeout(std::uint32_t seconds)
{
    m_wallet->inactivity_lock_timeout(seconds);
}
//-------------------------------------------------------------------------------------------------------------------
bool WalletImpl::getEnableMultisig() const
{
    return m_wallet->is_multisig_enabled();
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::setEnableMultisig(bool do_enable_multisig)
{
    m_wallet->enable_multisig(do_enable_multisig);
}
//-------------------------------------------------------------------------------------------------------------------
bool WalletImpl::getEnableDNS() const
{
    return m_wallet->is_dns_enabled();
}
//-------------------------------------------------------------------------------------------------------------------
void WalletImpl::setEnableDNS(bool do_enable_dns)
{
    m_wallet->enable_dns(do_enable_dns);
}
//-------------------------------------------------------------------------------------------------------------------

//-------------------------------------------------------------------------------------------------------------------
// PRIVATE
//-------------------------------------------------------------------------------------------------------------------
std::string WalletImpl::getPaymentIdFromExtra(const std::vector<std::uint8_t> &tx_extra) const
{
    std::vector<tx_extra_field> tx_extra_fields;
    parse_tx_extra(tx_extra, tx_extra_fields); // failure ok
    tx_extra_nonce extra_nonce;
    tx_extra_pub_key extra_pub_key;
    crypto::hash8 payment_id8 = crypto::null_hash8;
    crypto::hash payment_id = crypto::null_hash;
    if (find_tx_extra_field_by_type(tx_extra_fields, extra_pub_key))
    {
        const crypto::public_key &tx_pub_key = extra_pub_key.pub_key;
        if (find_tx_extra_field_by_type(tx_extra_fields, extra_nonce))
        {
            if (get_encrypted_payment_id_from_tx_extra_nonce(extra_nonce.nonce, payment_id8))
            {
                m_wallet->get_account().get_device().decrypt_payment_id(payment_id8, tx_pub_key, m_wallet->get_account().get_keys().m_view_secret_key);
                return epee::string_tools::pod_to_hex(payment_id8);
            }
            else if (cryptonote::get_payment_id_from_tx_extra_nonce(extra_nonce.nonce, payment_id))
            {
                return epee::string_tools::pod_to_hex(payment_id);
            }
        }
    }
    return std::string();
}
//-------------------------------------------------------------------------------------------------------------------
bool WalletImpl::statusOk() const
{
    boost::lock_guard<boost::mutex> l(m_statusMutex);
    return m_status == Status_Ok;
}
//-------------------------------------------------------------------------------------------------------------------
std::unique_ptr<TransactionDescription> WalletImpl::getTxDescription(const std::vector<tools::wallet2::tx_construction_data> &cds, const std::vector<std::uint64_t> &tx_weights, int &error_code_out, std::string &error_msg_out) const
{
    error_code_out = Status_Ok;
    error_msg_out = "";

    std::unique_ptr<TransactionDescription> tx_desc{new TransactionDescription{}};
    TxSummary &tx_sum = tx_desc->tx_summary;
    // init summary
    tx_sum = TxSummary{
        /* amount_in */ 0,
        /* amount_out */ 0,
        /* recipients */ {},
        /* change_amount */ 0,
        /* change_address */ "",
        /* fee */ 0
    };

    if (!tx_weights.empty() && tx_weights.size() != cds.size())
    {
        error_code_out = Status_Error;
        error_msg_out = tr("Size of tx_weights does not match size of tx_construction_data");
        return nullptr;
    }
    try
    {
        std::unordered_map<cryptonote::account_public_address, std::pair<std::string, uint64_t>> tx_dests;
        std::unordered_map<cryptonote::account_public_address, std::pair<std::string, uint64_t>> all_dests;
        int first_known_non_zero_change_index = -1;

        // construction data per tx
        for (size_t n = 0; n < cds.size(); ++n)
        {
            const tools::wallet2::tx_construction_data &cd = cds[n];
            // init construction data entry
            tx_desc->tx_descriptions.push_back({
                /* amount_in */ 0,
                /* amount_out */ 0,
                /* ring_size */ numeric_limits<std::uint32_t>::max(),
                /* unlock_time */ 0,
                /* sources */ {},
                /* recipients */ {},
                /* payment_id */ "",
                /* change_amount */ 0,
                /* change_address */ "",
                /* fee */ 0,
                /* weight */ 0,
                /* dummy_outputs */ 0,
                /* extra */ ""}
            );
            TxDescriptionSingle &desc = tx_desc->tx_descriptions.back();

            // Clear the recipients collection ready for this loop iteration
            tx_dests.clear();

            // get payment id from tx extra
            std::vector<cryptonote::tx_extra_field> tx_extra_fields;
            bool has_encrypted_payment_id = false;
            crypto::hash8 payment_id8 = crypto::null_hash8;
            if (cryptonote::parse_tx_extra(cd.extra, tx_extra_fields))
            {
                cryptonote::tx_extra_nonce extra_nonce;
                if (find_tx_extra_field_by_type(tx_extra_fields, extra_nonce))
                {
                    crypto::hash payment_id;
                    if(cryptonote::get_encrypted_payment_id_from_tx_extra_nonce(extra_nonce.nonce, payment_id8))
                    {
                        if (payment_id8 != crypto::null_hash8)
                        {
                            desc.payment_id = epee::string_tools::pod_to_hex(payment_id8);
                            has_encrypted_payment_id = true;
                        }
                    }
                    else if (cryptonote::get_payment_id_from_tx_extra_nonce(extra_nonce.nonce, payment_id))
                    {
                        desc.payment_id = epee::string_tools::pod_to_hex(payment_id);
                    }
                }
            }

            // fill sources
            for (size_t s = 0; s < cd.sources.size(); ++s)
            {
                const cryptonote::tx_source_entry &src_in = cd.sources[s];
                const cryptonote::tx_source_entry::output_entry &real_ring_member = src_in.outputs.at(src_in.real_output);
                TxSource &src_out = desc.sources.emplace_back();
                src_out.amount = src_in.amount;
                src_out.global_index = real_ring_member.first;
                src_out.rct = src_in.rct;
                src_out.pubkey = epee::string_tools::pod_to_hex(real_ring_member.second);
                desc.amount_in += src_in.amount;
                size_t ring_size = src_in.outputs.size();
                if (ring_size < desc.ring_size)
                    desc.ring_size = ring_size;
            }

            // fill destinations
            for (size_t d = 0; d < cd.splitted_dsts.size(); ++d)
            {
                const cryptonote::tx_destination_entry &entry = cd.splitted_dsts[d];
                std::string address = cryptonote::get_account_address_as_str(static_cast<cryptonote::network_type>(nettype()), entry.is_subaddress, entry.addr);
                if (has_encrypted_payment_id && !entry.is_subaddress)
                    address = cryptonote::get_account_integrated_address_as_str(static_cast<cryptonote::network_type>(nettype()), entry.addr, payment_id8);
                auto i = tx_dests.find(entry.addr);
                if (i == tx_dests.end())
                    tx_dests.insert(std::make_pair(entry.addr, std::make_pair(address, entry.amount)));
                else
                    i->second.second += entry.amount;
                desc.amount_out += entry.amount;
            }

            // handle change amount
            if (cd.change_dts.amount > 0)
            {
                auto it = tx_dests.find(cd.change_dts.addr);
                if (it == tx_dests.end())
                {
                    error_code_out = Status_Error;
                    error_msg_out = "Claimed change does not go to a paid address";
                    return nullptr;
                }
                if (it->second.second < cd.change_dts.amount)
                {
                    error_code_out = Status_Error;
                    error_msg_out = "Claimed change is larger than payment to the change address";
                    return nullptr;
                }
                if (cd.change_dts.amount > 0)
                {
                    if (first_known_non_zero_change_index == -1)
                        first_known_non_zero_change_index = n;
                    const tools::wallet2::tx_construction_data &cdn = cds[first_known_non_zero_change_index];
                    if (memcmp(&cd.change_dts.addr, &cdn.change_dts.addr, sizeof(cd.change_dts.addr)))
                    {
                        error_code_out = Status_Error;
                        error_msg_out = "Change goes to more than one address";
                        return nullptr;
                    }
                }
                desc.change_amount += cd.change_dts.amount;
                it->second.second -= cd.change_dts.amount;
                if (it->second.second == 0)
                    tx_dests.erase(cd.change_dts.addr);
            }

            // separate dummy outputs from real outputs
            for (auto i = tx_dests.begin(); i != tx_dests.end(); ++i)
            {
                if (i->second.second > 0)
                {
                    desc.recipients.push_back({i->second.first, i->second.second});
                    auto it_in_all = all_dests.find(i->first);
                    if (it_in_all == all_dests.end())
                        all_dests.insert(std::make_pair(i->first, i->second));
                    else
                        it_in_all->second.second += i->second.second;
                }
                else
                    ++desc.dummy_outputs;
            }

            // set change address
            if (desc.change_amount > 0)
            {
                desc.change_address = get_account_address_as_str(static_cast<cryptonote::network_type>(nettype()), cd.subaddr_account > 0, cd.change_dts.addr);
                tx_sum.change_address = desc.change_address;
            }

            desc.fee = desc.amount_in - desc.amount_out;
            // An unsigned txset does not contain a transaction with an exact weight yet.
            if (!tx_weights.empty())
                desc.weight = tx_weights[n];
            desc.unlock_time = cd.unlock_time;
            desc.extra = epee::to_hex::string({cd.extra.data(), cd.extra.size()});

            // Update summary items
            tx_sum.amount_in += desc.amount_in;
            tx_sum.amount_out += desc.amount_out;
            tx_sum.change_amount += desc.change_amount;
            tx_sum.fee += desc.fee;
        }

        // Populate the summary recipients list
        for (auto i = all_dests.begin(); i != all_dests.end(); ++i)
        {
            tx_sum.recipients.push_back({i->second.first, i->second.second});
        }
    }
    catch (const std::exception &e)
    {
        error_code_out = Status_Error;
        error_msg_out = "failed to describe transfer";
        return nullptr;
    }
    return tx_desc;
}
//-------------------------------------------------------------------------------------------------------------------


} // namespace

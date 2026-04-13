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


#include "wallet_manager.h"
#include "misc_language.h"
#include "rpc/core_rpc_server_commands_defs.h"
#include "wallet.h"
#include "common_defines.h"
#include "common/dns_utils.h"
#include "common/util.h"
#include "common/updates.h"
#include "crypto/crypto.h"
#include "version.h"
#include "net/http_client.h"
#include <boost/filesystem.hpp>
#include <boost/regex.hpp>

#undef MONERO_DEFAULT_LOG_CATEGORY
#define MONERO_DEFAULT_LOG_CATEGORY "WalletAPI"

namespace {
inline std::string interpret_rpc_response(bool trusted_daemon, bool ok, const std::string& status)
{
    std::string err = status == CORE_RPC_STATUS_OK ? ""
                      : cryptonote::get_rpc_status(trusted_daemon, status);
    if (ok)
    {
        if (status == CORE_RPC_STATUS_BUSY)
            err = tr("daemon is busy. Please try again later.");
    }
    else
        err = tr("possibly lost connection to daemon");
    return err;
}
} // namespace

namespace Monero {

WalletManager::~WalletManager()
{}

WalletManagerImpl::~WalletManagerImpl()
{}

WalletManagerImpl::WalletManagerImpl()
    : m_trusted_daemon(false)
    , m_daemon_ssl_options(std::nullopt)
{
    tools::set_strict_default_file_permissions(true);
}

Wallet *WalletManagerImpl::createWallet(const std::string &path, const std::string &password,
                                    const std::string &language, NetworkType nettype, uint64_t kdf_rounds,
                                    const bool create_address_file /* = false */,
                                    const bool non_deterministic /* = false */,
                                    const bool unattended /* = true */)
{
    setErrorString("");
    std::unique_ptr<WalletImpl> wallet {new WalletImpl(nettype, kdf_rounds, unattended)};

    wallet->create(path, password, language, create_address_file, non_deterministic);
    return wallet.release();
}

Wallet *WalletManagerImpl::openWallet(const std::string &path, const std::string &password, NetworkType nettype, uint64_t kdf_rounds, WalletListener * listener, const bool unattended /* = true */)
{
    WalletImpl * wallet = new WalletImpl(nettype, kdf_rounds, unattended);
    wallet->setListener(listener);
    if (listener){
        listener->onSetWallet(wallet);
    }

    wallet->open(path, password);
    //Refresh addressBook
    wallet->addressBook()->refresh(); 
    return wallet;
}

Wallet *WalletManagerImpl::recoveryWallet(const std::string &path, const std::string &mnemonic, NetworkType nettype, uint64_t restoreHeight)
{
    return recoveryWallet(path, "", mnemonic, nettype, restoreHeight);
}

Wallet *WalletManagerImpl::createWalletFromKeys(const std::string &path,
                                                const std::string &language,
                                                NetworkType nettype,
                                                uint64_t restoreHeight,
                                                const std::string &addressString,
                                                const std::string &viewKeyString,
                                                const std::string &spendKeyString)
{
    return createWalletFromKeys(path, "", language, nettype, restoreHeight,
                                addressString, viewKeyString, spendKeyString);
}

Wallet *WalletManagerImpl::recoveryWallet(const std::string &path,
                                                const std::string &password,
                                                const std::string &mnemonic,
                                                NetworkType nettype,
                                                uint64_t restoreHeight,
                                                uint64_t kdf_rounds,
                                                const std::string &seed_offset/* = {}*/,
                                                const std::string &seed_language /* = {} */,
                                                const bool create_address_file /* = false */,
                                                const bool unattended /* = true */)
{
    WalletImpl * wallet = new WalletImpl(nettype, kdf_rounds, unattended);
    if(restoreHeight > 0){
        wallet->setRefreshFromBlockHeight(restoreHeight);
    }
    wallet->recover(path, password, mnemonic, seed_offset, seed_language, create_address_file);
    return wallet;
}

Wallet *WalletManagerImpl::createWalletFromKeys(const std::string &path,
                                                const std::string &password,
                                                const std::string &language,
                                                NetworkType nettype, 
                                                uint64_t restoreHeight,
                                                const std::string &addressString,
                                                const std::string &viewKeyString,
                                                const std::string &spendKeyString,
                                                uint64_t kdf_rounds,
                                                const bool create_address_file /* = false */,
                                                const bool unattended /* = true */)
{
    WalletImpl * wallet = new WalletImpl(nettype, kdf_rounds, unattended);
    if(restoreHeight > 0){
        wallet->setRefreshFromBlockHeight(restoreHeight);
    }
    wallet->recoverFromKeysWithPassword(path, password, language, addressString, viewKeyString, spendKeyString, create_address_file);
    return wallet;
}

Wallet *WalletManagerImpl::createWalletFromJson(const std::string &json_file_path,
                                                NetworkType nettype,
                                                std::string &pw_out,
                                                uint64_t kdf_rounds /* = 1 */,
                                                const bool unattended /* = true */)
{
    WalletImpl * wallet = new WalletImpl(nettype, kdf_rounds, unattended);
    wallet->createFromJson(json_file_path, pw_out);
    return wallet;
}
Wallet *WalletManagerImpl::createWalletFromMultisigSeed(const std::string &path,
                                                        const std::string &password,
                                                        const std::string &language,
                                                        NetworkType nettype,
                                                        uint64_t restoreHeight,
                                                        const std::string &multisig_seed,
                                                        const std::string seed_pass /* = "" */,
                                                        uint64_t kdf_rounds /* = 1 */,
                                                        const bool create_address_file /* = false */,
                                                        const bool unattended /* = true */)
{
    WalletImpl * wallet = new WalletImpl(nettype, kdf_rounds, unattended);
    if(restoreHeight > 0){
        wallet->setRefreshFromBlockHeight(restoreHeight);
    }
    wallet->recoverFromMultisigSeed(path, password, language, multisig_seed, seed_pass, create_address_file);
    return wallet;
}

Wallet *WalletManagerImpl::createWalletFromDevice(const std::string &path,
                                                  const std::string &password,
                                                  NetworkType nettype,
                                                  const std::string &deviceName,
                                                  uint64_t restoreHeight,
                                                  const std::string &subaddressLookahead,
                                                  uint64_t kdf_rounds,
                                                  WalletListener * listener,
                                                  const std::string device_derivation_path /* = "" */,
                                                  const bool create_address_file /* = false */,
                                                  const bool unattended /* = true */)
{
    WalletImpl * wallet = new WalletImpl(nettype, kdf_rounds, unattended);
    wallet->setListener(listener);
    if (listener){
        listener->onSetWallet(wallet);
    }

    if (!device_derivation_path.empty())
        wallet->setDeviceDerivationPath(device_derivation_path);

    if(restoreHeight > 0){
        wallet->setRefreshFromBlockHeight(restoreHeight);
    } else {
        wallet->setRefreshFromBlockHeight(wallet->estimateBlockChainHeight());
    }
    auto lookahead = tools::parse_subaddress_lookahead(subaddressLookahead);
    if (lookahead)
    {
        wallet->setSubaddressLookahead(lookahead->first, lookahead->second);
    }
    wallet->recoverFromDevice(path, password, deviceName, create_address_file);
    return wallet;
}

Wallet *WalletManagerImpl::createWalletFromPolyseed(const std::string &path, const std::string &password, NetworkType nettype,
                                                    const std::string &mnemonic, const std::string &passphrase,
                                                    bool newWallet /* = true */,
                                                    uint64_t restoreHeight /* = 0 */,
                                                    uint64_t kdf_rounds /* = 1 */,
                                                    const bool create_address_file /* = false */,
                                                    const bool unattended /* = true */)
{
    WalletImpl * wallet = new WalletImpl(nettype, kdf_rounds, unattended);
    wallet->createFromPolyseed(path, password, mnemonic, passphrase, newWallet, restoreHeight, create_address_file);
    return wallet;
}

bool WalletManagerImpl::closeWallet(Wallet *wallet, bool store /* = true */, bool do_delete_pointer /* = true */)
{
    setErrorString("");
    WalletImpl * wallet_ = dynamic_cast<WalletImpl*>(wallet);
    if (!wallet_)
        return false;
    if (!do_delete_pointer)
    {
        // unset callback manually
        wallet_->pauseRefresh();
        wallet_->stopRefresh();
        boost::lock_guard<boost::recursive_mutex> l(wallet_->m_refreshMutex2);
        wallet_->m_wallet->callback(NULL);
    }
    bool result = wallet_->close(store);
    if (!result) {
        setErrorString(wallet_->errorString());
    } else if (do_delete_pointer) {
        delete wallet_;
    }
    return result;
}

bool WalletManagerImpl::walletExists(const std::string &path)
{
    bool keys_file_exists;
    bool wallet_file_exists;
    tools::wallet2::wallet_exists(path, keys_file_exists, wallet_file_exists);
    if(keys_file_exists){
        return true;
    }
    return false;
}

bool WalletManagerImpl::verifyWalletPassword(const std::string &keys_file_name, const std::string &password, bool no_spend_key, uint64_t kdf_rounds) const
{
	    return tools::wallet2::verify_password(keys_file_name, password, no_spend_key, hw::get_device("default"), kdf_rounds);
}

bool WalletManagerImpl::queryWalletDevice(Wallet::Device& device_type, const std::string &keys_file_name, const std::string &password, uint64_t kdf_rounds) const
{
    hw::device::device_type type;
    bool r = tools::wallet2::query_device(type, keys_file_name, password, kdf_rounds);
    device_type = static_cast<Wallet::Device>(type);
    return r;
}

std::vector<std::string> WalletManagerImpl::findWallets(const std::string &path)
{
    std::vector<std::string> result;
    boost::filesystem::path work_dir(path);
    // return empty result if path doesn't exist
    if(!boost::filesystem::is_directory(path)){
        return result;
    }
    const boost::regex wallet_rx("(.*)\\.(keys)$"); // searching for <wallet_name>.keys files
    boost::filesystem::recursive_directory_iterator end_itr; // Default ctor yields past-the-end
    for (boost::filesystem::recursive_directory_iterator itr(path); itr != end_itr; ++itr) {
        // Skip if not a file
        if (!boost::filesystem::is_regular_file(itr->status()))
            continue;
        boost::smatch what;
        std::string filename = itr->path().filename().string();

        LOG_PRINT_L3("Checking filename: " << filename);

        bool matched = boost::regex_match(filename, what, wallet_rx);
        if (matched) {
            // if keys file found, checking if there's wallet file itself
            std::string wallet_file = (itr->path().parent_path() /= what[1].str()).string();
            if (boost::filesystem::exists(wallet_file)) {
                LOG_PRINT_L3("Found wallet: " << wallet_file);
                result.push_back(wallet_file);
            }
        }
    }
    return result;
}

std::string WalletManagerImpl::errorString() const
{
    boost::lock_guard<boost::mutex> l(m_statusMutex);
    return m_errorString;
}

void WalletManagerImpl::setErrorString(const std::string& message) const
{
    boost::lock_guard<boost::mutex> l(m_statusMutex);
    m_errorString = message;
}

bool WalletManagerImpl::setDaemon(Wallet *wallet,
        const std::string &daemon_address,
        const std::string &daemon_username /* = "" */,
        const std::string &daemon_password /* = "" */,
        bool trusted_daemon /* = false */,
        const SSLOptions &ssl_options /* = {} */,
        const std::string &proxy /* = "" */)
{
    setErrorString("");
    if (wallet && dynamic_cast<WalletImpl *>(wallet)->m_wallet->is_offline())
    {
      setErrorString(tr("wallet is offline"));
      return false;
    }
    epee::net_utils::http::url_content parsed{};
    if (!daemon_address.empty() &&
        (!epee::net_utils::parse_url(daemon_address, parsed) ||
         std::any_of(parsed.host.begin(), parsed.host.end(), [](unsigned char c) { return c <= ' ' || c == 0x7f; })))
    {
      setErrorString(tr("Failed to parse daemon address"));
      return false;
    }

    epee::net_utils::ssl_options_t ssl{epee::net_utils::ssl_support_t::e_ssl_support_autodetect};
    std::string error_msg_out;
    if (!WalletManagerImpl::sslOptionsToEpeeSslOptions(ssl_options, ssl, parsed.host, proxy, error_msg_out))
    {
        setErrorString(error_msg_out);
        return false;
    }

    // daemon login
    std::optional<epee::net_utils::http::login> daemon_login{std::nullopt};
    if (!daemon_username.empty())
        daemon_login.emplace(daemon_username, daemon_password);

    // set proxy before daemon, to prevent leaking IP to new daemon
    std::string old_proxy_address = m_proxy_address;
    bool old_trusted_daemon = m_trusted_daemon;
    std::string old_daemon_address = m_daemon_address;
    std::optional<epee::net_utils::ssl_options_t> old_ssl = m_daemon_ssl_options;
    m_trusted_daemon = trusted_daemon;
    m_daemon_address = daemon_address;
    m_daemon_ssl_options = ssl;
    if (!setProxy(proxy))
        return false;
    bool r = true;
    try
    {
        // set daemon
        if (wallet)
            r = dynamic_cast<WalletImpl *>(wallet)->m_wallet->set_daemon(daemon_address, daemon_login, trusted_daemon, ssl, proxy);
        if (r)
            r = m_http_client.set_server(daemon_address, daemon_login, ssl);
    }
    catch (const std::exception &e)
    {
        setErrorString(std::string(tr("Failed to set daemon: ")) + e.what());
        return false;
    }
    if (!r)
    {
        std::string error_suffix;
        // failed to set daemon, try restore previous settings
        if (!setProxy(old_proxy_address, wallet))
            error_suffix = tr(". Also failed to restore previous proxy.");
        setErrorString(tr("Failed to set daemon") + error_suffix);
        m_trusted_daemon = old_trusted_daemon;
        m_daemon_address = old_daemon_address;
        m_daemon_ssl_options = old_ssl;
    }
    return r;
}

void WalletManagerImpl::setDaemonAddress(const std::string &address, std::pair<std::string, std::string> *daemon_username_password /* = nullptr */)
{
    std::optional<epee::net_utils::http::login> daemon_login{std::nullopt};
    if (daemon_username_password)
        daemon_login.emplace(daemon_username_password->first, daemon_username_password->second);
    m_http_client.set_server(address, daemon_login);
    m_trusted_daemon = Utils::isAddressLocal(address);
}

bool WalletManagerImpl::setProxy(const std::string &address, Wallet *wallet /* = nullptr */)
{
    // verify correct ssl settings are set for using a proxy
    epee::net_utils::http::url_content parsed{};
    if (!m_daemon_address.empty() &&
        (!epee::net_utils::parse_url(m_daemon_address, parsed) ||
         std::any_of(parsed.host.begin(), parsed.host.end(), [](unsigned char c) { return c <= ' ' || c == 0x7f; })))
    {
        setErrorString(tr("Failed to parse daemon address"));
        return false;
    }
    const bool verification_required =
        m_daemon_ssl_options &&
        m_daemon_ssl_options->verification != epee::net_utils::ssl_verification_t::none &&
        (m_daemon_ssl_options->support == epee::net_utils::ssl_support_t::e_ssl_support_enabled || !address.empty());
    if (verification_required && !m_daemon_ssl_options->has_strong_verification(parsed.host))
    {
        setErrorString(tr("SSL is enabled but no user certificate or fingerprints were provided"));
        return false;
    }

    bool r = true;
    if (wallet)
        r = dynamic_cast<WalletImpl *>(wallet)->m_wallet->set_proxy(address);
    if (r)
        r = m_http_client.set_proxy(address);
    if (!r)
        setErrorString(tr("Failed to set proxy"));
    else
        m_proxy_address = address;
    return r;
}

bool WalletManagerImpl::connected(uint32_t *version)
{
    epee::json_rpc::request<cryptonote::COMMAND_RPC_GET_VERSION::request> req_t = AUTO_VAL_INIT(req_t);
    epee::json_rpc::response<cryptonote::COMMAND_RPC_GET_VERSION::response, std::string> resp_t = AUTO_VAL_INIT(resp_t);
    req_t.jsonrpc = "2.0";
    req_t.id = epee::serialization::storage_entry(0);
    req_t.method = "get_version";
    if (!epee::net_utils::invoke_http_json("/json_rpc", req_t, resp_t, m_http_client))
      return false;

    if (version)
        *version = resp_t.result.version;
    return true;
}

uint64_t WalletManagerImpl::blockchainHeight()
{
    cryptonote::COMMAND_RPC_GET_INFO::request ireq;
    cryptonote::COMMAND_RPC_GET_INFO::response ires;

    bool r = epee::net_utils::invoke_http_json("/getinfo", ireq, ires, m_http_client);
    setErrorString(interpret_rpc_response(m_trusted_daemon, r, ires.status));
    if (!r)
      return 0;
    return ires.height;
}

uint64_t WalletManagerImpl::blockchainTargetHeight()
{
    cryptonote::COMMAND_RPC_GET_INFO::request ireq;
    cryptonote::COMMAND_RPC_GET_INFO::response ires;

    bool r = epee::net_utils::invoke_http_json("/getinfo", ireq, ires, m_http_client);
    setErrorString(interpret_rpc_response(m_trusted_daemon, r, ires.status));
    if (!r)
      return 0;
    return ires.target_height >= ires.height ? ires.target_height : ires.height;
}

uint64_t WalletManagerImpl::networkDifficulty()
{
    cryptonote::COMMAND_RPC_GET_INFO::request ireq;
    cryptonote::COMMAND_RPC_GET_INFO::response ires;

    bool r = epee::net_utils::invoke_http_json("/getinfo", ireq, ires, m_http_client);
    setErrorString(interpret_rpc_response(m_trusted_daemon, r, ires.status));
    if (!r)
      return 0;
    return ires.difficulty;
}

double WalletManagerImpl::miningHashRate()
{
    cryptonote::COMMAND_RPC_MINING_STATUS::request mreq;
    cryptonote::COMMAND_RPC_MINING_STATUS::response mres;

    bool r = epee::net_utils::invoke_http_json("/mining_status", mreq, mres, m_http_client);
    setErrorString(interpret_rpc_response(m_trusted_daemon, r, mres.status));
    if (!r)
      return 0.0;
    if (!mres.active)
      return 0.0;
    return mres.speed;
}

uint64_t WalletManagerImpl::blockTarget()
{
    cryptonote::COMMAND_RPC_GET_INFO::request ireq;
    cryptonote::COMMAND_RPC_GET_INFO::response ires;

    bool r = epee::net_utils::invoke_http_json("/getinfo", ireq, ires, m_http_client);
    setErrorString(interpret_rpc_response(m_trusted_daemon, r, ires.status));
    if (!r)
        return 0;
    return ires.target;
}

bool WalletManagerImpl::isBackgroundMiningEnabled()
{
    cryptonote::COMMAND_RPC_MINING_STATUS::request mreq;
    cryptonote::COMMAND_RPC_MINING_STATUS::response mres;

    bool r = epee::net_utils::invoke_http_json("/mining_status", mreq, mres, m_http_client);
    setErrorString(interpret_rpc_response(m_trusted_daemon, r, mres.status));
    if (!r)
      return false;
    return mres.is_background_mining_enabled;
}

bool WalletManagerImpl::isMining()
{
    cryptonote::COMMAND_RPC_MINING_STATUS::request mreq;
    cryptonote::COMMAND_RPC_MINING_STATUS::response mres;

    bool r = epee::net_utils::invoke_http_json("/mining_status", mreq, mres, m_http_client);
    setErrorString(interpret_rpc_response(m_trusted_daemon, r, mres.status));
    if (!r)
      return false;
    return mres.active;
}

bool WalletManagerImpl::startMining(const std::string &address, uint32_t threads, bool background_mining, bool ignore_battery)
{
    cryptonote::COMMAND_RPC_START_MINING::request mreq;
    cryptonote::COMMAND_RPC_START_MINING::response mres;

    mreq.miner_address = address;
    mreq.threads_count = threads;
    mreq.ignore_battery = ignore_battery;
    mreq.do_background_mining = background_mining;

    bool r = epee::net_utils::invoke_http_json("/start_mining", mreq, mres, m_http_client);
    setErrorString(interpret_rpc_response(m_trusted_daemon, r, mres.status));
    if (!r)
      return false;
    return mres.status == CORE_RPC_STATUS_OK;
}

bool WalletManagerImpl::stopMining()
{
    cryptonote::COMMAND_RPC_STOP_MINING::request mreq;
    cryptonote::COMMAND_RPC_STOP_MINING::response mres;

    bool r = epee::net_utils::invoke_http_json("/stop_mining", mreq, mres, m_http_client);
    setErrorString(interpret_rpc_response(m_trusted_daemon, r, mres.status));
    if (!r)
      return false;
    return mres.status == CORE_RPC_STATUS_OK;
}

bool WalletManagerImpl::saveBlockchain()
{
    cryptonote::COMMAND_RPC_SAVE_BC::request mreq;
    cryptonote::COMMAND_RPC_SAVE_BC::response mres;

    bool r = epee::net_utils::invoke_http_json("/save_bc", mreq, mres, m_http_client);
    setErrorString(interpret_rpc_response(m_trusted_daemon, r, mres.status));
    if (!r)
        return false;
    return mres.status == CORE_RPC_STATUS_OK;
}

bool WalletManagerImpl::getOutsBin(const std::vector<std::pair<std::uint64_t, std::uint64_t>> &output_amount_index,
                                   const bool do_get_txid,
                                   std::vector<std::string>   &enote_public_key_out,
                                   std::vector<std::string>   &rct_key_mask_out,
                                   std::vector<bool>          &unlocked_out,
                                   std::vector<std::uint64_t> &height_out,
                                   std::vector<std::string>   &tx_id_out)
{
    cryptonote::COMMAND_RPC_GET_OUTPUTS_BIN::request mreq = AUTO_VAL_INIT(mreq);
    cryptonote::COMMAND_RPC_GET_OUTPUTS_BIN::response mres = AUTO_VAL_INIT(mres);
    enote_public_key_out.clear();
    rct_key_mask_out.clear();
    unlocked_out.clear();
    height_out.clear();
    tx_id_out.clear();

    mreq.outputs.resize(output_amount_index.size());
    for (size_t i = 0; i < output_amount_index.size(); ++i)
    {
        mreq.outputs[i].amount = output_amount_index[i].first;
        mreq.outputs[i].index = output_amount_index[i].second;
    }
    mreq.get_txid = do_get_txid;
    bool r = epee::net_utils::invoke_http_bin("/get_outs.bin", mreq, mres, m_http_client);
    setErrorString(interpret_rpc_response(m_trusted_daemon, r, mres.status));
    if (!r || mres.status != CORE_RPC_STATUS_OK)
        return false;
    // sanity check
    if (mres.outs.size() != output_amount_index.size())
    {
        setErrorString(tr("number of outputs in response does not match number of outputs in request"));
        return false;
    }
    enote_public_key_out.reserve(mres.outs.size());
    rct_key_mask_out.reserve(mres.outs.size());
    unlocked_out.reserve(mres.outs.size());
    height_out.reserve(mres.outs.size());
    tx_id_out.reserve(mres.outs.size());
    for (const auto &out : mres.outs)
    {
        enote_public_key_out.push_back(epee::string_tools::pod_to_hex(out.key));
        rct_key_mask_out.push_back(epee::string_tools::pod_to_hex(out.mask));
        unlocked_out.push_back(out.unlocked);
        height_out.push_back(out.height);
        tx_id_out.push_back(epee::string_tools::pod_to_hex(out.txid));
    }
    return true;
}

std::string WalletManagerImpl::resolveOpenAlias(const std::string &address, bool &dnssec_valid) const
{
    tools::dns_utils::dnssec_status dnssec;
    std::vector<std::string> addresses = tools::dns_utils::addresses_from_url(address, dnssec);
    // Preserve the public API's boolean contract: only report valid when DNSSEC
    // was both available and successfully validated.
    dnssec_valid = dnssec == tools::dns_utils::dnssec_status::valid;
    if (addresses.empty())
        return "";
    return addresses.front();
}

std::tuple<bool, std::string, std::string, std::string, std::string> WalletManager::checkUpdates(
    const std::string &software,
    std::string subdir,
    const char *buildtag/* = nullptr*/,
    const char *current_version/* = nullptr*/)
{
    if (buildtag == nullptr)
    {
#ifdef BUILD_TAG
        static const char buildtag_default[] = BOOST_PP_STRINGIZE(BUILD_TAG);
#else
        static const char buildtag_default[] = "source";
        // Override the subdir string when built from source
        subdir = "source";
#endif
        buildtag = buildtag_default;
    }

    std::string version, hash;
    MDEBUG("Checking for a new " << software << " version for " << buildtag);
    if (!tools::check_updates(software, buildtag, version, hash))
      return std::make_tuple(false, "", "", "", "");

    if (tools::vercmp(version.c_str(), current_version != nullptr ? current_version : MONERO_VERSION) > 0)
    {
      std::string user_url = tools::get_update_url(software, subdir, buildtag, version, true);
      std::string auto_url = tools::get_update_url(software, subdir, buildtag, version, false);
      MGINFO("Version " << version << " of " << software << " for " << buildtag << " is available: " << user_url << ", SHA256 hash " << hash);
      return std::make_tuple(true, version, hash, user_url, auto_url);
    }
    return std::make_tuple(false, "", "", "", "");
}



// sanity check and convert Wallet API SSLOptions to epee::net_utils::ssl_options_t
bool WalletManagerImpl::sslOptionsToEpeeSslOptions(const SSLOptions &ssl_in, epee::net_utils::ssl_options_t &ssl_out, const std::string &daemon_address, const std::string &proxy_address, std::string &error_out)
{
    epee::net_utils::http::url_content parsed{};
    if (!daemon_address.empty() &&
        (!epee::net_utils::parse_url(daemon_address, parsed) ||
         std::any_of(parsed.host.begin(), parsed.host.end(), [](unsigned char c) { return c <= ' ' || c == 0x7f; })))
    {
      error_out = (tr("Failed to parse daemon address"));
      return false;
    }
    // user specified CA file or fingerprints implies enabled SSL by default
    bool ssl_required = false;
    ssl_out = epee::net_utils::ssl_support_t::e_ssl_support_enabled;
    if (ssl_in.m_allow_any_cert && *ssl_in.m_allow_any_cert)
        ssl_out.verification = epee::net_utils::ssl_verification_t::none;
    else if (!ssl_in.m_fingerprints.empty() || !ssl_in.m_ca_path.empty())
    {
        // SSL allowed fingerprints
        ssl_required = true;
        for (const auto &fpr: ssl_in.m_fingerprints)
        {
            if (fpr.size() != SSL_FINGERPRINT_SIZE)
            {
                error_out = tr("SHA-256 fingerprint should be " BOOST_PP_STRINGIZE(SSL_FINGERPRINT_SIZE) " bytes long.");
                return false;
            }
        }
        ssl_out = epee::net_utils::ssl_options_t{ssl_in.m_fingerprints, ssl_in.m_ca_path};

        if (ssl_in.m_allow_chained && *ssl_in.m_allow_chained)
            ssl_out.verification = epee::net_utils::ssl_verification_t::user_ca;
    }

    bool explicit_ssl_support = ssl_in.m_support && *ssl_in.m_support != SSLOptions::SSLSupport::SSLSupport_Autodetect;
    if (!ssl_required || explicit_ssl_support)
    {
        if (explicit_ssl_support)
        {
            switch (*ssl_in.m_support)
            {
                case SSLOptions::SSLSupport::SSLSupport_Disabled:   ssl_out.support = epee::net_utils::ssl_support_t::e_ssl_support_disabled;   break;
                case SSLOptions::SSLSupport::SSLSupport_Enabled:    ssl_out.support = epee::net_utils::ssl_support_t::e_ssl_support_enabled;    break;
                default:
                    error_out = tr("failed to set ssl support");
                    return false;
            }
        }
        else
           ssl_out.support = epee::net_utils::ssl_support_t::e_ssl_support_autodetect;
    }

    ssl_out.auth = epee::net_utils::ssl_authentication_t{
        ssl_in.m_private_key_path, ssl_in.m_certificate_path
    };

    const bool verification_required =
        ssl_out.verification != epee::net_utils::ssl_verification_t::none &&
        (ssl_out.support == epee::net_utils::ssl_support_t::e_ssl_support_enabled || !proxy_address.empty());

    if (verification_required && !ssl_out.has_strong_verification(parsed.host))
    {
        error_out = tr("SSL is enabled but no user certificate or fingerprints were provided");
        return false;
    }

    return true;
}


///////////////////// WalletManagerFactory implementation //////////////////////
WalletManager *WalletManagerFactory::getWalletManager()
{

    static WalletManagerImpl * g_walletManager = nullptr;

    if  (!g_walletManager) {
        g_walletManager = new WalletManagerImpl();
    }

    return g_walletManager;
}

void WalletManagerFactory::setLogLevel(int level)
{
    mlog_set_log_level(level);
}

void WalletManagerFactory::setLogCategories(const std::string &categories)
{
    mlog_set_log(categories.c_str());
}



}

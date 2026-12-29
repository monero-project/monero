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

#include "common/dns_utils.h"
#include "common/base58.h"
#include "common/threadpool.h"
#include "crypto/crypto.h"
// check local first (in the event of static or in-source compilation of libunbound)
#include "misc_log_ex.h"
#include "scope_guard.h"
#include "unbound.h"

#include <deque>
#include <set>
#include <stdlib.h>
#include <stdio.h>
#include <ctype.h>
#include <cstring>
#include <boost/thread/mutex.hpp>
#include <boost/algorithm/string/join.hpp>
#include <boost/lexical_cast.hpp>
#include <boost/optional.hpp>
#include <boost/utility/string_ref.hpp>
#include <boost/asio/ip/address.hpp>
using namespace epee;

#undef MONERO_DEFAULT_LOG_CATEGORY
#define MONERO_DEFAULT_LOG_CATEGORY "net.dns"

// A NULL tls_auth_name marks a TCP-only resolver omitted from the TLS default set.
// dot_only marks a resolver with no plaintext service on port 53 (TLS only).
static const struct { const char *addr; const char *tls_auth_name; bool dot_only; } DEFAULT_DNS_PUBLIC_ADDR[] =
{
  { "9.9.9.10",        "dns10.quad9.net",         false },  // Quad9 unfiltered (Switzerland)
  { "149.112.112.10",  "dns10.quad9.net",         false },  // Quad9 secondary (Switzerland)
  { "185.222.222.222", "dot.sb",                  false },  // DNS.SB (Germany)
  { "45.11.45.11",     "dot.sb",                  false },  // DNS.SB secondary (Germany)
  { "5.9.164.112",     "dns3.digitalcourage.de",  true  },  // DigitalCourage (Germany, DoT only: port 53 closed)
  { "194.150.168.168", NULL,                      false },  // CCC (Germany, TCP only: no DoT service)
};

static boost::mutex instance_lock;

namespace
{

/*
 * The following two functions were taken from unbound-anchor.c, from
 * the unbound library packaged with this source.  The license and source
 * can be found in $PROJECT_ROOT/external/unbound
 */

/* Cert builtin commented out until it's used, as the compiler complains

// return the built in root update certificate
static const char*
get_builtin_cert(void)
{
	return
// The ICANN CA fetched at 24 Sep 2010.  Valid to 2028
"-----BEGIN CERTIFICATE-----\n"
"MIIDdzCCAl+gAwIBAgIBATANBgkqhkiG9w0BAQsFADBdMQ4wDAYDVQQKEwVJQ0FO\n"
"TjEmMCQGA1UECxMdSUNBTk4gQ2VydGlmaWNhdGlvbiBBdXRob3JpdHkxFjAUBgNV\n"
"BAMTDUlDQU5OIFJvb3QgQ0ExCzAJBgNVBAYTAlVTMB4XDTA5MTIyMzA0MTkxMloX\n"
"DTI5MTIxODA0MTkxMlowXTEOMAwGA1UEChMFSUNBTk4xJjAkBgNVBAsTHUlDQU5O\n"
"IENlcnRpZmljYXRpb24gQXV0aG9yaXR5MRYwFAYDVQQDEw1JQ0FOTiBSb290IENB\n"
"MQswCQYDVQQGEwJVUzCCASIwDQYJKoZIhvcNAQEBBQADggEPADCCAQoCggEBAKDb\n"
"cLhPNNqc1NB+u+oVvOnJESofYS9qub0/PXagmgr37pNublVThIzyLPGCJ8gPms9S\n"
"G1TaKNIsMI7d+5IgMy3WyPEOECGIcfqEIktdR1YWfJufXcMReZwU4v/AdKzdOdfg\n"
"ONiwc6r70duEr1IiqPbVm5T05l1e6D+HkAvHGnf1LtOPGs4CHQdpIUcy2kauAEy2\n"
"paKcOcHASvbTHK7TbbvHGPB+7faAztABLoneErruEcumetcNfPMIjXKdv1V1E3C7\n"
"MSJKy+jAqqQJqjZoQGB0necZgUMiUv7JK1IPQRM2CXJllcyJrm9WFxY0c1KjBO29\n"
"iIKK69fcglKcBuFShUECAwEAAaNCMEAwDwYDVR0TAQH/BAUwAwEB/zAOBgNVHQ8B\n"
"Af8EBAMCAf4wHQYDVR0OBBYEFLpS6UmDJIZSL8eZzfyNa2kITcBQMA0GCSqGSIb3\n"
"DQEBCwUAA4IBAQAP8emCogqHny2UYFqywEuhLys7R9UKmYY4suzGO4nkbgfPFMfH\n"
"6M+Zj6owwxlwueZt1j/IaCayoKU3QsrYYoDRolpILh+FPwx7wseUEV8ZKpWsoDoD\n"
"2JFbLg2cfB8u/OlE4RYmcxxFSmXBg0yQ8/IoQt/bxOcEEhhiQ168H2yE5rxJMt9h\n"
"15nu5JBSewrCkYqYYmaxyOC3WrVGfHZxVI7MpIFcGdvSb2a1uyuua8l0BKgk3ujF\n"
"0/wsHNeP22qNyVO+XVBzrM8fk8BSUFuiT/6tZTYXRtEt5aKQZgXbKU5dUF3jT9qg\n"
"j/Br5BZw3X/zd325TvnswzMC1+ljLzHnQGGk\n"
"-----END CERTIFICATE-----\n"
		;
}
*/

/** return the built in root DS trust anchor */
static const char* const*
get_builtin_ds(void)
{
  static const char * const ds[] =
  {
    ". IN DS 20326 8 2 E06D44B80B8F1D39A95C0B0D7C65D08458E880409BBC683457104237C7F8EC8D\n",
    ". IN DS 38696 8 2 683D2D0ACB8C9B712A1948B27F741219298D0A450D612C483AF444A4C0FB2B16\n",
    NULL
  };
  return ds;
}

/************************************************************
 ************************************************************
 ***********************************************************/

} // anonymous namespace

namespace tools
{

static const char *get_record_name(int record_type)
{
  switch (record_type)
  {
    case DNS_TYPE_A: return "A";
    case DNS_TYPE_TXT: return "TXT";
    case DNS_TYPE_AAAA: return "AAAA";
    case DNS_TYPE_TLSA: return "TLSA";
    default: return "unknown";
  }
}

static boost::optional<std::string> ipv4_to_string(const char* src, size_t len)
{
  if (len < 4)
  {
    MERROR("Invalid IPv4 address with length " << len);
    return boost::none;
  }

  boost::asio::ip::address_v4::bytes_type bytes;
  std::memcpy(bytes.data(), src, 4);
  boost::asio::ip::address_v4 addr(bytes);
  return addr.to_string();
}

static boost::optional<std::string> ipv6_to_string(const char* src, size_t len)
{
  if (len < 16)
  {
    MERROR("Invalid IPv6 address with length " << len);
    return boost::none;
  }

  boost::asio::ip::address_v6::bytes_type bytes;
  std::memcpy(bytes.data(), src, 16);
  boost::asio::ip::address_v6 addr(bytes);
  return addr.to_string();
}

boost::optional<std::string> txt_to_string(const char* src, size_t len)
{
  if (len == 0)
    return boost::none;
  return std::string(src+1, len-1);
}

boost::optional<std::string> tlsa_to_string(const char* src, size_t len)
{
  if (len < 4)
    return boost::none;
  return std::string(src, len);
}
  
struct DNSResolverData
{
  ub_ctx* m_ub_context;
};

static void add_anchors(ub_ctx *ctx)
{
  const char * const *ds = ::get_builtin_ds();
  while (*ds)
  {
    MINFO("adding trust anchor: " << *ds);
    ub_ctx_add_ta(ctx, *ds++);
  }
}

// Sets up certificate verification for DoT.
static bool setup_dot_certificate_verification(ub_ctx *ctx)
{
  bool have_ca = false;
  if (ub_ctx_set_option(ctx, "tls-system-cert:", "yes") == 0)
    have_ca = true;

  // fall back to well known CA bundle locations
  static const char *ca_bundles[] =
  {
    "/etc/ssl/certs/ca-certificates.crt",                // Debian/Ubuntu/etc
    "/etc/pki/ca-trust/extracted/pem/tls-ca-bundle.pem", // Fedora/RHEL/etc
    "/etc/pki/tls/certs/ca-bundle.crt",                  // older Fedora/RHEL
    "/etc/ssl/ca-bundle.pem",                            // openSUSE
    "/usr/local/etc/ssl/cert.pem",                       // FreeBSD
    "/etc/ssl/cert.pem",                                 // OpenBSD/macOS
  };
  for (const char *bundle: ca_bundles)
  {
    if (FILE *f = fopen(bundle, "r"))
    {
      fclose(f);
      if (ub_ctx_set_option(ctx, "tls-cert-bundle:", bundle) == 0)
      {
        MGINFO("Using CA certificate bundle for DNS over TLS: " << bundle);
        have_ca = true;
        break;
      }
    }
  }
  if (!have_ca)
    MWARNING("Could not find a CA certificate bundle for DNS over TLS certificate verification");
  return have_ca;
}

DNSResolver::DNSResolver() : m_data(new DNSResolverData())
{
  int use_dns_public = 0;
  bool use_dns_tls = false;
  std::vector<std::string> dns_public_addr;
  const char *DNS_PUBLIC = getenv("DNS_PUBLIC");
  if (DNS_PUBLIC)
  {
    dns_public_addr = tools::dns_utils::parse_dns_public(DNS_PUBLIC, &use_dns_tls);
    if (!dns_public_addr.empty())
    {
      MGINFO("Using public DNS server(s): " << boost::join(dns_public_addr, ", ") << " (" << (use_dns_tls ? "TLS" : "TCP") << ")");
      use_dns_public = 1;
    }
    else
    {
      MERROR("Failed to parse DNS_PUBLIC");
    }
  }

  // init libunbound context
  m_data->m_ub_context = ub_ctx_create();

  if (use_dns_public)
  {
    bool public_dns_ok = true;
    if (use_dns_tls)
    {
      // Enable TLS for upstream queries. "ssl-upstream:" is the option name
      // understood by unbound builds that support DoT ("tls-upstream:" is
      // only an alias added later).
      if (ub_ctx_set_option(m_data->m_ub_context, "ssl-upstream:", "yes") != 0)
      {
        MERROR("Failed to enable DNS over TLS: the libunbound this binary is using does not support TLS upstream connections, please use a newer libunbound with DNS over TLS support");
        public_dns_ok = false;
      }
      else
      {
        const bool have_cert_verification = setup_dot_certificate_verification(m_data->m_ub_context);
        bool have_auth_name = false;
        for (const auto &addr: dns_public_addr)
        {
          if (addr.find('#') != std::string::npos)
          {
            have_auth_name = true;
            break;
          }
        }
        if (!have_auth_name)
        {
          MWARNING("DNS over TLS: no authentication name given (use tls://<ip>#<hostname>), server certificates cannot be authenticated");
        }
        else if (!have_cert_verification)
        {
          MERROR("DNS over TLS: an authentication name was given but no CA certificates could be loaded, refusing to use unauthenticated TLS");
          public_dns_ok = false;
        }
      }
    }
    if (public_dns_ok)
    {
      for (const auto &ip: dns_public_addr)
      {
        if (ub_ctx_set_fwd(m_data->m_ub_context, ip.c_str()) != 0)
        {
          MERROR("Failed to configure public DNS server: " << ip);
          public_dns_ok = false;
          break;
        }
      }
    }
    if (public_dns_ok)
    {
      ub_ctx_set_option(m_data->m_ub_context, "do-udp:", "no");
      ub_ctx_set_option(m_data->m_ub_context, "do-tcp:", "yes");
    }
    else if (use_dns_tls)
    {
      MERROR("DNS over TLS setup failed, DNS lookups will fail instead of falling back to plaintext DNS");
      ub_ctx_set_option(m_data->m_ub_context, "do-udp:", "no");
      ub_ctx_set_option(m_data->m_ub_context, "do-tcp:", "no");
    }
    else
    {
      ub_ctx_delete(m_data->m_ub_context);
      m_data->m_ub_context = ub_ctx_create();
      ub_ctx_resolvconf(m_data->m_ub_context, NULL);
      ub_ctx_hosts(m_data->m_ub_context, NULL);
    }
  }
  else if (use_dns_tls)
  {
    MERROR("DNS over TLS configuration failed to parse, DNS lookups will fail instead of falling back to plaintext DNS");
    ub_ctx_set_option(m_data->m_ub_context, "do-udp:", "no");
    ub_ctx_set_option(m_data->m_ub_context, "do-tcp:", "no");
  }
  else {
    // look for "/etc/resolv.conf" and "/etc/hosts" or platform equivalent
    ub_ctx_resolvconf(m_data->m_ub_context, NULL);
    ub_ctx_hosts(m_data->m_ub_context, NULL);
  }

  add_anchors(m_data->m_ub_context);

  if (!DNS_PUBLIC)
  {
    // if no DNS_PUBLIC specified, we try a lookup to what we know
    // should be a valid DNSSEC record, and switch to known good
    // DNSSEC resolvers if verification fails
    bool available, valid;
    static const char *probe_hostname = "updates.moneropulse.org";
    auto records = get_txt_record(probe_hostname, available, valid);
    if (!valid)
    {
      MINFO("Failed to verify DNSSEC record from " << probe_hostname << ", falling back to TCP with well known DNSSEC resolvers");
      ub_ctx_delete(m_data->m_ub_context);
      m_data->m_ub_context = ub_ctx_create();
      add_anchors(m_data->m_ub_context);
      for (const auto &ip: DEFAULT_DNS_PUBLIC_ADDR)
      {
        if (ip.dot_only)
          continue;
        ub_ctx_set_fwd(m_data->m_ub_context, ip.addr);
      }
      ub_ctx_set_option(m_data->m_ub_context, "do-udp:", "no");
      ub_ctx_set_option(m_data->m_ub_context, "do-tcp:", "yes");
    }
  }
}

DNSResolver::~DNSResolver()
{
  if (m_data)
  {
    if (m_data->m_ub_context != NULL)
    {
      ub_ctx_delete(m_data->m_ub_context);
    }
    delete m_data;
  }
}

std::vector<std::string> DNSResolver::get_record(const std::string& url, int record_type, boost::optional<std::string> (*reader)(const char *,size_t), bool& dnssec_available, bool& dnssec_valid)
{
  std::vector<std::string> addresses;
  dnssec_available = false;
  dnssec_valid = false;
  
  ub_result *result = NULL;
  // Make sure we are cleaning after result.
  const epee::scope_guard scope_exit_handler([&](){
    ub_resolve_free(result);
  });
  
  MDEBUG("Performing DNSSEC " << get_record_name(record_type) << " record query for " << url);

  // call DNS resolver, blocking.  if return value not zero, something went wrong
  if (!ub_resolve(m_data->m_ub_context, url.c_str(), record_type, DNS_CLASS_IN, &result))
  {
    dnssec_available = (result->secure || result->bogus);
    dnssec_valid = result->secure && !result->bogus;
    if (dnssec_available && !dnssec_valid)
    {
      MWARNING("Invalid DNSSEC " << get_record_name(record_type) << " record signature for " << url << ": " << result->why_bogus);
      MWARNING("Possibly your DNS service is problematic. You can have monerod use an alternate via env variable DNS_PUBLIC. Example: DNS_PUBLIC=tcp://9.9.9.9 or DNS_PUBLIC=tls://9.9.9.9#dns.quad9.net");
    }
    if (result->havedata)
    {
      for (size_t i=0; result->data[i] != NULL; i++)
      {
        boost::optional<std::string> res = (*reader)(result->data[i], result->len[i]);
        if (res)
        {
          // do not dump dns record directly from dns into log
          MINFO("Found " << get_record_name(record_type) << " record for " << url);
          addresses.push_back(std::move(*res));
        }
      }
    }
  }

  return addresses;
}

std::vector<std::string> DNSResolver::get_ipv4(const std::string& url, bool& dnssec_available, bool& dnssec_valid)
{
  return get_record(url, DNS_TYPE_A, ipv4_to_string, dnssec_available, dnssec_valid);
}

std::vector<std::string> DNSResolver::get_ipv6(const std::string& url, bool& dnssec_available, bool& dnssec_valid)
{
  return get_record(url, DNS_TYPE_AAAA, ipv6_to_string, dnssec_available, dnssec_valid);
}

std::vector<std::string> DNSResolver::get_txt_record(const std::string& url, bool& dnssec_available, bool& dnssec_valid)
{
  return get_record(url, DNS_TYPE_TXT, txt_to_string, dnssec_available, dnssec_valid);
}

std::vector<std::string> DNSResolver::get_tlsa_tcp_record(const boost::string_ref url, const boost::string_ref port, bool& dnssec_available, bool& dnssec_valid)
{
  std::string service_addr;
  service_addr.reserve(url.size() + port.size() + 7);
  service_addr.push_back('_');
  service_addr.append(port.data(), port.size());
  service_addr.append("._tcp.");
  service_addr.append(url.data(), url.size());
  return get_record(service_addr, DNS_TYPE_TLSA, tlsa_to_string, dnssec_available, dnssec_valid);
}

std::string DNSResolver::get_dns_format_from_oa_address(const std::string& oa_addr)
{
  std::string addr(oa_addr);
  auto first_at = addr.find("@");
  if (first_at == std::string::npos)
    return addr;

  // convert name@domain.tld to name.domain.tld
  addr.replace(first_at, 1, ".");

  return addr;
}

DNSResolver& DNSResolver::instance()
{
  boost::lock_guard<boost::mutex> lock(instance_lock);

  static DNSResolver staticInstance;
  return staticInstance;
}

DNSResolver DNSResolver::create()
{
  return DNSResolver();
}

namespace dns_utils
{

//-----------------------------------------------------------------------
std::string address_from_txt_record(const std::string& s)
{
  // make sure the txt record has "oa1:xmr" and find it
  auto pos = s.find("oa1:xmr");
  if (pos == std::string::npos)
    return {};
  // search from there to find "recipient_address="
  pos = s.find("recipient_address=", pos);
  if (pos == std::string::npos)
    return {};
  pos += 18; // move past "recipient_address="
  // find the next semicolon
  auto pos2 = s.find(";", pos);
  if (pos2 == std::string::npos)
    return {};
  // 95 == standard address, 106 == integrated address
  const size_t len = pos2 - pos;
  if (len != 95 && len != 106)
    return {};
  // must be valid base58; the address is shown to the user before it's parsed
  std::string addr = s.substr(pos, len);
  uint64_t tag;
  std::string data;
  if (!tools::base58::decode_addr(addr, tag, data))
    return {};
  return addr;
}
/**
 * @brief gets a monero address from the TXT record of a DNS entry
 *
 * gets the monero address from the TXT record of the DNS entry associated
 * with <url>.  If this lookup fails, or the TXT record does not contain an
 * XMR address in the correct format, returns an empty string.  <dnssec>
 * will be set to a dnssec_status value reflecting whether DNSSEC was
 * available and whether the query passed DNSSEC validation.
 *
 * @param url the url to look up
 * @param dnssec return-by-reference for DNSSEC status of query
 *
 * @return a monero address (as a string) or an empty string
 */
std::vector<std::string> addresses_from_url(const std::string& url, dnssec_status& dnssec)
{
  std::vector<std::string> addresses;
  // get txt records
  bool dnssec_available, dnssec_isvalid;
  std::string oa_addr = DNSResolver::instance().get_dns_format_from_oa_address(url);
  auto records = DNSResolver::instance().get_txt_record(oa_addr, dnssec_available, dnssec_isvalid);

  if (!dnssec_available)
  {
    dnssec = dnssec_status::unavailable;
  }
  else if (dnssec_isvalid)
  {
    dnssec = dnssec_status::valid;
  }
  else
  {
    dnssec = dnssec_status::invalid;
  }

  // for each txt record, try to find a monero address in it.
  for (auto& rec : records)
  {
    std::string addr = address_from_txt_record(rec);
    if (addr.size())
    {
      addresses.push_back(addr);
    }
  }
  return addresses;
}

std::string get_account_address_as_str_from_url(const std::string& url, dnssec_status& dnssec, std::function<std::string(const std::string&, const std::vector<std::string>&, dnssec_status)> dns_confirm)
{
  // attempt to get address from dns query
  auto addresses = addresses_from_url(url, dnssec);
  if (addresses.empty())
  {
    LOG_ERROR("wrong address: " << url);
    return {};
  }
  return dns_confirm(url, addresses, dnssec);
}

bool load_txt_records_from_dns(std::vector<std::string> &good_records, const std::vector<std::string> &dns_urls)
{
  // Prevent infinite recursion when distributing
  if (dns_urls.empty()) return false;

  std::vector<std::set<std::string> > records;
  records.resize(dns_urls.size());

  size_t first_index = crypto::rand_idx(dns_urls.size());

  // send all requests in parallel
  std::deque<bool> avail(dns_urls.size(), false), valid(dns_urls.size(), false);
  tools::threadpool& tpool = tools::threadpool::getInstanceForIO();
  tools::threadpool::waiter waiter(tpool);
  for (size_t n = 0; n < dns_urls.size(); ++n)
  {
    tpool.submit(&waiter,[n, dns_urls, &records, &avail, &valid](){
       const auto res = tools::DNSResolver::instance().get_txt_record(dns_urls[n], avail[n], valid[n]);
       for (const auto &s: res)
         records[n].insert(s);
    });
  }
  waiter.wait();

  size_t cur_index = first_index;
  do
  {
    const std::string &url = dns_urls[cur_index];
    if (!avail[cur_index])
    {
      records[cur_index].clear();
      LOG_PRINT_L2("DNSSEC not available for hostname: " << url << ", skipping.");
    }
    if (!valid[cur_index])
    {
      records[cur_index].clear();
      LOG_PRINT_L2("DNSSEC validation failed for hostname: " << url << ", skipping.");
    }

    cur_index++;
    if (cur_index == dns_urls.size())
    {
      cur_index = 0;
    }
  } while (cur_index != first_index);

  size_t num_valid_records = 0;

  for( const auto& record_set : records)
  {
    if (record_set.size() != 0)
    {
      num_valid_records++;
    }
  }

  if (num_valid_records < 2)
  {
    LOG_PRINT_L0("WARNING: no two valid DNS TXT records were received");
    return false;
  }

  typedef std::map<std::set<std::string>, uint32_t> map_t;
  map_t record_count;
  for (const auto &e: records)
  {
    if (!e.empty())
      ++record_count[e];
  }

  map_t::const_iterator good_record = record_count.end();
  for (map_t::const_iterator i = record_count.begin(); i != record_count.end(); ++i)
  {
    if (good_record == record_count.end() || i->second > good_record->second)
      good_record = i;
  }

  MDEBUG("Found " << (good_record == record_count.end() ? 0 : good_record->second) << "/" << dns_urls.size() << " matching records from " << num_valid_records << " valid records");
  if (good_record == record_count.end() || good_record->second < dns_urls.size() / 2 + 1)
  {
    LOG_PRINT_L0("WARNING: no majority of DNS TXT records matched (only " << good_record->second << "/" << dns_urls.size() << ")");
    return false;
  }

  good_records = {};
  for (const auto &s: good_record->first)
    good_records.push_back(s);
  return true;
}

namespace
{

bool valid_auth_name(const std::string &name)
{
  if (name.empty())
    return false;
  for (const char c: name)
    if (!isalnum(static_cast<unsigned char>(c)) && c != '.' && c != '-')
      return false;
  return true;
}

bool parse_ipv4_canonical(const std::string &spec, boost::asio::ip::address &address)
{
  boost::asio::ip::address_v4::bytes_type bytes;
  size_t pos = 0;
  for (int octet = 0; octet < 4; ++octet)
  {
    const size_t digit_start = pos;
    unsigned value = 0;
    while (pos < spec.size() && isdigit(static_cast<unsigned char>(spec[pos])))
    {
      value = value * 10 + static_cast<unsigned>(spec[pos] - '0');
      if (value > 255)
        return false;
      ++pos;
    }
    if (pos == digit_start)
      return false;
    if (spec[digit_start] == '0' && pos - digit_start > 1)
      return false;
    bytes[octet] = static_cast<unsigned char>(value);
    if (octet < 3)
    {
      if (pos >= spec.size() || spec[pos] != '.')
        return false;
      ++pos;
    }
  }
  if (pos != spec.size())
    return false;
  address = boost::asio::ip::address_v4(bytes);
  return true;
}

bool parse_port(const std::string &spec, unsigned &port)
{
  if (spec.empty() || !isdigit(static_cast<unsigned char>(spec[0])))
    return false;
  try
  {
    const unsigned value = boost::lexical_cast<unsigned>(spec);
    if (value < 1 || value > 65535)
      return false;
    port = value;
    return true;
  }
  catch (const boost::bad_lexical_cast &)
  {
    return false;
  }
}

// Parses an IP address with an optional port in URL-style syntax:
//   1.2.3.4            1.2.3.4:5353
//   2001:db8::1        [2001:db8::1]        [2001:db8::1]:5353
// Returns false on any malformed input; port is 0 when none is given.
bool parse_address_port(const std::string &spec, boost::asio::ip::address &address, unsigned &port)
{
  port = 0;
  boost::system::error_code ec;
  if (!spec.empty() && spec[0] == '[')
  {
    const size_t close = spec.find(']');
    if (close == std::string::npos)
      return false;
    address = boost::asio::ip::make_address(spec.substr(1, close - 1), ec);
    if (ec || !address.is_v6())
      return false;
    const std::string rest = spec.substr(close + 1);
    if (rest.empty())
      return true;
    if (rest[0] != ':')
      return false;
    return parse_port(rest.substr(1), port);
  }
  const size_t colon = spec.find(':');
  if (colon == std::string::npos)
  {
    return parse_ipv4_canonical(spec, address);
  }
  if (colon != spec.rfind(':'))
  {
    address = boost::asio::ip::make_address(spec, ec);
    return !ec && address.is_v6();
  }
  if (!parse_port(spec.substr(colon + 1), port))
    return false;
  return parse_ipv4_canonical(spec.substr(0, colon), address);
}

}

std::vector<std::string> parse_dns_public(const char *s, bool *tls)
{
  std::vector<std::string> dns_public_addr;
  bool is_tls = false;
  if (tls)
    *tls = false;
  if (!strcmp(s, "tcp"))
  {
    for (size_t i = 0; i < sizeof(DEFAULT_DNS_PUBLIC_ADDR) / sizeof(DEFAULT_DNS_PUBLIC_ADDR[0]); ++i)
    {
      if (DEFAULT_DNS_PUBLIC_ADDR[i].dot_only)
        continue;
      dns_public_addr.push_back(DEFAULT_DNS_PUBLIC_ADDR[i].addr);
    }
    LOG_PRINT_L0("Using default public DNS server(s): " << boost::join(dns_public_addr, ", ") << " (TCP)");
  }
  else if (!strcmp(s, "tls"))
  {
    is_tls = true;
    for (size_t i = 0; i < sizeof(DEFAULT_DNS_PUBLIC_ADDR) / sizeof(DEFAULT_DNS_PUBLIC_ADDR[0]); ++i)
    {
      if (DEFAULT_DNS_PUBLIC_ADDR[i].tls_auth_name == nullptr)
        continue;
      dns_public_addr.push_back(std::string(DEFAULT_DNS_PUBLIC_ADDR[i].addr) + "@853#" + DEFAULT_DNS_PUBLIC_ADDR[i].tls_auth_name);
    }
    LOG_PRINT_L0("Using default public DNS server(s): " << boost::join(dns_public_addr, ", ") << " (TLS)");
  }
  else if (!strncmp(s, "tcp://", strlen("tcp://")))
  {
    const std::string spec(s + strlen("tcp://"));
    boost::asio::ip::address address;
    unsigned port;
    if (!parse_address_port(spec, address, port))
    {
      MERROR("Invalid IP or port: " << s << ", falling back to system resolver");
    }
    else
    {
      // libunbound expects a custom port as address@port
      std::string fwd = address.to_string();
      if (port != 0)
        fwd += "@" + std::to_string(port);
      dns_public_addr.push_back(std::move(fwd));
    }
  }
  else if (!strncmp(s, "tls://", strlen("tls://")))
  {
    is_tls = true;
    if (tls)
      *tls = true;
    std::string spec(s + 6);

    // optional TLS auth name
    std::string auth_name;
    const size_t hash = spec.find('#');
    if (hash != std::string::npos)
    {
      auth_name = spec.substr(hash + 1);
      spec.resize(hash);
      if (!valid_auth_name(auth_name))
      {
        MERROR("Invalid TLS authentication name: " << s);
        return {};
      }
    }

    boost::asio::ip::address address;
    unsigned port;
    if (!parse_address_port(spec, address, port))
    {
      MERROR("Invalid IP or port: " << s);
      return {};
    }

    // libunbound expects a custom port as address@port, default 853
    std::string entry = address.to_string() + "@" + std::to_string(port != 0 ? port : 853);
    if (!auth_name.empty())
      entry += "#" + auth_name;
    dns_public_addr.push_back(entry);
  }
  else
  {
    MERROR("Invalid DNS_PUBLIC contents, ignored");
  }
  if (tls)
    *tls = is_tls;
  return dns_public_addr;
}

}  // namespace tools::dns_utils

}  // namespace tools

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

#ifndef CRYPTONOTE_PROTOCOL_TXREQUESTQUEUE_H
#define CRYPTONOTE_PROTOCOL_TXREQUESTQUEUE_H

#include <boost/functional/hash.hpp>
#include <boost/multi_index_container_fwd.hpp>
#include <boost/uuid/nil_generator.hpp>
#include <boost/uuid/uuid.hpp>
#include <boost/uuid/uuid_generators.hpp>
#include <boost/multi_index_container.hpp>
#include <boost/multi_index/indexed_by.hpp>
#include <boost/multi_index/hashed_index.hpp>
#include <boost/multi_index/composite_key.hpp>
#include <boost/multi_index/member.hpp>
#include <chrono>
#include <optional>

#include "misc_log_ex.h"
#include "string_tools.h"
#include "syncobj.h"
#include "common/util.h"


struct tx_request
{
    using clock = std::chrono::steady_clock;

    /*const*/ boost::uuids::uuid peer_id;
    /*const*/ crypto::hash tx_hash;

    uint64_t nonce = 0;
    bool in_flight = false;
    bool processing = false;
    clock::time_point last_action_timestamp;
    std::optional<clock::time_point> next_backup;

    tx_request(const boost::uuids::uuid& _peer_id,
        const crypto::hash& _tx_hash,
        const clock::time_point now):
            peer_id(_peer_id),
            tx_hash(_tx_hash),
            last_action_timestamp(now)
    {}

public:
    void fly(const uint64_t _nonce, const clock::time_point now, std::optional<clock::time_point> next) noexcept {
        nonce = _nonce;
        in_flight = true;
        next_backup = next;
        last_action_timestamp = now;
    }

    void start_processing(const clock::time_point now) noexcept {
        processing = true;
        last_action_timestamp = now;
    }
};

using boost::multi_index::hashed_non_unique;
using boost::multi_index::hashed_unique;
using boost::multi_index::indexed_by;
using boost::multi_index::member;
using boost::multi_index::multi_index_container;
using boost::multi_index::composite_key;

typedef multi_index_container<
    tx_request,
    indexed_by<
        // Index 0: by peer_id - all requests for a peer
        hashed_non_unique<member<tx_request, boost::uuids::uuid, &tx_request::peer_id>>,
        // Index 1: by (tx_hash, in_flight) - find active requests without scanning queued peers
        hashed_non_unique<composite_key<tx_request,
            member<tx_request, crypto::hash, &tx_request::tx_hash>,
            member<tx_request, bool, &tx_request::in_flight>
        >>,
        // Index 2: by (peer_id, tx_hash) - unique txs requested
        hashed_unique<composite_key<tx_request,
            member<tx_request, boost::uuids::uuid, &tx_request::peer_id>,
            member<tx_request, crypto::hash, &tx_request::tx_hash>
        >>,
        // Index 3: by (peer_id, nonce) - all requests for a given peer and nonce
        hashed_non_unique<composite_key<tx_request,
            member<tx_request, boost::uuids::uuid, &tx_request::peer_id>,
            member<tx_request, uint64_t, &tx_request::nonce>
        >>
    >
> request_container;

template<typename container_t>
decltype(auto) get_requests_by_peer_id(container_t&& container) {
    return std::forward<container_t>(container).template get<0>();
}

template<typename container_t>
decltype(auto) get_requests_by_tx_and_flight(container_t&& container) {
    return std::forward<container_t>(container).template get<1>();
}

template<typename container_t>
decltype(auto) get_requests_by_peer_and_tx(container_t&& container) {
    return std::forward<container_t>(container).template get<2>();
}

template<typename container_t>
decltype(auto) get_requests_by_peer_and_nonce(container_t&& container) {
    return std::forward<container_t>(container).template get<3>();
}

#endif // CRYPTONOTE_PROTOCOL_TXREQUESTQUEUE_H

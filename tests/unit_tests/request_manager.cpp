// Copyright (c) 2014, The Monero Project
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

#include "gtest/gtest.h"

#include "cryptonote_protocol/request_manager.h"

#include <boost/uuid/uuid.hpp>

static boost::uuids::uuid uuid_from_char(char a)
{
    boost::uuids::uuid u;
    memset(&u, a, 16);
    return u;
}

//----------------------------------------------------------------------------------------------------------------------
//----------------------------------------------------------------------------------------------------------------------
TEST(request_manager, basic_usage)
{
    const uint8_t MAX_IN_FLIGHT = 3;
    request_manager req_manager(MAX_IN_FLIGHT);

    const boost::uuids::uuid peer{};

    // 1. Fill up the request manager
    for (char i = 0; i < MAX_IN_FLIGHT; ++i)
    {
        // Success case
        ASSERT_EQ(req_manager.enqueue_requests({crypto::hash{i}}, peer).tx_hashes.size(), 1);

        // Can't re-add
        ASSERT_EQ(req_manager.enqueue_requests({crypto::hash{i}}, peer).tx_hashes.size(), 0);
    }

    // 2. Queue is full and can't let any others fly. Queue this one
    ASSERT_EQ(req_manager.enqueue_requests({crypto::hash{MAX_IN_FLIGHT}}, peer).tx_hashes.size(), 0);

    // 3. Remove 1 from the queue to make room for one queued above
    ASSERT_TRUE(req_manager.remove_request(crypto::hash{0}));
    ASSERT_FALSE(req_manager.remove_request(crypto::hash{0}));

    // 4. Make sure the one queued above enters flight
    const auto tx_reqs = req_manager.fly_available_requests(peer).tx_hashes;
    ASSERT_EQ(tx_reqs.size(), 1);
    ASSERT_EQ(tx_reqs.front(), crypto::hash{MAX_IN_FLIGHT});

    // 5. Remove
    ASSERT_TRUE(req_manager.remove_request(crypto::hash{1}));
    ASSERT_TRUE(req_manager.remove_request(crypto::hash{2}));
    ASSERT_TRUE(req_manager.remove_peer(peer));
    ASSERT_FALSE(req_manager.remove_peer(peer));
}
//----------------------------------------------------------------------------------------------------------------------
TEST(request_manager, cancel_syncing_peer_requests)
{
    request_manager req_manager(2, 0);
    const auto peer = uuid_from_char(1);
    const auto other_peer = uuid_from_char(2);
    const std::vector<crypto::hash> hashes{crypto::hash{1}, crypto::hash{2}, crypto::hash{3}};
    ASSERT_EQ(req_manager.enqueue_requests(hashes, peer).tx_hashes.size(), 2);
    ASSERT_TRUE(req_manager.enqueue_requests({hashes.begin(), hashes.begin() + 2}, other_peer).tx_hashes.empty());

    req_manager.cancel_peer_requests(peer);
    EXPECT_TRUE(req_manager.remove_stale_requests().empty());
    EXPECT_EQ(req_manager.fly_available_requests(other_peer).tx_hashes.size(), 2);
    EXPECT_EQ(req_manager.fly_available_requests(peer).tx_hashes, std::vector<crypto::hash>{hashes.back()});
    EXPECT_EQ(req_manager.enqueue_requests({crypto::hash{4}}, peer).tx_hashes.size(), 1);
}
//----------------------------------------------------------------------------------------------------------------------
TEST(request_manager, canceled_requests_preserve_completed_history)
{
    const size_t sample_size = P2P_MIN_SAMPLE_SIZE_FOR_DROPPING;
    request_manager req_manager(1, 0);
    const auto peer = uuid_from_char(1);
    const crypto::hash hash{1};
    for (size_t i = 0; i + 2 < sample_size; ++i)
    {
        ASSERT_EQ(req_manager.enqueue_requests({hash}, peer).tx_hashes.size(), 1);
        EXPECT_TRUE(req_manager.remove_stale_requests().empty());
    }

    for (size_t i = 0; i < sample_size; ++i)
    {
        ASSERT_EQ(req_manager.enqueue_requests({hash}, peer).tx_hashes.size(), 1);
        req_manager.cancel_peer_requests(peer);
        const auto resumed = req_manager.fly_available_requests(peer);
        ASSERT_EQ(resumed.tx_hashes.size(), 1);
        ASSERT_TRUE(req_manager.remove_request(hash)); // obtained elsewhere
        req_manager.cancel_peer_requests(peer); // cancel the outstanding round too
        EXPECT_FALSE(req_manager.start_processing_txs(peer, resumed.nonce, 0));
    }
    ASSERT_EQ(req_manager.enqueue_requests({hash}, peer).tx_hashes.size(), 1);
    EXPECT_TRUE(req_manager.remove_stale_requests().empty());
    ASSERT_EQ(req_manager.enqueue_requests({hash}, peer).tx_hashes.size(), 1);
    EXPECT_EQ(req_manager.remove_stale_requests().count(peer), 1);
}
//----------------------------------------------------------------------------------------------------------------------
TEST(request_manager, deferred_requests_wait_for_resume)
{
    const size_t sample_size = P2P_MIN_SAMPLE_SIZE_FOR_DROPPING;
    request_manager req_manager(sample_size, 0);
    const auto peer = uuid_from_char(1);
    std::vector<crypto::hash> hashes;
    for (size_t i = 0; i < sample_size; ++i)
        hashes.push_back(crypto::hash{static_cast<char>(i)});

    const auto deferred = req_manager.enqueue_requests(hashes, peer, false);
    EXPECT_TRUE(deferred.tx_hashes.empty());
    EXPECT_TRUE(req_manager.remove_stale_requests().empty());

    const auto resumed = req_manager.fly_available_requests(peer);
    EXPECT_GT(resumed.nonce, deferred.nonce);
    EXPECT_EQ(std::unordered_set<crypto::hash>(resumed.tx_hashes.begin(), resumed.tx_hashes.end()),
        std::unordered_set<crypto::hash>(hashes.begin(), hashes.end()));
    EXPECT_TRUE(req_manager.remove_stale_requests().empty());
    EXPECT_FALSE(req_manager.remove_request(hashes.front()));
}
//----------------------------------------------------------------------------------------------------------------------
TEST(request_manager, deferred_requests_do_not_block_other_peers)
{
    request_manager req_manager(2, 0);
    const auto peer = uuid_from_char(1);
    const auto other_peer = uuid_from_char(2);
    const crypto::hash shared{1}, deferred{2};
    EXPECT_TRUE(req_manager.enqueue_requests({shared, deferred}, peer, false).tx_hashes.empty());
    EXPECT_EQ(req_manager.enqueue_requests({shared}, other_peer).tx_hashes, std::vector<crypto::hash>{shared});
    EXPECT_TRUE(req_manager.remove_request(shared));
    EXPECT_EQ(req_manager.fly_available_requests(peer).tx_hashes, std::vector<crypto::hash>{deferred});
}
//----------------------------------------------------------------------------------------------------------------------
TEST(request_manager, deferred_requests_respect_queue_limit)
{
    request_manager req_manager(2, 0, 2);
    const auto peer = uuid_from_char(1);
    const crypto::hash first{1}, second{2}, overflow{3};
    EXPECT_TRUE(req_manager.enqueue_requests({first, first, second, overflow}, peer, false).tx_hashes.empty());
    EXPECT_FALSE(req_manager.remove_request(overflow));
    EXPECT_TRUE(req_manager.remove_request(first));
    EXPECT_FALSE(req_manager.remove_request(first));
    EXPECT_TRUE(req_manager.enqueue_requests({second, overflow}, peer, false).tx_hashes.empty());
    EXPECT_TRUE(req_manager.remove_request(second));
    EXPECT_EQ(req_manager.fly_available_requests(peer).tx_hashes, std::vector<crypto::hash>{overflow});
}
//----------------------------------------------------------------------------------------------------------------------
TEST(request_manager, canceled_requests_preserve_queue_limit)
{
    request_manager req_manager(2, 30000, 2);
    const auto peer = uuid_from_char(1);
    const std::vector<crypto::hash> hashes{crypto::hash{1}, crypto::hash{2}};
    ASSERT_TRUE(req_manager.enqueue_requests(hashes, peer, false).tx_hashes.empty());

    for (char i = 3; i < 7; ++i)
    {
        req_manager.cancel_peer_requests(peer);
        const crypto::hash overflow{i};
        EXPECT_TRUE(req_manager.enqueue_requests({overflow}, peer).tx_hashes.empty());
        EXPECT_FALSE(req_manager.remove_request(overflow));

        EXPECT_EQ(req_manager.enqueue_requests(hashes, peer).tx_hashes, hashes);
    }
    EXPECT_TRUE(req_manager.remove_request(hashes.front()));
    EXPECT_TRUE(req_manager.remove_request(hashes.back()));
}
//----------------------------------------------------------------------------------------------------------------------
TEST(request_manager, multiple_peers)
{
    const uint8_t MAX_IN_FLIGHT = 4;
    request_manager req_manager(MAX_IN_FLIGHT, 0);

    for (char i = 0; i < MAX_IN_FLIGHT; ++i)
    {
        const crypto::hash hash{i};
        const boost::uuids::uuid peer = uuid_from_char(i);

        ASSERT_EQ(req_manager.enqueue_requests({hash}, peer).tx_hashes.size(), 1);
        ASSERT_EQ(req_manager.enqueue_requests({hash}, peer).tx_hashes.size(), 0);
    }

    // Queue a second source for each hash while the first request is in flight.
    for (char i = 0; i < MAX_IN_FLIGHT; ++i)
    {
        const crypto::hash hash{i};
        const boost::uuids::uuid peer = uuid_from_char(MAX_IN_FLIGHT - i - 1);
        ASSERT_EQ(req_manager.enqueue_requests({hash}, peer).tx_hashes.size(), 0);
    }

    const auto drop_peers = req_manager.remove_stale_requests();
    ASSERT_TRUE(drop_peers.empty());

    for (char i = 0; i < MAX_IN_FLIGHT; ++i)
    {
        const crypto::hash hash{i};
        const boost::uuids::uuid peer = uuid_from_char(MAX_IN_FLIGHT - i - 1);
        const auto tx_hashes = req_manager.fly_available_requests(peer).tx_hashes;

        ASSERT_EQ(tx_hashes.size(), 1);
        ASSERT_EQ(tx_hashes.front(), hash);
    }
}
//----------------------------------------------------------------------------------------------------------------------
TEST(request_manager, shared_hash_has_one_active_source_after_disconnect)
{
    request_manager requests(1);
    const std::vector<crypto::hash> hashes{crypto::hash{1}};
    const auto first = uuid_from_char(1), second = uuid_from_char(2), third = uuid_from_char(3);
    ASSERT_EQ(requests.enqueue_requests(hashes, first).tx_hashes, hashes);
    ASSERT_TRUE(requests.enqueue_requests(hashes, second).tx_hashes.empty());
    ASSERT_TRUE(requests.enqueue_requests(hashes, third).tx_hashes.empty());

    ASSERT_TRUE(requests.remove_peer(first));
    EXPECT_EQ(requests.fly_available_requests(second).tx_hashes, hashes);
    EXPECT_TRUE(requests.fly_available_requests(third).tx_hashes.empty());
    EXPECT_TRUE(requests.remove_request(hashes.front()));
    EXPECT_FALSE(requests.remove_peer(second));
    EXPECT_FALSE(requests.remove_peer(third));
}
//----------------------------------------------------------------------------------------------------------------------
namespace
{
    struct request_manager_timing : testing::Test
    {
        std::chrono::steady_clock::time_point now{};
        request_manager manager{2, 30000, 4, 3600000, [this] { return now; }};
        const boost::uuids::uuid first = uuid_from_char(1), second = uuid_from_char(2), third = uuid_from_char(3);
        const crypto::hash hash{1}, other{2};
    };
}
//----------------------------------------------------------------------------------------------------------------------
TEST_F(request_manager_timing, stagger_by_candidate_direction)
{
    const auto initial = manager.enqueue_requests({hash, other}, first);
    ASSERT_EQ(initial.tx_hashes.size(), 2);
    EXPECT_TRUE(manager.enqueue_requests({hash}, second).tx_hashes.empty());
    EXPECT_TRUE(manager.enqueue_requests({hash, other}, third, true, true).tx_hashes.empty());

    now += std::chrono::milliseconds{4999};
    EXPECT_TRUE(manager.fly_available_requests(second).tx_hashes.empty());
    now += std::chrono::milliseconds{1};
    EXPECT_TRUE(manager.fly_available_requests(third, true).tx_hashes.empty());
    EXPECT_EQ(manager.fly_available_requests(second).tx_hashes, std::vector<crypto::hash>{hash});
    now += std::chrono::milliseconds{4999};
    EXPECT_TRUE(manager.fly_available_requests(third, true).tx_hashes.empty());
    now += std::chrono::milliseconds{1};
    // Both the second backup for hash and the first backup for other are due.
    EXPECT_EQ(manager.enqueue_requests({hash, other}, third, true, true).tx_hashes, initial.tx_hashes);

    // Neither a duplicate announcement nor the backup changes the original nonce.
    EXPECT_TRUE(manager.enqueue_requests({hash, other}, first).tx_hashes.empty());
    EXPECT_TRUE(manager.start_processing_txs(first, initial.nonce, 2));
}
//----------------------------------------------------------------------------------------------------------------------
TEST_F(request_manager_timing, either_response_can_complete_both_requests)
{
    for (const bool backup_first : {false, true})
    {
        const auto primary = manager.enqueue_requests({hash, other}, first);
        ASSERT_EQ(primary.tx_hashes.size(), 2);
        now += std::chrono::seconds{5};
        const auto backup = manager.enqueue_requests({hash, other}, second);
        ASSERT_EQ(backup.tx_hashes.size(), 2);
        EXPECT_TRUE(manager.enqueue_requests({hash, other}, third).tx_hashes.empty());

        const auto& winner = backup_first ? second : first;
        const auto& loser = backup_first ? first : second;
        const auto nonce = backup_first ? backup.nonce : primary.nonce;
        ASSERT_TRUE(manager.start_processing_txs(winner, nonce, 2));
        EXPECT_TRUE(manager.remove_request(hash));
        EXPECT_TRUE(manager.remove_request(other));
        EXPECT_FALSE(manager.finish_processing_txs(winner, nonce));
        EXPECT_FALSE(manager.start_processing_txs(loser, backup_first ? primary.nonce : backup.nonce, 2));
        EXPECT_TRUE(manager.fly_available_requests(third).tx_hashes.empty());
    }
}
//----------------------------------------------------------------------------------------------------------------------
TEST_F(request_manager_timing, overlapping_replies_release_both_peers)
{
    const auto primary = manager.enqueue_requests({hash}, first);
    now += std::chrono::seconds{5};
    const auto backup = manager.enqueue_requests({hash}, second);
    ASSERT_TRUE(manager.start_processing_txs(first, primary.nonce, 1));
    ASSERT_TRUE(manager.start_processing_txs(second, backup.nonce, 1));

    // Both replies reached validation before either completed the request.
    ASSERT_TRUE(manager.remove_request(hash));
    EXPECT_FALSE(manager.finish_processing_txs(first, primary.nonce));
    EXPECT_FALSE(manager.finish_processing_txs(second, backup.nonce));
    for (const auto& peer : {first, second})
    {
        EXPECT_EQ(manager.enqueue_requests({hash, other}, peer).tx_hashes.size(), 2);
        EXPECT_TRUE(manager.remove_request(hash));
        EXPECT_TRUE(manager.remove_request(other));
    }
}
//----------------------------------------------------------------------------------------------------------------------
TEST_F(request_manager_timing, partial_backup_preserves_primary_batch)
{
    const auto primary = manager.enqueue_requests({hash, other}, first);
    now += std::chrono::seconds{5};
    const auto backup = manager.enqueue_requests({hash, other}, second);
    ASSERT_TRUE(manager.start_processing_txs(second, backup.nonce, 1));
    ASSERT_TRUE(manager.remove_request(hash));
    EXPECT_TRUE(manager.finish_processing_txs(second, backup.nonce));
    EXPECT_TRUE(manager.enqueue_requests({other}, third).tx_hashes.empty());
    ASSERT_TRUE(manager.start_processing_txs(first, primary.nonce, 1));
    EXPECT_TRUE(manager.remove_request(other));
    EXPECT_FALSE(manager.finish_processing_txs(first, primary.nonce));
    EXPECT_TRUE(manager.fly_available_requests(third).tx_hashes.empty());
}
//----------------------------------------------------------------------------------------------------------------------
TEST_F(request_manager_timing, silent_inbound_sources_do_not_block_later_announcers)
{
    const auto fourth = uuid_from_char(4), fifth = uuid_from_char(5);
    const auto primary = manager.enqueue_requests({hash}, first, true, true);
    ASSERT_EQ(primary.tx_hashes.size(), 1);
    for (const auto& peer : {second, third, fourth, fifth})
        ASSERT_TRUE(manager.enqueue_requests({hash}, peer, true, true).tx_hashes.empty());

    now += std::chrono::milliseconds{9999};
    EXPECT_TRUE(manager.fly_available_requests(second, true).tx_hashes.empty());
    now += std::chrono::milliseconds{1};
    ASSERT_EQ(manager.enqueue_requests({hash}, second, true, true).tx_hashes.size(), 1);
    for (const auto& peer : {third, fourth})
    {
        now += std::chrono::milliseconds{4999};
        EXPECT_TRUE(manager.enqueue_requests({hash}, peer, true, true).tx_hashes.empty());
        now += std::chrono::milliseconds{1};
        ASSERT_EQ(manager.fly_available_requests(peer, true).tx_hashes.size(), 1);
        EXPECT_TRUE(manager.fly_available_requests(fifth, true).tx_hashes.empty());
    }

    // At 25s a fifth inbound peer can deliver before any of the four time out.
    now += std::chrono::seconds{5};
    const auto response = manager.fly_available_requests(fifth, true);
    ASSERT_EQ(response.tx_hashes, std::vector<crypto::hash>{hash});
    ASSERT_TRUE(manager.start_processing_txs(fifth, response.nonce, 1));
    ASSERT_TRUE(manager.remove_request(hash));
    EXPECT_FALSE(manager.finish_processing_txs(fifth, response.nonce));
    now += std::chrono::milliseconds{4999};
    EXPECT_FALSE(manager.start_processing_txs(first, primary.nonce, 0));
    for (const auto& peer : {first, second, third, fourth, fifth})
        EXPECT_FALSE(manager.remove_peer(peer));
}
//----------------------------------------------------------------------------------------------------------------------
TEST_F(request_manager_timing, disconnecting_backup_preserves_next_deadline)
{
    ASSERT_EQ(manager.enqueue_requests({hash}, first).tx_hashes.size(), 1);
    now += std::chrono::seconds{5};
    ASSERT_EQ(manager.enqueue_requests({hash}, second).tx_hashes.size(), 1);
    ASSERT_TRUE(manager.enqueue_requests({hash}, third).tx_hashes.empty());
    ASSERT_TRUE(manager.remove_peer(second));

    // The primary still carries the deadline set when the backup started.
    now += std::chrono::milliseconds{4999};
    EXPECT_TRUE(manager.fly_available_requests(third).tx_hashes.empty());
    now += std::chrono::milliseconds{1};
    EXPECT_EQ(manager.fly_available_requests(third).tx_hashes, std::vector<crypto::hash>{hash});
}
//----------------------------------------------------------------------------------------------------------------------
TEST_F(request_manager_timing, late_empty_reply_preserves_next_backup_deadline)
{
    const auto primary = manager.enqueue_requests({hash}, first, true, true);
    ASSERT_EQ(primary.tx_hashes.size(), 1);
    now += std::chrono::seconds{25};
    ASSERT_EQ(manager.enqueue_requests({hash}, second, true, true).tx_hashes.size(), 1);
    ASSERT_TRUE(manager.enqueue_requests({hash}, third, true, true).tx_hashes.empty());

    // The primary replies empty just before its timeout and announces again.
    now += std::chrono::milliseconds{4999};
    ASSERT_TRUE(manager.start_processing_txs(first, primary.nonce, 0));
    ASSERT_TRUE(manager.finish_processing_txs(first, primary.nonce));
    EXPECT_TRUE(manager.enqueue_requests({hash}, first, true, true).tx_hashes.empty());
    EXPECT_TRUE(manager.fly_available_requests(third, true).tx_hashes.empty());

    // Only the primary is on cooldown. The queue can still use the third peer.
    now += std::chrono::milliseconds{1};
    EXPECT_TRUE(manager.remove_stale_requests().empty());
    EXPECT_TRUE(manager.fly_available_requests(first, true).tx_hashes.empty());
    EXPECT_EQ(manager.fly_available_requests(third, true).tx_hashes, std::vector<crypto::hash>{hash});
}
//----------------------------------------------------------------------------------------------------------------------
TEST_F(request_manager_timing, later_requests_do_not_extend_timeouts)
{
    const auto primary = manager.enqueue_requests({hash}, first);
    now += std::chrono::seconds{5};
    const auto backup = manager.enqueue_requests({hash}, second);
    ASSERT_EQ(backup.tx_hashes.size(), 1);
    now += std::chrono::seconds{25};
    EXPECT_TRUE(manager.remove_stale_requests().empty());
    EXPECT_FALSE(manager.start_processing_txs(first, primary.nonce, 0));
    EXPECT_EQ(manager.enqueue_requests({hash}, third).tx_hashes, std::vector<crypto::hash>{hash});
    ASSERT_TRUE(manager.start_processing_txs(second, backup.nonce, 0));
    ASSERT_TRUE(manager.finish_processing_txs(second, backup.nonce));
    EXPECT_TRUE(manager.fly_available_requests(third).tx_hashes.empty());
}
//----------------------------------------------------------------------------------------------------------------------
TEST_F(request_manager_timing, outstanding_requests_per_hash_are_bounded_between_timeout_checks)
{
    for (char i = 1; i <= 6; ++i)
    {
        ASSERT_EQ(manager.enqueue_requests({hash}, uuid_from_char(i)).tx_hashes.size(), 1);
        now += std::chrono::seconds{5};
    }

    // The first request is due to expire, but cleanup has not run yet.
    const auto seventh = uuid_from_char(7);
    EXPECT_EQ(manager.enqueue_requests({hash, other}, seventh).tx_hashes, std::vector<crypto::hash>{other});
    EXPECT_TRUE(manager.fly_available_requests(seventh).tx_hashes.empty());
    EXPECT_TRUE(manager.remove_stale_requests().empty());
    EXPECT_EQ(manager.fly_available_requests(seventh).tx_hashes, std::vector<crypto::hash>{hash});
}
//----------------------------------------------------------------------------------------------------------------------
TEST_F(request_manager_timing, processing_any_response_pauses_backups)
{
    const auto primary = manager.enqueue_requests({hash, other}, first);
    now += std::chrono::seconds{5};
    const auto backup = manager.enqueue_requests({hash, other}, second);
    ASSERT_TRUE(manager.start_processing_txs(first, primary.nonce, 0));
    now += std::chrono::seconds{5};
    EXPECT_TRUE(manager.enqueue_requests({hash, other}, third).tx_hashes.empty());
    ASSERT_TRUE(manager.finish_processing_txs(first, primary.nonce));
    ASSERT_TRUE(manager.start_processing_txs(second, backup.nonce, 1));
    EXPECT_TRUE(manager.fly_available_requests(third).tx_hashes.empty());
    ASSERT_TRUE(manager.remove_request(hash));
    ASSERT_TRUE(manager.finish_processing_txs(second, backup.nonce));
    EXPECT_EQ(manager.fly_available_requests(third).tx_hashes, std::vector<crypto::hash>{other});
}
//----------------------------------------------------------------------------------------------------------------------
TEST_F(request_manager_timing, processing_and_sync_cancellation)
{
    const auto primary = manager.enqueue_requests({hash}, first);
    ASSERT_TRUE(manager.start_processing_txs(first, primary.nonce, 1));
    now += std::chrono::seconds{10};
    EXPECT_TRUE(manager.enqueue_requests({hash}, second).tx_hashes.empty());
    manager.cancel_peer_requests(first);
    EXPECT_EQ(manager.fly_available_requests(second).tx_hashes, std::vector<crypto::hash>{hash});
    EXPECT_TRUE(manager.fly_available_requests(first).tx_hashes.empty());
    now += std::chrono::seconds{5};
    EXPECT_EQ(manager.fly_available_requests(first).tx_hashes, std::vector<crypto::hash>{hash});
    EXPECT_FALSE(manager.finish_processing_txs(first, primary.nonce));
    ASSERT_TRUE(manager.remove_peer(first));
    EXPECT_TRUE(manager.enqueue_requests({hash}, third).tx_hashes.empty());
    manager.cancel_peer_requests(second);
    EXPECT_EQ(manager.fly_available_requests(third).tx_hashes, std::vector<crypto::hash>{hash});
}
//----------------------------------------------------------------------------------------------------------------------
TEST_F(request_manager_timing, partial_response_only_delays_omitted_hash_at_that_peer)
{
    const auto request = manager.enqueue_requests({hash, other}, first);
    ASSERT_TRUE(manager.start_processing_txs(first, request.nonce, 1));
    ASSERT_TRUE(manager.remove_request(hash));
    ASSERT_TRUE(manager.finish_processing_txs(first, request.nonce));
    EXPECT_EQ(manager.enqueue_requests({hash, other}, first).tx_hashes, std::vector<crypto::hash>{hash});
    EXPECT_EQ(manager.enqueue_requests({other}, second).tx_hashes, std::vector<crypto::hash>{other});
    ASSERT_TRUE(manager.remove_request(other));
    EXPECT_EQ(manager.enqueue_requests({other}, first).tx_hashes, std::vector<crypto::hash>{other});
}
//----------------------------------------------------------------------------------------------------------------------
TEST_F(request_manager_timing, reannouncement_does_not_extend_cooldown)
{
    const auto request = manager.enqueue_requests({hash, other}, first);
    ASSERT_TRUE(manager.start_processing_txs(first, request.nonce, 0));
    ASSERT_TRUE(manager.finish_processing_txs(first, request.nonce));
    EXPECT_TRUE(manager.enqueue_requests({hash}, first).tx_hashes.empty());
    now += std::chrono::milliseconds{29999};
    EXPECT_TRUE(manager.enqueue_requests({hash}, first).tx_hashes.empty());
    EXPECT_TRUE(manager.fly_available_requests(first).tx_hashes.empty());
    now += std::chrono::milliseconds{1};
    // Only the re-announced hash can be retried.
    const auto retry = manager.fly_available_requests(first);
    EXPECT_EQ(retry.tx_hashes, std::vector<crypto::hash>{hash});
    EXPECT_NE(retry.nonce, request.nonce);
    EXPECT_TRUE(manager.remove_stale_requests().empty());
    EXPECT_EQ(manager.enqueue_requests({other}, first).tx_hashes, std::vector<crypto::hash>{other});
}
//----------------------------------------------------------------------------------------------------------------------
TEST_F(request_manager_timing, timeout_cooldown_survives_sync_but_not_disconnect)
{
    ASSERT_EQ(manager.enqueue_requests({hash}, first).tx_hashes.size(), 1);
    now += std::chrono::seconds{30};
    EXPECT_TRUE(manager.remove_stale_requests().empty());
    manager.cancel_peer_requests(first);
    EXPECT_TRUE(manager.enqueue_requests({hash}, first).tx_hashes.empty());
    EXPECT_TRUE(manager.remove_peer(first));
    EXPECT_EQ(manager.enqueue_requests({hash}, first).tx_hashes, std::vector<crypto::hash>{hash});
}
//----------------------------------------------------------------------------------------------------------------------
TEST_F(request_manager_timing, overlapping_omissions_are_independent)
{
    const auto primary = manager.enqueue_requests({hash}, first);
    now += std::chrono::seconds{5};
    EXPECT_TRUE(manager.enqueue_requests({hash}, first).tx_hashes.empty());
    const auto backup = manager.enqueue_requests({hash}, second);
    ASSERT_TRUE(manager.start_processing_txs(first, primary.nonce, 0));
    ASSERT_TRUE(manager.finish_processing_txs(first, primary.nonce));
    ASSERT_TRUE(manager.start_processing_txs(second, backup.nonce, 0));
    ASSERT_TRUE(manager.finish_processing_txs(second, backup.nonce));

    EXPECT_TRUE(manager.enqueue_requests({hash}, first).tx_hashes.empty());
    EXPECT_TRUE(manager.enqueue_requests({hash}, second).tx_hashes.empty());
    ASSERT_TRUE(manager.remove_peer(first));
    EXPECT_TRUE(manager.fly_available_requests(second).tx_hashes.empty());
    EXPECT_EQ(manager.enqueue_requests({hash}, third).tx_hashes, std::vector<crypto::hash>{hash});
}
//----------------------------------------------------------------------------------------------------------------------
TEST_F(request_manager_timing, cooldown_history_is_bounded_per_connection)
{
    const crypto::hash newest{3};
    for (const auto& omitted : {hash, other, newest})
    {
        const auto request = manager.enqueue_requests({omitted}, first);
        ASSERT_TRUE(manager.start_processing_txs(first, request.nonce, 0));
        ASSERT_TRUE(manager.finish_processing_txs(first, request.nonce));
        now += std::chrono::seconds{1};
    }
    // The limit is two entries for this connection. The oldest has been evicted.
    EXPECT_EQ(manager.enqueue_requests({hash, other, newest}, first).tx_hashes, std::vector<crypto::hash>{hash});
    EXPECT_EQ(manager.enqueue_requests({newest}, second).tx_hashes, std::vector<crypto::hash>{newest});
}
//----------------------------------------------------------------------------------------------------------------------
TEST_F(request_manager_timing, silent_peer_is_dropped_when_backups_deliver)
{
    for (size_t round = 1; round <= P2P_MIN_SAMPLE_SIZE_FOR_DROPPING; ++round)
    {
        ASSERT_EQ(manager.enqueue_requests({hash}, first).tx_hashes.size(), 1);
        now += std::chrono::seconds{5};
        const auto backup = manager.enqueue_requests({hash}, second);
        ASSERT_EQ(backup.tx_hashes.size(), 1);
        ASSERT_TRUE(manager.start_processing_txs(second, backup.nonce, 1));
        ASSERT_TRUE(manager.remove_request(hash));

        // The delivered transaction is no longer queued anywhere.
        EXPECT_FALSE(manager.remove_request(hash));
        now += std::chrono::milliseconds{24999};
        EXPECT_TRUE(manager.remove_stale_requests().empty());
        now += std::chrono::milliseconds{1};
        const auto dropped = manager.remove_stale_requests();
        EXPECT_EQ(dropped.count(first), round == P2P_MIN_SAMPLE_SIZE_FOR_DROPPING);
        EXPECT_EQ(dropped.count(second), 0);
        EXPECT_TRUE(manager.remove_stale_requests().empty()); // counted once
    }
}
//----------------------------------------------------------------------------------------------------------------------
TEST_F(request_manager_timing, slow_peer_is_kept_when_backups_deliver)
{
    for (size_t round = 0; round < P2P_MIN_SAMPLE_SIZE_FOR_DROPPING; ++round)
    {
        const auto primary = manager.enqueue_requests({hash}, first);
        ASSERT_EQ(primary.tx_hashes.size(), 1);
        now += std::chrono::seconds{5};
        const auto backup = manager.enqueue_requests({hash}, second);
        ASSERT_TRUE(manager.start_processing_txs(second, backup.nonce, 1));
        ASSERT_TRUE(manager.remove_request(hash));

        now += std::chrono::seconds{3};
        EXPECT_FALSE(manager.start_processing_txs(first, primary.nonce, 1));
        now += std::chrono::seconds{30};
        EXPECT_TRUE(manager.remove_stale_requests().empty());
    }

    // The slow replies must count as successes. After as many misses the
    // peer has missed half its rounds, below the disconnect threshold.
    for (size_t round = 0; round < P2P_MIN_SAMPLE_SIZE_FOR_DROPPING; ++round)
    {
        ASSERT_EQ(manager.enqueue_requests({hash}, first).tx_hashes.size(), 1);
        ASSERT_TRUE(manager.remove_request(hash));
        now += std::chrono::seconds{30};
        EXPECT_TRUE(manager.remove_stale_requests().empty());
    }
}
//----------------------------------------------------------------------------------------------------------------------
TEST_F(request_manager_timing, reply_to_later_batch_settles_overlapping_round)
{
    for (size_t round = 0; round < P2P_MIN_SAMPLE_SIZE_FOR_DROPPING; ++round)
    {
        const auto earlier = manager.enqueue_requests({hash}, first);
        ASSERT_EQ(earlier.tx_hashes.size(), 1);
        EXPECT_EQ(manager.fly_available_requests(first).nonce, 0);
        now += std::chrono::seconds{1};
        const auto later = manager.enqueue_requests({other}, first);
        ASSERT_EQ(later.tx_hashes.size(), 1);
        EXPECT_EQ(later.nonce, earlier.nonce + 1);
        ASSERT_TRUE(manager.remove_request(other));
        ASSERT_TRUE(manager.remove_request(hash));
        EXPECT_FALSE(manager.start_processing_txs(first, later.nonce, 0));
        now += std::chrono::seconds{30};
        EXPECT_TRUE(manager.remove_stale_requests().empty());
    }
}
//----------------------------------------------------------------------------------------------------------------------
TEST_F(request_manager_timing, reply_from_previous_round_only_completes_its_own_request)
{
    uint64_t previous = 0;
    for (size_t round = 1; round <= P2P_MIN_SAMPLE_SIZE_FOR_DROPPING; ++round)
    {
        ASSERT_EQ(manager.enqueue_requests({hash}, first).tx_hashes.size(), 1);
        ASSERT_TRUE(manager.remove_request(hash));
        if (previous != 0)
        {
            // This batch is only 25 seconds old, but its round already timed out.
            ASSERT_TRUE(manager.start_processing_txs(first, previous, 1));
            ASSERT_TRUE(manager.remove_request(other));
        }

        now += std::chrono::seconds{5};
        const auto later = manager.enqueue_requests({other}, first);
        ASSERT_EQ(later.tx_hashes.size(), 1);
        previous = later.nonce;
        now += std::chrono::seconds{25};
        EXPECT_EQ(manager.remove_stale_requests().count(first), round == P2P_MIN_SAMPLE_SIZE_FOR_DROPPING);
    }
}
//----------------------------------------------------------------------------------------------------------------------
TEST_F(request_manager_timing, invalid_replies_do_not_clear_unanswered_round)
{
    for (size_t round = 1; round <= P2P_MIN_SAMPLE_SIZE_FOR_DROPPING; ++round)
    {
        const auto request = manager.enqueue_requests({hash}, first);
        ASSERT_EQ(request.tx_hashes.size(), 1);
        ASSERT_TRUE(manager.remove_request(hash));
        EXPECT_FALSE(manager.start_processing_txs(first, request.nonce - 1, 1));
        EXPECT_FALSE(manager.start_processing_txs(first, request.nonce + 1, 1));
        EXPECT_FALSE(manager.start_processing_txs(second, request.nonce, 1));
        EXPECT_FALSE(manager.start_processing_txs(first, request.nonce, 3));
        now += std::chrono::seconds{30};
        EXPECT_EQ(manager.remove_stale_requests().count(first), round == P2P_MIN_SAMPLE_SIZE_FOR_DROPPING);
    }
}
//----------------------------------------------------------------------------------------------------------------------
TEST_F(request_manager_timing, unanswered_request_does_not_outlive_connection_or_sync)
{
    for (const bool disconnect : {false, true})
    {
        for (size_t round = 0; round < 2 * P2P_MIN_SAMPLE_SIZE_FOR_DROPPING; ++round)
        {
            ASSERT_EQ(manager.enqueue_requests({hash}, first).tx_hashes.size(), 1);
            ASSERT_TRUE(manager.remove_request(hash));
            if (disconnect)
                manager.remove_peer(first);
            else
                manager.cancel_peer_requests(first);
            now += std::chrono::seconds{30};
            EXPECT_TRUE(manager.remove_stale_requests().empty());
        }
    }
}
//----------------------------------------------------------------------------------------------------------------------
TEST(request_manager, overlapping_requests_count_as_one_missed_round)
{
    const uint8_t MAX_IN_FLIGHT = P2P_MIN_SAMPLE_SIZE_FOR_DROPPING;
    request_manager req_manager(MAX_IN_FLIGHT, 0);

    const boost::uuids::uuid peer{};

    const auto answered = req_manager.enqueue_requests({crypto::hash{0}}, peer);
    ASSERT_EQ(req_manager.enqueue_requests({crypto::hash{1}}, peer).tx_hashes.size(), 1);
    ASSERT_TRUE(req_manager.start_processing_txs(peer, answered.nonce, 0));
    ASSERT_TRUE(req_manager.finish_processing_txs(peer, answered.nonce));
    EXPECT_TRUE(req_manager.remove_stale_requests().empty());

    for (char i = 0; i < MAX_IN_FLIGHT; ++i)
        ASSERT_EQ(req_manager.enqueue_requests({crypto::hash{i}}, peer).tx_hashes.size(), 1);

    EXPECT_TRUE(req_manager.remove_stale_requests().empty());
    for (size_t round = 3; round <= P2P_MIN_SAMPLE_SIZE_FOR_DROPPING; ++round)
    {
        ASSERT_EQ(req_manager.enqueue_requests({crypto::hash{1}}, peer).tx_hashes.size(), 1);
        EXPECT_EQ(req_manager.remove_stale_requests().count(peer), round == P2P_MIN_SAMPLE_SIZE_FOR_DROPPING);
    }
}
//----------------------------------------------------------------------------------------------------------------------
TEST(request_manager, dont_rm_processing_txs)
{
    const uint8_t MAX_IN_FLIGHT = P2P_MIN_SAMPLE_SIZE_FOR_DROPPING;
    request_manager req_manager(MAX_IN_FLIGHT, 0);

    const boost::uuids::uuid peer{};

    std::vector<crypto::hash> init_hashes;
    init_hashes.reserve(MAX_IN_FLIGHT);
    for (char i = 0; i < MAX_IN_FLIGHT; ++i)
        init_hashes.emplace_back(crypto::hash{i});
    const auto tx_req = req_manager.enqueue_requests(init_hashes, peer);
    ASSERT_EQ(tx_req.tx_hashes, init_hashes);
    ASSERT_EQ(tx_req.nonce, 1);

    ASSERT_TRUE(req_manager.start_processing_txs(peer, tx_req.nonce, init_hashes.size() - 1));

    const auto drop_peers = req_manager.remove_stale_requests();
    ASSERT_EQ(drop_peers.size(), 0);

    for (auto it = init_hashes.begin(); it != init_hashes.end() - 1; ++it)
        ASSERT_TRUE(req_manager.remove_request(*it));
    ASSERT_TRUE(req_manager.finish_processing_txs(peer, tx_req.nonce));
    ASSERT_FALSE(req_manager.remove_request(init_hashes.back()));
    ASSERT_FALSE(req_manager.finish_processing_txs(peer, tx_req.nonce));
    req_manager.remove_peer(peer);
}
//----------------------------------------------------------------------------------------------------------------------
TEST(request_manager, dont_rm_processing_txs_enqueue_overage)
{
    const uint8_t MAX_IN_FLIGHT = 2;
    request_manager req_manager(MAX_IN_FLIGHT, 0);

    const boost::uuids::uuid peer{};

    const uint8_t TOTAL_TXS = MAX_IN_FLIGHT + 1;
    std::vector<crypto::hash> init_hashes;
    init_hashes.reserve(TOTAL_TXS);
    for (char i = 0; i < TOTAL_TXS; ++i)
        init_hashes.emplace_back(crypto::hash{i});
    const auto tx_req = req_manager.enqueue_requests(init_hashes, peer);
    ASSERT_EQ(tx_req.tx_hashes, std::vector<crypto::hash>(init_hashes.begin(), init_hashes.begin() + MAX_IN_FLIGHT));
    ASSERT_EQ(tx_req.nonce, 1);

    ASSERT_TRUE(req_manager.remove_request(init_hashes.front()));

    const auto tx_req2 = req_manager.fly_available_requests(peer);
    ASSERT_EQ(tx_req2.tx_hashes, std::vector<crypto::hash>{init_hashes.back()});
    ASSERT_EQ(tx_req2.nonce, 2);

    ASSERT_TRUE(req_manager.start_processing_txs(peer, tx_req2.nonce, tx_req2.tx_hashes.size()));

    // Only the request outside the response being validated should expire.
    static_assert(P2P_MIN_SAMPLE_SIZE_FOR_DROPPING > 1);
    const auto drop_peers = req_manager.remove_stale_requests();
    ASSERT_EQ(drop_peers.size(), 0);
    ASSERT_FALSE(req_manager.remove_request(init_hashes.at(1)));
    ASSERT_TRUE(req_manager.remove_request(init_hashes.back()));
}
//----------------------------------------------------------------------------------------------------------------------
//----------------------------------------------------------------------------------------------------------------------
TEST(request_manager, cap_queued_requests)
{
    const boost::uuids::uuid peer = uuid_from_char(1);

    // 1 request in flight, at most 2 requests per peer. Removing a request frees a slot.
    {
        request_manager req_manager(1, 30000, 2);
        const auto req = req_manager.enqueue_requests({crypto::hash{1}}, peer);
        ASSERT_EQ(req.tx_hashes.size(), 1); // flies
        ASSERT_EQ(req_manager.enqueue_requests({crypto::hash{2}}, peer).tx_hashes.size(), 0); // queued
        ASSERT_EQ(req_manager.enqueue_requests({crypto::hash{3}}, peer).tx_hashes.size(), 0); // dropped
        ASSERT_TRUE(req_manager.remove_request(crypto::hash{2}));
        ASSERT_EQ(req_manager.enqueue_requests({crypto::hash{3}}, peer).tx_hashes.size(), 0); // queued
        ASSERT_TRUE(req_manager.start_processing_txs(peer, req.nonce, 0));
        ASSERT_TRUE(req_manager.finish_processing_txs(peer, req.nonce)); // empty reply frees hash 1
        const auto tx_hashes = req_manager.fly_available_requests(peer).tx_hashes;
        ASSERT_EQ(tx_hashes.size(), 1);
        ASSERT_EQ(tx_hashes.front(), crypto::hash{3});
    }

    // Same with a 0 ms timeout: removing a stale request frees a slot.
    {
        request_manager req_manager(1, 0, 2);
        ASSERT_EQ(req_manager.enqueue_requests({crypto::hash{1}}, peer).tx_hashes.size(), 1); // flies
        ASSERT_EQ(req_manager.enqueue_requests({crypto::hash{2}}, peer).tx_hashes.size(), 0); // queued
        req_manager.remove_stale_requests(); // removes hash 1
        ASSERT_EQ(req_manager.fly_available_requests(peer).tx_hashes.size(), 1); // hash 2 flies
        ASSERT_EQ(req_manager.enqueue_requests({crypto::hash{3}}, peer).tx_hashes.size(), 0); // queued
        req_manager.remove_stale_requests(); // removes hash 2
        const auto tx_hashes = req_manager.fly_available_requests(peer).tx_hashes;
        ASSERT_EQ(tx_hashes.size(), 1);
        ASSERT_EQ(tx_hashes.front(), crypto::hash{3});
    }
}

TEST(request_manager, finish_response_preserves_other_peers_and_nonces)
{
    request_manager req_manager(2);
    const auto peer = uuid_from_char(1);
    const auto other_peer = uuid_from_char(2);
    const crypto::hash received{1}, omitted{2}, later{3};
    const auto first = req_manager.enqueue_requests({received, omitted}, peer);
    ASSERT_EQ(first.tx_hashes.size(), 2);
    ASSERT_TRUE(req_manager.enqueue_requests({received, omitted}, other_peer).tx_hashes.empty());
    ASSERT_TRUE(req_manager.start_processing_txs(peer, first.nonce, 1));
    ASSERT_TRUE(req_manager.remove_request(received));

    const auto second = req_manager.enqueue_requests({later}, peer);
    ASSERT_EQ(second.tx_hashes, std::vector<crypto::hash>{later});
    ASSERT_NE(first.nonce, second.nonce);
    ASSERT_TRUE(req_manager.finish_processing_txs(peer, first.nonce));
    ASSERT_TRUE(req_manager.remove_request(later));

    ASSERT_EQ(req_manager.fly_available_requests(other_peer).tx_hashes, std::vector<crypto::hash>{omitted});
    ASSERT_TRUE(req_manager.remove_request(omitted));
    ASSERT_FALSE(req_manager.finish_processing_txs(peer, first.nonce));
    ASSERT_EQ(req_manager.enqueue_requests({received, omitted}, peer).tx_hashes.size(), 2);
}

TEST(request_manager, unsolicited_or_oversized_response_does_not_suspend_timeouts)
{
    request_manager req_manager(1, 0);
    const auto peer = uuid_from_char(1);
    const crypto::hash in_flight{1}, queued{2};
    const auto request = req_manager.enqueue_requests({in_flight, queued}, peer);
    ASSERT_EQ(request.tx_hashes, std::vector<crypto::hash>{in_flight});
    EXPECT_FALSE(req_manager.start_processing_txs(peer, 0, 0));
    EXPECT_FALSE(req_manager.start_processing_txs(peer, request.nonce + 1, 0));
    EXPECT_FALSE(req_manager.start_processing_txs(peer, request.nonce, 2));
    EXPECT_FALSE(req_manager.finish_processing_txs(peer, 0));
    EXPECT_FALSE(req_manager.finish_processing_txs(peer, request.nonce));
    EXPECT_TRUE(req_manager.remove_stale_requests().empty());
    EXPECT_FALSE(req_manager.remove_request(in_flight));
    EXPECT_EQ(req_manager.fly_available_requests(peer).tx_hashes, std::vector<crypto::hash>{queued});
}

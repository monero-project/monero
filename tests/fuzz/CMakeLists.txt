# Copyright (c) 2014-2024, The Monero Project
#
# All rights reserved.
#
# Redistribution and use in source and binary forms, with or without modification, are
# permitted provided that the following conditions are met:
#
# 1. Redistributions of source code must retain the above copyright notice, this list of
#    conditions and the following disclaimer.
#
# 2. Redistributions in binary form must reproduce the above copyright notice, this list
#    of conditions and the following disclaimer in the documentation and/or other
#    materials provided with the distribution.
#
# 3. Neither the name of the copyright holder nor the names of its contributors may be
#    used to endorse or promote products derived from this software without specific
#    prior written permission.
#
# THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND ANY
# EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF
# MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL
# THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
# SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
# PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
# INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT,
# STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF
# THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

add_subdirectory(gen_corpus)

if(OSSFUZZ)
# Add the include path for <fuzzer/FuzzedDataProvider.h>
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/include)

# Recompile perf_timer for fuzzing
add_library(fuzz_unsafe_macro OBJECT
  ${PROJECT_SOURCE_DIR}/src/common/perf_timer.cpp)
target_compile_definitions(fuzz_unsafe_macro
  PRIVATE FUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION)

monero_add_minimal_executable(fuzz_rpc
  fuzz_rpc/initialisation.cpp
  fuzz_rpc/rpc_endpoints.cpp
  fuzz_rpc/fuzz_rpc.cpp
  $<TARGET_OBJECTS:fuzz_unsafe_macro>)
target_compile_definitions(fuzz_rpc PRIVATE SAFE)
target_link_libraries(fuzz_rpc
  PRIVATE
    rpc
    ${CMAKE_THREAD_LIBS_INIT}
    ${EXTRA_LIBRARIES}
    $ENV{LIB_FUZZING_ENGINE})
set_property(TARGET fuzz_rpc
  PROPERTY
    FOLDER "tests")

monero_add_minimal_executable(fuzz_rpc_full
  fuzz_rpc/initialisation.cpp
  fuzz_rpc/rpc_endpoints.cpp
  fuzz_rpc/fuzz_rpc.cpp
  $<TARGET_OBJECTS:fuzz_unsafe_macro>)
target_link_libraries(fuzz_rpc_full
  PRIVATE
    rpc
    ${CMAKE_THREAD_LIBS_INIT}
    ${EXTRA_LIBRARIES}
    $ENV{LIB_FUZZING_ENGINE})
set_property(TARGET fuzz_rpc_full
  PROPERTY
    FOLDER "tests")

monero_add_minimal_executable(fuzz_rpc_full_no_exceptions
  fuzz_rpc/initialisation.cpp
  fuzz_rpc/rpc_endpoints.cpp
  fuzz_rpc/fuzz_rpc.cpp
  $<TARGET_OBJECTS:fuzz_unsafe_macro>)
target_compile_definitions(fuzz_rpc_full_no_exceptions PRIVATE CATCH_ALL_EXCEPTIONS)
target_link_libraries(fuzz_rpc_full_no_exceptions
  PRIVATE
    rpc
    ${CMAKE_THREAD_LIBS_INIT}
    ${EXTRA_LIBRARIES}
    $ENV{LIB_FUZZING_ENGINE})
set_property(TARGET fuzz_rpc_full_no_exceptions
  PROPERTY
    FOLDER "tests")

monero_add_minimal_executable(fuzz_zmq
  fuzz_rpc/zmq_endpoints.cpp
  fuzz_rpc/fuzz_zmq.cpp)
target_link_libraries(fuzz_zmq
  PRIVATE
    rpc_pub
    ${CMAKE_THREAD_LIBS_INIT}
    ${EXTRA_LIBRARIES}
    $ENV{LIB_FUZZING_ENGINE})
set_property(TARGET fuzz_zmq
  PROPERTY
    FOLDER "tests")

monero_add_minimal_executable(wallet-proof-uri_fuzz_tests wallet-proof-uri.cpp fuzzer.cpp)
target_link_libraries(wallet-proof-uri_fuzz_tests
  PRIVATE
    wallet
    cryptonote_core
    p2p
    epee
    device
    ${CMAKE_THREAD_LIBS_INIT}
    ${EXTRA_LIBRARIES}
    $ENV{LIB_FUZZING_ENGINE})
set_property(TARGET wallet-proof-uri_fuzz_tests
  PROPERTY
    FOLDER "tests")

monero_add_minimal_executable(wallet-scan_fuzz_tests wallet-scan.cpp fuzzer.cpp)
target_link_libraries(wallet-scan_fuzz_tests
  PRIVATE
    wallet
    cryptonote_core
    p2p
    epee
    device
    ${CMAKE_THREAD_LIBS_INIT}
    ${EXTRA_LIBRARIES}
    $ENV{LIB_FUZZING_ENGINE})
set_property(TARGET wallet-scan_fuzz_tests
  PROPERTY
    FOLDER "tests")

monero_add_minimal_executable(fcmp-pp-curve-trees_fuzz_tests fcmp-pp-curve-trees.cpp fuzzer.cpp)
target_link_libraries(fcmp-pp-curve-trees_fuzz_tests
  PRIVATE
    fcmp_pp
    common
    ${CMAKE_THREAD_LIBS_INIT}
    ${EXTRA_LIBRARIES}
    $ENV{LIB_FUZZING_ENGINE})
set_property(TARGET fcmp-pp-curve-trees_fuzz_tests
  PROPERTY
    FOLDER "tests")

monero_add_minimal_executable(wallet-refresh_fuzz_tests wallet-refresh.cpp fuzzer.cpp)
target_link_libraries(wallet-refresh_fuzz_tests
  PRIVATE
    wallet
    cryptonote_core
    p2p
    epee
    device
    ${CMAKE_THREAD_LIBS_INIT}
    ${EXTRA_LIBRARIES}
    $ENV{LIB_FUZZING_ENGINE})
set_property(TARGET wallet-refresh_fuzz_tests
  PROPERTY
    FOLDER "tests")

monero_add_minimal_executable(p2p-peerlist_fuzz_tests p2p-peerlist.cpp fuzzer.cpp)
target_link_libraries(p2p-peerlist_fuzz_tests
  PRIVATE
    p2p
    net
    cryptonote_core
    epee
    ${CMAKE_THREAD_LIBS_INIT}
    ${EXTRA_LIBRARIES}
    $ENV{LIB_FUZZING_ENGINE})
set_property(TARGET p2p-peerlist_fuzz_tests
  PROPERTY
    FOLDER "tests")

monero_add_minimal_executable(pending-tx-sanity_fuzz_tests pending-tx-sanity.cpp fuzzer.cpp)
target_link_libraries(pending-tx-sanity_fuzz_tests
  PRIVATE
    wallet
    multisig
    cryptonote_core
    p2p
    epee
    device
    ${Boost_THREAD_LIBRARY}
    ${Boost_REGEX_LIBRARY}
    ${Boost_PROGRAM_OPTIONS_LIBRARY}
    ${Boost_SYSTEM_LIBRARY}
    ${CMAKE_THREAD_LIBS_INIT}
    ${EXTRA_LIBRARIES}
    $ENV{LIB_FUZZING_ENGINE})
set_property(TARGET pending-tx-sanity_fuzz_tests
  PROPERTY
    FOLDER "tests")

monero_add_minimal_executable(p2p-commands_fuzz_tests p2p-commands.cpp fuzzer.cpp)
target_link_libraries(p2p-commands_fuzz_tests
  PRIVATE
    p2p
    cryptonote_protocol
    cryptonote_core
    epee
    ${CMAKE_THREAD_LIBS_INIT}
    ${EXTRA_LIBRARIES}
    $ENV{LIB_FUZZING_ENGINE})
set_property(TARGET p2p-commands_fuzz_tests
  PROPERTY
    FOLDER "tests")
endif()

monero_add_minimal_executable(block_fuzz_tests block.cpp fuzzer.cpp)
target_link_libraries(block_fuzz_tests
  PRIVATE
    cryptonote_core
    p2p
    epee
    device
    ${CMAKE_THREAD_LIBS_INIT}
    ${EXTRA_LIBRARIES}
    $ENV{LIB_FUZZING_ENGINE})
set_property(TARGET block_fuzz_tests
  PROPERTY
    FOLDER "tests")

monero_add_minimal_executable(transaction_fuzz_tests transaction.cpp fuzzer.cpp)
target_link_libraries(transaction_fuzz_tests
  PRIVATE
    cryptonote_core
    p2p
    epee
    device
    ${CMAKE_THREAD_LIBS_INIT}
    ${EXTRA_LIBRARIES}
    $ENV{LIB_FUZZING_ENGINE})
set_property(TARGET transaction_fuzz_tests
  PROPERTY
    FOLDER "tests")

monero_add_minimal_executable(signature_fuzz_tests signature.cpp fuzzer.cpp)
target_link_libraries(signature_fuzz_tests
  PRIVATE
    wallet
    cryptonote_core
    p2p
    epee
    device
    ${CMAKE_THREAD_LIBS_INIT}
    ${EXTRA_LIBRARIES}
    $ENV{LIB_FUZZING_ENGINE})
set_property(TARGET signature_fuzz_tests
  PROPERTY
    FOLDER "tests")

monero_add_minimal_executable(cold-outputs_fuzz_tests cold-outputs.cpp fuzzer.cpp)
target_link_libraries(cold-outputs_fuzz_tests
  PRIVATE
    wallet
    cryptonote_core
    p2p
    epee
    device
    ${CMAKE_THREAD_LIBS_INIT}
    ${EXTRA_LIBRARIES}
    $ENV{LIB_FUZZING_ENGINE})
set_property(TARGET cold-outputs_fuzz_tests
  PROPERTY
    FOLDER "tests")

monero_add_minimal_executable(cold-transaction_fuzz_tests cold-transaction.cpp fuzzer.cpp)
target_link_libraries(cold-transaction_fuzz_tests
  PRIVATE
    wallet
    cryptonote_core
    p2p
    epee
    device
    ${CMAKE_THREAD_LIBS_INIT}
    ${EXTRA_LIBRARIES}
    $ENV{LIB_FUZZING_ENGINE})
set_property(TARGET cold-transaction_fuzz_tests
  PROPERTY
    FOLDER "tests")

monero_add_minimal_executable(wallet-cache_fuzz_tests wallet-cache.cpp fuzzer.cpp)
target_link_libraries(wallet-cache_fuzz_tests
  PRIVATE
    wallet
    cryptonote_core
    p2p
    epee
    device
    ${CMAKE_THREAD_LIBS_INIT}
    ${EXTRA_LIBRARIES}
    $ENV{LIB_FUZZING_ENGINE})
set_property(TARGET wallet-cache_fuzz_tests
  PROPERTY
    FOLDER "tests")

monero_add_minimal_executable(load-from-binary_fuzz_tests load_from_binary.cpp fuzzer.cpp)
target_link_libraries(load-from-binary_fuzz_tests
  PRIVATE
    common
    epee
    ${Boost_PROGRAM_OPTIONS_LIBRARY}
    ${CMAKE_THREAD_LIBS_INIT}
    ${EXTRA_LIBRARIES}
    $ENV{LIB_FUZZING_ENGINE})
set_property(TARGET load-from-binary_fuzz_tests
  PROPERTY
    FOLDER "tests")

monero_add_minimal_executable(load-from-json_fuzz_tests load_from_json.cpp fuzzer.cpp)
target_link_libraries(load-from-json_fuzz_tests
  PRIVATE
    common
    epee
    ${Boost_PROGRAM_OPTIONS_LIBRARY}
    ${CMAKE_THREAD_LIBS_INIT}
    ${EXTRA_LIBRARIES}
    $ENV{LIB_FUZZING_ENGINE})
set_property(TARGET load-from-json_fuzz_tests
  PROPERTY
    FOLDER "tests")

monero_add_minimal_executable(base58_fuzz_tests base58.cpp fuzzer.cpp)
target_link_libraries(base58_fuzz_tests
  PRIVATE
    common
    epee
    ${Boost_PROGRAM_OPTIONS_LIBRARY}
    ${CMAKE_THREAD_LIBS_INIT}
    ${EXTRA_LIBRARIES}
    $ENV{LIB_FUZZING_ENGINE})
set_property(TARGET base58_fuzz_tests
  PROPERTY
    FOLDER "tests")

monero_add_minimal_executable(parse-url_fuzz_tests parse_url.cpp fuzzer.cpp)
target_link_libraries(parse-url_fuzz_tests
  PRIVATE
    epee
    ${Boost_REGEX_LIBRARY}
    ${Boost_PROGRAM_OPTIONS_LIBRARY}
    ${Boost_SYSTEM_LIBRARY}
    ${CMAKE_THREAD_LIBS_INIT}
    ${EXTRA_LIBRARIES}
    $ENV{LIB_FUZZING_ENGINE})
set_property(TARGET parse-url_fuzz_tests
  PROPERTY
    FOLDER "tests")

monero_add_minimal_executable(network-address_fuzz_tests network_address.cpp fuzzer.cpp)
target_link_libraries(network-address_fuzz_tests
  PRIVATE
    net
    epee
    ${Boost_PROGRAM_OPTIONS_LIBRARY}
    ${CMAKE_THREAD_LIBS_INIT}
    ${EXTRA_LIBRARIES}
    $ENV{LIB_FUZZING_ENGINE})
set_property(TARGET network-address_fuzz_tests
  PROPERTY
    FOLDER "tests")

monero_add_minimal_executable(http-client_fuzz_tests http-client.cpp fuzzer.cpp)
target_link_libraries(http-client_fuzz_tests
  PRIVATE
    epee
    ${Boost_THREAD_LIBRARY}
    ${Boost_REGEX_LIBRARY}
    ${Boost_PROGRAM_OPTIONS_LIBRARY}
    ${Boost_SYSTEM_LIBRARY}
    ${CMAKE_THREAD_LIBS_INIT}
    ${EXTRA_LIBRARIES}
    $ENV{LIB_FUZZING_ENGINE})
set_property(TARGET http-client_fuzz_tests
  PROPERTY
    FOLDER "tests")

monero_add_minimal_executable(levin_fuzz_tests levin.cpp fuzzer.cpp)
target_link_libraries(levin_fuzz_tests
  PRIVATE
    common
    epee
    ${Boost_THREAD_LIBRARY}
    ${Boost_REGEX_LIBRARY}
    ${Boost_PROGRAM_OPTIONS_LIBRARY}
    ${CMAKE_THREAD_LIBS_INIT}
    ${EXTRA_LIBRARIES}
    $ENV{LIB_FUZZING_ENGINE})
set_property(TARGET levin_fuzz_tests
  PROPERTY
    FOLDER "tests")

monero_add_minimal_executable(bulletproof_fuzz_tests bulletproof.cpp fuzzer.cpp)
target_link_libraries(bulletproof_fuzz_tests
  PRIVATE
    ringct
    serialization
    ${CMAKE_THREAD_LIBS_INIT}
    ${EXTRA_LIBRARIES}
    $ENV{LIB_FUZZING_ENGINE})
set_property(TARGET bulletproof_fuzz_tests
  PROPERTY
    FOLDER "tests")

monero_add_minimal_executable(bulletproof-plus_fuzz_tests bulletproof-plus.cpp fuzzer.cpp)
target_link_libraries(bulletproof-plus_fuzz_tests
  PRIVATE
    ringct
    serialization
    ${CMAKE_THREAD_LIBS_INIT}
    ${EXTRA_LIBRARIES}
    $ENV{LIB_FUZZING_ENGINE})
set_property(TARGET bulletproof-plus_fuzz_tests
  PROPERTY
    FOLDER "tests")

monero_add_minimal_executable(fcmp-pp-point_fuzz_tests fcmp-pp-point.cpp fuzzer.cpp)
target_link_libraries(fcmp-pp-point_fuzz_tests
  PRIVATE
    fcmp_pp
    ringct_basic
    ${CMAKE_THREAD_LIBS_INIT}
    ${EXTRA_LIBRARIES}
    $ENV{LIB_FUZZING_ENGINE})
set_property(TARGET fcmp-pp-point_fuzz_tests
  PROPERTY
    FOLDER "tests")

monero_add_minimal_executable(tx-extra_fuzz_tests tx-extra.cpp fuzzer.cpp)
target_link_libraries(tx-extra_fuzz_tests
  PRIVATE
    cryptonote_basic
    common
    epee
    ${Boost_THREAD_LIBRARY}
    ${Boost_REGEX_LIBRARY}
    ${Boost_PROGRAM_OPTIONS_LIBRARY}
    ${Boost_SYSTEM_LIBRARY}
    ${CMAKE_THREAD_LIBS_INIT}
    ${EXTRA_LIBRARIES}
    $ENV{LIB_FUZZING_ENGINE})
set_property(TARGET tx-extra_fuzz_tests
  PROPERTY
    FOLDER "tests")

monero_add_minimal_executable(utf8_fuzz_tests utf8.cpp fuzzer.cpp)
target_link_libraries(utf8_fuzz_tests
  PRIVATE
    mnemonics
    epee
    ${Boost_THREAD_LIBRARY}
    ${CMAKE_THREAD_LIBS_INIT}
    ${EXTRA_LIBRARIES}
    $ENV{LIB_FUZZING_ENGINE})

monero_add_minimal_executable(clsag_fuzz_tests clsag.cpp clsag_init.h fuzzer.cpp)
target_link_libraries(clsag_fuzz_tests
  PRIVATE
    cryptonote_core
    serialization
    ${CMAKE_THREAD_LIBS_INIT}
    ${EXTRA_LIBRARIES}
    $ENV{LIB_FUZZING_ENGINE})
set_property(TARGET clsag_fuzz_tests
  PROPERTY
    FOLDER "tests")

monero_add_minimal_executable(clsag_cout_fuzz_tests clsag_cout.cpp clsag_init.h fuzzer.cpp)
target_link_libraries(clsag_cout_fuzz_tests
  PRIVATE
    cryptonote_core
    serialization
    ${CMAKE_THREAD_LIBS_INIT}
    ${EXTRA_LIBRARIES}
    $ENV{LIB_FUZZING_ENGINE})
set_property(TARGET clsag_cout_fuzz_tests
  PROPERTY
    FOLDER "tests")

monero_add_minimal_executable(clsag_message_fuzz_tests clsag_message.cpp clsag_init.h fuzzer.cpp)
target_link_libraries(clsag_message_fuzz_tests
  PRIVATE
    cryptonote_core
    serialization
    ${CMAKE_THREAD_LIBS_INIT}
    ${EXTRA_LIBRARIES}
    $ENV{LIB_FUZZING_ENGINE})
set_property(TARGET clsag_message_fuzz_tests
  PROPERTY
    FOLDER "tests")

monero_add_minimal_executable(clsag_pubs_fuzz_tests clsag_pubs.cpp clsag_init.h fuzzer.cpp)
target_link_libraries(clsag_pubs_fuzz_tests
  PRIVATE
    cryptonote_core
    serialization
    ${CMAKE_THREAD_LIBS_INIT}
    ${EXTRA_LIBRARIES}
    $ENV{LIB_FUZZING_ENGINE})
set_property(TARGET clsag_pubs_fuzz_tests
  PROPERTY
    FOLDER "tests")

monero_add_minimal_executable(multisig-kex_fuzz_tests multisig_kex.cpp fuzzer.cpp)
target_link_libraries(multisig-kex_fuzz_tests
  PRIVATE
    multisig
    cryptonote_core
    epee
    ${Boost_PROGRAM_OPTIONS_LIBRARY}
    ${CMAKE_THREAD_LIBS_INIT}
    ${EXTRA_LIBRARIES}
    $ENV{LIB_FUZZING_ENGINE})
set_property(TARGET multisig-kex_fuzz_tests
  PROPERTY
    FOLDER "tests")

monero_add_minimal_executable(multisig-tx_fuzz_tests multisig_tx.cpp multisig_init.h fuzzer.cpp)
target_link_libraries(multisig-tx_fuzz_tests
  PRIVATE
    wallet
    multisig
    cryptonote_core
    p2p
    epee
    device
    ${CMAKE_THREAD_LIBS_INIT}
    ${EXTRA_LIBRARIES}
    $ENV{LIB_FUZZING_ENGINE})
set_property(TARGET multisig-tx_fuzz_tests
  PROPERTY
    FOLDER "tests")

monero_add_minimal_executable(multisig-info_fuzz_tests multisig_info.cpp multisig_init.h fuzzer.cpp)
target_link_libraries(multisig-info_fuzz_tests
  PRIVATE
    wallet
    multisig
    cryptonote_core
    p2p
    epee
    device
    ${CMAKE_THREAD_LIBS_INIT}
    ${EXTRA_LIBRARIES}
    $ENV{LIB_FUZZING_ENGINE})
set_property(TARGET multisig-info_fuzz_tests
  PROPERTY
    FOLDER "tests")



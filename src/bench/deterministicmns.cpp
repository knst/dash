// Copyright (c) 2026 The Dash Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <bench/bench.h>

#include <bls/bls.h>
#include <chain.h>
#include <evo/deterministicmns.h>
#include <evo/dmnstate.h>
#include <evo/netinfo.h>
#include <evo/providertx.h>
#include <evo/simplifiedmns.h>
#include <test/util/setup_common.h>
#include <tinyformat.h>
#include <util/chaintype.h>

#include <cassert>
#include <memory>

// The size of the mainnet masternode list
static constexpr int MN_COUNT{4000};
// A mainnet height with every deployment that affects payee selection active
static constexpr int HEIGHT{2400000};

static CDeterministicMNList BuildList()
{
    CDeterministicMNList list(uint256::ONE, HEIGHT, /*_totalRegisteredCount=*/0);
    for (int i = 0; i < MN_COUNT; ++i) {
        auto state = std::make_shared<CDeterministicMNState>();
        state->nVersion = ProTxVersion::BasicBLS;
        state->nRegisteredHeight = HEIGHT - 2 * MN_COUNT + i;
        state->nLastPaidHeight = HEIGHT - MN_COUNT + i;
        // one in a hundred masternodes carries a PoSe penalty
        state->nPoSePenalty = i % 100 == 0 ? 50 : 0;
        state->confirmedHash.SetHex(strprintf("%064x", i + 1));
        state->keyIDOwner.SetHex(strprintf("%040x", i + 1));
        state->keyIDVoting = state->keyIDOwner;
        CBLSSecretKey operator_key;
        operator_key.MakeNewKey();
        state->pubKeyOperator.Set(operator_key.GetPublicKey());
        state->netInfo = NetInfoInterface::MakeNetInfo(state->nVersion);
        const auto status{state->netInfo->AddEntry(NetInfoPurpose::CORE_P2P,
                                                   strprintf("%d.%d.%d.1:9999", 1 + i / 65536, (i / 256) % 256, i % 256))};
        assert(status == NetInfoStatus::Success);

        auto dmn = std::make_shared<CDeterministicMN>(/*_internalId=*/i, MnType::Regular);
        dmn->proTxHash.SetHex(strprintf("%064x", 0x10000 + i));
        dmn->collateralOutpoint = COutPoint(dmn->proTxHash, 0);
        dmn->pdmnState = state;
        list.AddMN(dmn);
    }
    return list;
}

static void DMNListGetMNPayee(benchmark::Bench& bench)
{
    const auto testing_setup = MakeNoLogFileContext<const BasicTestingSetup>(ChainType::MAIN);
    const CDeterministicMNList list{BuildList()};
    CBlockIndex index;
    index.nHeight = HEIGHT;

    bench.run([&] {
        const auto payee{list.GetMNPayee(&index)};
        ankerl::nanobench::doNotOptimizeAway(payee);
    });
}

// What every block does to the list: mark the payee as paid
static void DMNListUpdatePayee(benchmark::Bench& bench)
{
    const auto testing_setup = MakeNoLogFileContext<const BasicTestingSetup>(ChainType::MAIN);
    const CDeterministicMNList list{BuildList()};
    CBlockIndex index;
    index.nHeight = HEIGHT;
    const auto payee{list.GetMNPayee(&index)};
    assert(payee != nullptr);
    // connected blocks inherit the simplified list of their parent
    list.to_sml();

    bench.run([&] {
        CDeterministicMNList new_list{list};
        auto new_state = std::make_shared<CDeterministicMNState>(*payee->pdmnState);
        new_state->nLastPaidHeight = HEIGHT + 1;
        new_list.UpdateMN(payee->proTxHash, new_state);
    });
}

static void DMNListDecreaseScores(benchmark::Bench& bench)
{
    const auto testing_setup = MakeNoLogFileContext<const BasicTestingSetup>(ChainType::MAIN);
    const CDeterministicMNList list{BuildList()};
    list.to_sml();

    bench.run([&] {
        CDeterministicMNList new_list{list};
        new_list.DecreaseScores();
    });
}

BENCHMARK(DMNListGetMNPayee, benchmark::PriorityLevel::HIGH);
BENCHMARK(DMNListUpdatePayee, benchmark::PriorityLevel::HIGH);
BENCHMARK(DMNListDecreaseScores, benchmark::PriorityLevel::HIGH);

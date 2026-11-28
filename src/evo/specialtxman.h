// Copyright (c) 2018-2025 The Dash Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_EVO_SPECIALTXMAN_H
#define BITCOIN_EVO_SPECIALTXMAN_H

#include <bls/scheme.h>
#include <consensus/amount.h>
#include <evo/deterministicmns.h>
#include <gsl/pointers.h>
#include <kernel/cs_main.h> // IWYU pragma: export
#include <sync.h>
#include <threadsafety.h>

#include <memory>
#include <optional>

class BlockValidationState;
class CBlock;
class CBlockIndex;
class CCbTx;
class CChain;
class CCoinsViewCache;
class CCreditPoolManager;
class CDeterministicMNManager;
class CEvoDB;
class CProDisTx;
class CRangesSet;
class CTransaction;
class ChainstateManager;
class Chainstate;
class CMNHFManager;
class SpecialTxWorker;
class TxValidationState;
class uint256;
struct MNListUpdates;
template <typename T>
class CCheckQueue;
template <typename T>
class CCheckQueueControl;

namespace chainlock {
class Chainlocks;
}
namespace Consensus { struct Params; }
namespace kernel {
class Notifications;
} // namespace kernel
namespace llmq {
class CQuorumBlockProcessor;
class CQuorumManager;
class CQuorumSnapshotManager;
namespace utils {
struct BlsCheck;
} // namespace utils
} // namespace llmq
namespace node {
class BlockManager;
} // namespace node

/** Activation state of the deployments that special transaction validation depends on, evaluated by the
 *  caller for the block after pindexPrev (see GetSpecialTxRules() in validation.h) */
struct SpecialTxRules {
    bool v24{false};
    //! EvoNodes may register with shared collateral and have multiple owner payouts
    bool evo_shares{false};
    //! A masternode's primary addresses need not be IPv4
    bool ipv4_optional{false};
    //! Scheme for operator signatures in provider transactions. Commitment signatures are derived
    //! by the quorum block processor from BLSSchemeAfter.
    BLSScheme bls_scheme{BLSScheme::Basic};
};

class CSpecialTxProcessor
{
public:
    //! Credit-pool and EHF-signal state is carried by special transactions,
    //! so the processor owns their managers; other consumers reach them here.
    const std::unique_ptr<CCreditPoolManager> m_cpoolman;
    const std::unique_ptr<CMNHFManager> m_mnhfman;

private:
    CDeterministicMNManager& m_dmnman;
    llmq::CQuorumBlockProcessor& m_qblockman;
    llmq::CQuorumSnapshotManager& m_qsnapman;
    const ChainstateManager& m_chainman;
    const node::BlockManager& m_blockman;
    const Consensus::Params& m_consensus_params;
    kernel::Notifications& m_notifications;
    const chainlock::Chainlocks& m_chainlocks;
    const llmq::CQuorumManager& m_qman;
    //! Verifies the coinbase chainlock signature while the rest of the block is connected
    const std::unique_ptr<CCheckQueue<llmq::utils::BlsCheck>> m_cl_queue;
    //! Runs work for blocks that connect next, such as verifying their coinbase chainlocks
    const std::unique_ptr<SpecialTxWorker> m_worker;
    //! Computes the quorum members of rotation cycles that begin at a connected block
    const std::unique_ptr<SpecialTxWorker> m_members_worker;
    const CBlockIndex* m_connect_target GUARDED_BY(::cs_main){nullptr};
    //! The worker that frees the lists dropped from m_dmnman's cache, cleared when this processor goes away
    struct ListDestroyer {
        Mutex mutex;
        SpecialTxWorker* worker GUARDED_BY(mutex);
        explicit ListDestroyer(SpecialTxWorker* w) : worker{w} {}
    };
    const std::shared_ptr<ListDestroyer> m_list_destroyer;

public:
    explicit CSpecialTxProcessor(CEvoDB& evodb, CDeterministicMNManager& dmnman,
                                 llmq::CQuorumBlockProcessor& qblockman, llmq::CQuorumSnapshotManager& qsnapman,
                                 const ChainstateManager& chainman, const node::BlockManager& blockman,
                                 const Consensus::Params& consensus_params, kernel::Notifications& notifications,
                                 const chainlock::Chainlocks& chainlocks, const llmq::CQuorumManager& qman,
                                 const evo::StateOrigin& origin = evo::GenesisOrigin());
    ~CSpecialTxProcessor();

    bool CheckSpecialTx(const CTransaction& tx, const CBlockIndex* pindexPrev, SpecialTxRules rules,
                        const CCoinsViewCache& view, bool check_sigs, TxValidationState& state)
        EXCLUSIVE_LOCKS_REQUIRED(::cs_main);
    /** cl_control receives the queued coinbase chainlock check: the block is valid only if its Wait() succeeds. */
    bool ProcessSpecialTxsInBlock(Chainstate& chainstate, const CChain& chain, const CBlock& block,
                                  const CBlockIndex* pindex, SpecialTxRules rules, const CCoinsViewCache& view,
                                  CAmount blockSubsidy, bool fJustCheck, bool fCheckCbTxMerkleRoots,
                                  BlockValidationState& state, MNListUpdates& updatesRet,
                                  std::optional<CCheckQueueControl<llmq::utils::BlsCheck>>& cl_control)
        EXCLUSIVE_LOCKS_REQUIRED(::cs_main);
    bool UndoSpecialTxsInBlock(const Chainstate& chainstate, const CBlock& block, const CBlockIndex* pindex, MNListUpdates& updatesRet)
        EXCLUSIVE_LOCKS_REQUIRED(::cs_main);
    void RemoveMineableCommitmentsForBlock(const CBlock& block, gsl::not_null<const CBlockIndex*> pindex)
        EXCLUSIVE_LOCKS_REQUIRED(::cs_main);


    // the returned list will not contain the correct block hash (we can't know it yet as the coinbase TX is not updated yet)
    bool BuildNewListFromBlock(const CBlock& block, gsl::not_null<const CBlockIndex*> pindexPrev, bool is_v24_active,
                               const CCoinsViewCache& view, bool debugLogs, BlockValidationState& state,
                               CDeterministicMNList& mnListRet) EXCLUSIVE_LOCKS_REQUIRED(cs_main);

    // Variant that takes an explicit starting list instead of loading from GetListForBlock
    // Used for rebuilding diffs from trusted snapshots
    // payeeRet, when given, receives the masternode the block pays as selected from prevList
    bool RebuildListFromBlock(const CBlock& block, gsl::not_null<const CBlockIndex*> pindexPrev, bool is_v24_active,
                              const CDeterministicMNList& prevList, const CCoinsViewCache& view, bool debugLogs,
                              BlockValidationState& state, CDeterministicMNList& mnListRet,
                              CDeterministicMNCPtr* payeeRet = nullptr);

    /** Return a canonical hash of the deterministic MN list derived at a block. */
    uint256 GetDeterministicMNListHash(gsl::not_null<const CBlockIndex*> pindex) const;

    /** Passthrough to CDeterministicMNManager::UpdatedBlockTip */
    void UpdatedMNListTip(gsl::not_null<const CBlockIndex*> pindex);

    /** Passthrough to CMNHFManager::RebuildSignals */
    void RebuildMNHFSignals(const CBlockIndex* pindex) EXCLUSIVE_LOCKS_REQUIRED(::cs_main);

    void ResetPlatformBans(const CBlock& block, const CBlockIndex& index) EXCLUSIVE_LOCKS_REQUIRED(::cs_main);
    void DiscardDeterministicMNBlock(const uint256& block_hash);
    /** Stops the background work; call before shutdown holds cs_main, which that work may wait for. */
    void StopWorkers();
    /** Starts reading pindex in the background for TakePrefetchedBlock(), and while the coinbase chainlocks of connected
     *  blocks are checked, verifying the chainlock its coinbase carries for its parent, so that connecting pindex finds
     *  it verified. */
    /** The block that the chainstate is connecting towards, if known, so that work for the blocks before it can start early. */
    void SetConnectTarget(const CBlockIndex* pindex) EXCLUSIVE_LOCKS_REQUIRED(::cs_main);
    /** Starts computing, in the background, the members of the unrotated quorums whose work block is pindex, from its
     *  list mn_list, so that the check of their commitments finds them. */
    void PrecomputeUnrotatedQuorumMembers(gsl::not_null<const CBlockIndex*> pindex, const CDeterministicMNList& mn_list)
        EXCLUSIVE_LOCKS_REQUIRED(::cs_main);
    void PrefetchBlock(const CChain& chain, gsl::not_null<const CBlockIndex*> pindex) EXCLUSIVE_LOCKS_REQUIRED(::cs_main);
    /** The block read by PrefetchBlock(), or nullptr if it is not read yet. */
    std::shared_ptr<const CBlock> TakePrefetchedBlock(const uint256& block_hash);

private:
    friend class CMNListBuilder;

    // The three phases of RebuildListFromBlock(): per-block updates, one provider transaction, and
    // collateral spends plus payee bookkeeping once every transaction has been applied.
    CDeterministicMNList BeginListForBlock(gsl::not_null<const CBlockIndex*> pindexPrev,
                                           const CDeterministicMNList& prevList) const;
    bool ApplyTxToList(const CTransaction& tx, gsl::not_null<const CBlockIndex*> pindexPrev, bool is_v24_active,
                       const CCoinsViewCache& view, bool debugLogs, CDeterministicMNList& newList,
                       BlockValidationState& state) const;
    bool FinishListForBlock(const CBlock& block, gsl::not_null<const CBlockIndex*> pindexPrev,
                            const CDeterministicMNList& prevList, const CDeterministicMNCPtr& payee, bool debugLogs,
                            CDeterministicMNList newList, BlockValidationState& state,
                            CDeterministicMNList& mnListRet) const;

    bool CheckSpecialTxInner(const CChain* chain, const CTransaction& tx, const CBlockIndex* pindexPrev,
                             SpecialTxRules rules, const CCoinsViewCache& view, const std::optional<CRangesSet>& indexes,
                             bool check_sigs, TxValidationState& state) EXCLUSIVE_LOCKS_REQUIRED(::cs_main);
    bool CheckCreditPoolDiffForBlock(const CBlock& block, const CBlockIndex* pindex, const CCbTx& cbTx,
                                     CAmount blockSubsidy, BlockValidationState& state) EXCLUSIVE_LOCKS_REQUIRED(::cs_main);
};

/**
 * Builds the masternode list for a block one transaction at a time, with the same result as
 * CSpecialTxProcessor::RebuildListFromBlock() over the same transactions. Block assembly uses it to
 * try a package on a copy and keep the copy only if every transaction in it applies, so conflicting
 * transactions are left out instead of failing the whole template. Copying is cheap: the list is
 * backed by persistent maps.
 */
class CMNListBuilder
{
public:
    CMNListBuilder(const CSpecialTxProcessor& processor, const CDeterministicMNList& prevList,
                   gsl::not_null<const CBlockIndex*> pindexPrev, bool is_v24_active, const CCoinsViewCache& view,
                   bool debugLogs);
    //! Starts from the list at pindexPrev, as BuildNewListFromBlock() does.
    CMNListBuilder(const CSpecialTxProcessor& processor, gsl::not_null<const CBlockIndex*> pindexPrev,
                   bool is_v24_active, const CCoinsViewCache& view, bool debugLogs) EXCLUSIVE_LOCKS_REQUIRED(::cs_main);

    //! Same result, and same exceptions, as RebuildListFromBlock() processing this transaction next.
    [[nodiscard]] bool ApplyTx(const CTransaction& tx, BlockValidationState& state);
    //! Collateral spends and payee bookkeeping for the whole block. Does not modify the builder.
    [[nodiscard]] bool Finish(const CBlock& block, BlockValidationState& state, CDeterministicMNList& mnListRet) const;

private:
    const CSpecialTxProcessor* m_processor;
    CDeterministicMNList m_prev_list;
    gsl::not_null<const CBlockIndex*> m_pindex_prev;
    bool m_is_v24_active;
    const CCoinsViewCache* m_view;
    bool m_debug_logs;
    CDeterministicMNCPtr m_payee;
    CDeterministicMNList m_list;
};

/**
 * This helper does some trivial validations that doesn't depends on collateral and
 * masternode list. Use CheckPro*Tx for the full validation of transaction,
 * including bls signatures, list of masternodes and collateral
 */
template <typename ProTx>
std::optional<ProTx> GetValidatedPayload(const CTransaction& tx, gsl::not_null<const CBlockIndex*> pindexPrev,
                                         const Consensus::Params& consensus_params, bool is_v24_active,
                                         TxValidationState& state);

/** Validates the bestCLSignature / bestCLHeightDiff fields embedded in a CbTx payload. With cl_control, a signature
 *  that needs verifying is added to it instead of being verified here. */
bool CheckCbTxBestChainlock(const CCbTx& cbTx, const CBlockIndex* pindex, const Consensus::Params& consensus_params,
                            const node::BlockManager& blockman, const CChain& chain, const llmq::CQuorumManager& qman,
                            const chainlock::Chainlocks& chainlocks, BlockValidationState& state,
                            CCheckQueueControl<llmq::utils::BlsCheck>* cl_control = nullptr);

bool CheckProRegTx(const CTransaction& tx, gsl::not_null<const CBlockIndex*> pindexPrev, CDeterministicMNManager& dmnman,
                   const CCoinsViewCache& view, const Consensus::Params& consensus_params, SpecialTxRules rules,
                   TxValidationState& state, bool check_sigs);
bool CheckProUpServTx(const CTransaction& tx, gsl::not_null<const CBlockIndex*> pindexPrev,
                      CDeterministicMNManager& dmnman, const Consensus::Params& consensus_params, SpecialTxRules rules,
                      TxValidationState& state, bool check_sigs);
bool CheckProUpRegTx(const CTransaction& tx, gsl::not_null<const CBlockIndex*> pindexPrev, CDeterministicMNManager& dmnman,
                     const CCoinsViewCache& view, const Consensus::Params& consensus_params, SpecialTxRules rules,
                     TxValidationState& state, bool check_sigs);
bool CheckProUpRevTx(const CTransaction& tx, gsl::not_null<const CBlockIndex*> pindexPrev,
                     CDeterministicMNManager& dmnman, const Consensus::Params& consensus_params, SpecialTxRules rules,
                     TxValidationState& state, bool check_sigs);
bool CheckProDisTx(const CTransaction& tx, gsl::not_null<const CBlockIndex*> pindexPrev, CDeterministicMNManager& dmnman,
                   const Consensus::Params& consensus_params, bool is_v24_active, TxValidationState& state,
                   bool check_sigs);
bool CheckProUpShareTx(const CTransaction& tx, gsl::not_null<const CBlockIndex*> pindexPrev,
                       CDeterministicMNManager& dmnman, const Consensus::Params& consensus_params, bool is_v24_active,
                       TxValidationState& state, bool check_sigs);
bool CheckProUpSharedRegTx(const CTransaction& tx, gsl::not_null<const CBlockIndex*> pindexPrev,
                           CDeterministicMNManager& dmnman, const Consensus::Params& consensus_params,
                           bool is_v24_active, TxValidationState& state, bool check_sigs);
/** Full ProDisTx validation against a given masternode list and spend height. The masternode must
 *  already be in the list at the previous block: registering and dissolving a shared masternode in
 *  the same block is deliberately invalid, which lets block validation reuse the mempool path. */
bool CheckProDisTxForList(const CTransaction& tx, const CProDisTx& ptx, const CDeterministicMNList& mnList,
                          int nSpendHeight, TxValidationState& state, bool check_sigs);

/** Consensus rule (v24): an input whose prevout pays the shared-collateral template script may
 *  only be spent by a ProDisTx. Applies to every transaction; callers gate on v24 activation. */
bool CheckSharedCollateralSpends(const CTransaction& tx, const CCoinsViewCache& view, TxValidationState& state);
/** Consensus rule (v24): an output paying the shared-collateral template script is only valid as
 *  the collateral output of a shared registration. Applies to every transaction, including the
 *  coinbase; callers gate on v24 activation. */
bool CheckSharedCollateralTemplateOutputs(const CTransaction& tx, TxValidationState& state);


/**
 * Asset lock transactions with more than 100 inputs (and so over ~20 kB) can not
 * be processed by Platform, so Dash Core nodes should not relay them: they are
 * marked non-standard, which keeps the network from propagating them over p2p.
 *
 * Asset lock v2 is enabled by the v24 fork, but Platform can not process it yet.
 * It is kept non-standard so it can be enabled later without another hard fork.
 *
 * These are relay/mempool checks only: a rejected transaction stays valid inside
 * a block.
 *
 * Returns false (with `reason` set) for a non-standard asset lock, and
 * true for any transaction that is not an asset lock or not special-tx.
 */
bool IsStandardSpecialTx(const CTransaction& tx, std::string& reason);
#endif // BITCOIN_EVO_SPECIALTXMAN_H

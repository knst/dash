# Taproot on Dash Core: working notes for `bp-taproot`

Agent notes. This file does not belong on the final branch; drop the commit
before opening the PR.

## Goal and scope

A working mockup of BIP 340/341/342 on Dash without any SegWit structure:
taproot addresses, `tr()` / `rawtr()` / `multi_a()` descriptors, raw-key and
wallet signing (key path and script path), PSBT taproot fields, Qt address
type dropdown. No witness serialization, no "fake scripts", no DIP0143/BIP143.

Upstream PR candidates are listed in `bp-taproot.txt` (repo root). Backports
are done only with `git cherry-pick -m1 <merge>`; the upstream merge objects
are reachable via the `bitcoin` remote, and `~/bitcoin` is a checkout for
reference.

## Design decisions (confirmed by the user)

- **Spend encoding.** The BIP 341 "witness stack" is the sequence of pushes in
  the input `scriptSig`. `VerifyScript` dispatches on
  `CScript::IsPayToTaproot()` (`OP_1 <32 bytes>`) before any legacy
  evaluation: `ParseTaprootStack` -> `VerifyTaprootProgram` ->
  `ExecuteTapscript`. Push-only, no 520-byte element cap, no MINIMALDATA on
  the stack items. A node without `SCRIPT_VERIFY_TAPROOT` evaluates the
  output as a plain script and rejects pushes over 520 bytes, so activation
  is a hard fork for it. Activation gate is `DEPLOYMENT_TAPROOT` (bit 15,
  EHF, own deployment since 2026-11-10 because v24 had already shipped).
- **Sighash.** `SignatureHashSchnorr` writes `int32(nVersion | nType << 16)`,
  `nLockTime`, and for `nVersion >= SPECIAL_VERSION && nType !=
  TRANSACTION_NORMAL` the serialized `vExtraPayload`, exactly like the legacy
  `SignatureHash`. Python `TaprootSignatureMsg` mirrors it (length assert
  includes `payload_size`). Vectors pinned in
  `script_tests/bip341_dash_special_tx_sighash`.
- **OP_SUCCESSx.** BIP 342 set minus the DIP0020 opcodes (`OP_CAT`,
  `OP_SPLIT`, `OP_NUM2BIN`, `OP_BIN2NUM`, `OP_AND`, `OP_OR`, `OP_XOR`,
  `OP_DIV`, `OP_MOD`, `OP_CHECKDATASIG(VERIFY)`) and minus `OP_CHECKSIGADD`,
  which is `0xbc` in Dash (0xba/0xbb are CHECKDATASIG). `MAX_OPCODE` stays
  `OP_CHECKDATASIGVERIFY`, like upstream keeps it at `OP_NOP10`: asm parsing
  of `OP_CHECKSIGADD` is an error (`script_parse_tests` checks this), and
  `decodescript` names the opcode explicitly in its wrap check.
- **Limits.** `MAX_SCRIPT_SIZE` (10 kB consensus), `MAX_STANDARD_SCRIPTSIG_SIZE`
  (1650 B policy) and the DIP0001 100 kB tx size all apply to taproot spends.
  User: these would be lifted for BIP143, not for taproot. Consequences:
  `feature_taproot` big multisig is 800-of-800 (`BIG_MULTISIG_N`), the
  wallet `multi_a` case uses `MAX_STANDARD_MULTI_A_KEYS = 40`.
- **Policy.** `IsTaprootStandard` (no annex; tapscript stack items <= 80 B)
  wired in `MemPoolAccept::PreChecks` after `AreInputsStandard(..., taproot_active)`
  with reason `bad-taproot-nonstandard`. DISCOURAGE_* flags are in
  `STANDARD_SCRIPT_VERIFY_FLAGS`.
- **Addresses.** bech32m with a dedicated L1 HRP in `CChainParams::bech32_hrp`
  / `Bech32HRP()`: `dc` mainnet, `tdc` testnet, devnet and regtest (two HRPs,
  same as Platform's `dash`/`tdash`). Decoding branch sits before the Platform
  branch in `key_io.cpp`. Python: `output_key_to_p2tr(key, main=False)`.
- **Destination type.** `TaprootDestination : XOnlyPubKey` (renamed from
  upstream `WitnessV1Taproot`, own refactor commit). `getaddressinfo` /
  `validateaddress` report `isscript: true` and `output_key`.
- **Output type.** `OutputType::TAPROOT` ("taproot"). Wallet keeps one active
  `ScriptPubKeyMan` per `OutputType` (`std::map<OutputType, ScriptPubKeyMan*>`
  for external and internal). On disk LEGACY keeps the bare
  `activeexternalspk` / `activeinternalspk` record; other types append a
  type byte (`std::make_pair(key, type)`); the loader reads the trailing byte
  if present. `getnewaddress` / `getrawchangeaddress` take `address_type`
  ("legacy" default via `CWallet::m_default_address_type`, or "taproot").
  Change type: legacy if the wallet can produce it, else the first type with
  an internal manager (`TransactionChangeType` in `wallet/spend.cpp`).
- **Signing.** Dummy Schnorr signature is 65 bytes (wallet signs
  `SIGHASH_ALL`; no `SIGHASH_DEFAULT` RPC default switch). `tr()` import is
  gated on `isTaprootActive()`.
- **Qt.** Receive tab dropdown "Legacy" / "Taproot", the latter only when the
  descriptor wallet has an active TAPROOT external manager
  (`interfaces::Wallet::taprootEnabled()`).

## Known gaps (document in the PR, not bugs to fix now)

- Fee estimation for script-path spends assumes the key path whenever the
  internal key is known to the signing provider, even without its private
  key (e.g. a watch-only `tr(XPUB, multi_a(...))`); tests use higher fee
  rates there. Outputs with the NUMS internal key H are sized correctly
  since the dummy signer refuses a key path for H and unknown keys.
- Address index does not index P2TR. `CAddressIndexKey` and friends store a
  `uint160`; a 32-byte output key needs a new key layout (or a uint256
  field) and therefore a reindex for `-addressindex` users. Decision pending.
- `MAX_STANDARD_SCRIPTSIG_SIZE` bounds tapscript spends; raising it for
  taproot inputs is a follow-up.
- Miniscript in tapscript: Dash has no miniscript descriptors at all
  (bitcoin#24148 was reverted because it was wsh-only, #24149 is partial).
  Bringing it needs #24148 adapted to tr()-only, the rest of #24149, then
  #27255 (MiniTapscript, ~1.4k lines; prerequisites #28244, #26567, #27997,
  #28067, #28587 are already in Dash). Decision pending.
- Not taken: upstream `gen_test_vectors`, `SIGHASH_DEFAULT` RPC defaults
  (#22514), MiniWallet P2TR (#23371).

## Done after the first review round (2026-10-20)

- bitcoin#22364: descriptor wallets created where taproot is active derive
  `tr(xpub/86h/coin'h/0h/{0,1}/*)` next to `pkh()` (BIP86 purpose,
  `BIP32_PURPOSE_TAPROOT` in `hdchain.h`); no tr() for CoinJoin. Gated on
  `chain().isTaprootActive()` like the import path, so wallets created earlier
  need `importdescriptors`.
- `-addresstype` (legacy|taproot) and `-changetype`; `DEFAULT_ADDRESS_TYPE`
  in `wallet.h`.
- bitcoin#23578: external signers may return tr() descriptors; activated
  when taproot is active (`IsDefaultPurposeDescriptor` accepts 44' and 86').
- bitcoin#23789: change type follows the payment outputs
  (`TransactionChangeType` in `wallet/spend.cpp`, static). Dash difference:
  the "legacy default means legacy change" shortcut only applies when the
  wallet has a legacy internal manager, so tr()-only wallets keep working.
- bitcoin#30048: `XOnlyPubKey::NUMS_H`; Dash commit on top fixes the dummy
  signer for fee estimation.
- `wallet_taproot.py` covers all of the above; `wallet_signer.py` activates
  taproot through `-vbparams` on both nodes.

## Test activation without masternodes

Active node: `-vbparams=taproot:0:999999999999:0:10:8:6:5:0` (trailing `0` means
`useEHF=false`), then mine through the window. Inactive node:
`-vbparams=taproot:1:1`; it cannot follow an active chain (hard fork), so
`feature_taproot` lets it mine its own coins. All wallet tests run as
`--descriptors` (no BDB on this machine).

## Branch state (2026-11-10, after the rebase onto develop)

Rebased onto `origin/develop` at 6271b740e9 (dash#8067). 62 commits plus two
temporary ones on top (dash#8080, the `test_dash-qt` fix for
`SharedMnWizardTests::signedSessionReservation`; drop them together with the
notes commit once #8080 is merged). No `fixup!` commits remain: every fixup
was squashed into its target, the early "disable ALL spenders"/revert pair
was dropped, and the two notes commits became one.

How the rebase was done (two passes, so each could be verified):

1. Squash on the old base, then `git diff` against the old head: empty.
2. Rebase onto develop. Conflicts, all in tests: `address.py` imports,
   `descriptor_tests.cpp` flag constants (develop added `MIXED_PUBKEYS = 32`
   from bitcoin#23171; `XONLY_KEYS = 64` and `MISSING_PRIVKEYS = 128` kept as
   upstream), `wallet_signer.py` extra_args, `crypto/secp256k1.py` (develop's
   `lru_cache` plus the new `test_H`), `rpc_decodescript.json` HRP.
   One code adaptation: `CKey::SignSchnorr` passes `UCharCast(begin())`
   because develop moved `CKey` to `std::byte` storage (bitcoin#29133);
   squashed into the bitcoin#21365 commit. Second: the generated
   `*.json.h` test headers are `std::string` now (bitcoin#28168), so the two
   `bip341_wallet_vectors` readers use upstream's `Assert(tests.read(...))`
   form (`read_json()` does not fit, the vectors are an object, not an
   array); squashed into the bitcoin#23394 commit. Stale generated headers in a build tree must be
   deleted by hand (`find src -name '*.json.h' -delete`), the make rule does
   not depend on the Makefile.

Backup refs in this checkout: `bp-taproot-pre-rebase` (old 91-commit head),
`bp-taproot-squashed` (pass 1 on the old base), `bp-taproot-on-4c5c0153`
(first rebase target before develop moved).

Verification on the old develop tip (4c5c015350): build with zero warnings,
lint, `test_dash` 172 suites, and 29 functional tests (feature_taproot,
wallet_taproot, wallet_signer, rpc_psbt, rpc_decodescript, feature_block,
the descriptor-wallet set). `test_dash-qt` crashed in
`SharedMnWizardTests::signedSessionReservation` with heap corruption; that is
develop's issue dash#8075 (stale message-box timers from `AddressBookTests`
under the GLib event dispatcher), fixed by dash#8080, which is why its two
commits ride on top for now. Results on the current tip: see the end of the
file.

This checkout had been configured for a TSAN benchmark build (the CI
`linux64_tsan` line) when the rebase started. It is back on the regular
debug configuration; the TSAN line is in the agent's scratchpad.

## Workflow rules from the user (keep following)

- Backports only via `git cherry-pick -m1`; Dash adaptations as own non-fixup
  commits when non-trivial, otherwise `fixup!` of the backport. No uber
  commits. Never squash while something is still failing.
- No big rebases unless a full recompile is coming anyway.
- Resources: at most 16 compile jobs and `-j15` for functional tests, and
  less when others are building (16 GB RAM; check `uptime`, `free -g` and
  `df -h /home` first). `make -j12` is the safe default when idle.
- Few parallel agents; do the work directly.
- Always full `make -jN`, never individual targets.

## Disk-full lessons (this VM)

`/home` (btrfs, 120 GB) fills up: `~/bc` is a mainnet datadir (~55 GB), there
are four checkouts with debug builds, ccache caps at 5 GB. One debug build
holds ~4.2 GB of linked binaries (test_dash ~1 GB, dash-qt, test_dash-qt,
fuzz, bench_dash, dashd) plus ~0.7 GB archives that `ar` rewrites through a
temporary copy. A full relink needs ~4 GB free plus headroom; 3.6 GB is not
enough.

When a build dies with "No space left on device" in `ar`, the archive it was
writing is truncated even if its size looks normal, and make then treats it
as up to date: the next build fails with `ld: error: lib*.a: file too short`
or undefined references. Delete the archives named in the failing run
(`libbitcoin_node.a`, `libbitcoin_zmq.a`, `libtest_util.a`,
`libbitcoin_wallet_tool.a` happened) and rerun make. Only this checkout's
own stale binaries are mine to delete; never touch `~/bc`, ccache or the
other checkouts without asking.

`make check` regenerates `clientversion.o` whenever HEAD changes and relinks
every binary; do not start functional tests while it runs or they find no
`dashd`.

## Useful commands

```bash
./src/test/test_dash --run_test=script_tests,script_standard_tests,descriptor_tests,key_io_tests,key_tests,transaction_tests,psbt_wallet_tests,wallet_tests,walletload_tests
test/functional/test_runner.py -j4 "feature_taproot.py --descriptors" "wallet_taproot.py --descriptors" "rpc_psbt.py --descriptors" rpc_decodescript.py
test/lint/all-lint.py
```

## DIP-0143 (dashpay/dips#149) versus the taproot sighash

They are different algorithms for different signature types. DIP-0143 is
the Dash analogue of BIP143: a digest for ECDSA signatures in legacy
scripts (P2PKH/P2SH), signalled by a `SIGHASH_DIP0143` flag bit, gated by
`SCRIPT_ENABLE_DIP0143` under an EHF hard fork. The taproot digest on this
branch is BIP341's (Schnorr, key path and tapscript) with the Dash version
word and `vExtraPayload` added, exactly the two Dash additions DIP-0143
makes. Both share the per-transaction midstate hashes that
`PrecomputedTransactionData` already computes (prevouts, sequences,
outputs; BIP341 additionally amounts and scriptPubKeys), so a DIP-0143
implementation would reuse that cache and add a `SigVersion` for the legacy
ECDSA path: the taproot work does not replace it and does not need it.

## Verification on develop 6271b740e9 (2026-11-10)

Regular debug build with zero warnings; lint clean (minus the uninstalled
tools); `make check` green including `test_dash-qt` (with dash#8080 on top)
and all 172 `test_dash` suites; the functional set of 29 tests (feature_taproot,
wallet_taproot, wallet_signer, rpc_psbt, rpc_decodescript, feature_block,
feature_csv_activation, mempool_accept, rpc_createmultisig, rpc_misc,
rpc_rawtransaction, rpc_signrawtransactionwithkey, interface_bitcoin_cli,
tool_wallet and the wallet_* descriptor suite) all passed.

## Own deployment (2026-11-10)

v24 is released, so taproot moved from `DEPLOYMENT_V24` to its own
`DEPLOYMENT_TAPROOT` (bit 15, `"taproot"` in `getblockchaininfo`, EHF like
v24/evo_shares, same window and thresholds). Mainnet start 2027-05-10 and
testnet/devnet start 2027-03-01 are placeholders for release time; regtest
starts at 0. Masternodes sign its MNHF signal like v24's (no `evo_shares`-style
skip in `ehf_signals.cpp`). Gating sites: `GetBlockScriptFlags` and the
mempool `AreInputsStandard` call in `validation.cpp`, and
`Chain::isTaprootActive()` for the wallet (default `tr()` descriptors,
`importdescriptors`, external signers). Tests use `-vbparams=taproot:...`.

## Squash on the PR 8089 head (2026-11-10)

`bp-taproot` was rebuilt from PR 8089's head (6e1e7a33fe, develop 98a7efa521) with
`GIT_SEQUENCE_EDITOR` and a todo: the 12 bitcoin#19953 commits are fixups into the
empty `Merge #19953` marker, `Merge #17141` moved in front of it (upstream merged it
a year earlier), and the two `DEPLOYMENT_TAPROOT` commits were dissolved into the
commits whose conflict resolution had used `DEPLOYMENT_V24`: the deployment itself
into #19953 (upstream's "Activate Taproot/Tapscript on regtest" adds
`DEPLOYMENT_TAPROOT` upstream too), the validation.cpp gating into #19953 and
#20165, `Chain::isTaprootActive()` into #22156, and the test/wallet renames into
#22364, #23578, #22558, #26418 and the feature_taproot adaptation commit. A replay
script (`dashify.py` in the session scratchpad) redid the renames at each stop;
conflicts in feature_taproot.py / wallet_taproot.py were taken from the original
commit's tree and renamed again. Result: 53 commits, tree identical to 6e1e7a33fe
(`git diff` empty). Backup: `bp-taproot-before-squash2` (old local head 93bd93cab8).
Still inside: dash#8080's two commits and the notes commits; drop both before a PR.

## Staging plan (2026-11-10): several PRs instead of one

Sizes are from `git diff --shortstat` over the current commit ranges.

1. **Keys and script engine behind an unset flag** (~2.6k lines, upstream 1:1).
   #17141, #19953 as one commit, follow-ups #20161 #20169 #20180 #20207 #20245
   #21081 #21246 #24217 #26934 #24799 #26383 and the three Dash consensus commits
   (scriptSig stack, sighash payload, OP_SUCCESSx set). `SCRIPT_VERIFY_TAPROOT` is
   defined but `GetBlockScriptFlags` never sets it, `DEPLOYMENT_TAPROOT` is not
   defined yet; unit tests (script_tests, script_assets, bip341 vectors, key_tests)
   run with the flag explicitly. Non-breaking: no consensus or policy change.
   Open point: `Solver` starts recognising `OP_1 <32 bytes>` as `TxoutType::TAPROOT`,
   which makes *creating* such outputs standard (Bitcoin precedent: future witness
   versions were standard outputs long before taproot). For Dash those outputs are
   anyone-can-spend until activation; either accept the precedent or keep
   `TxoutType::TAPROOT` outputs non-standard in `IsStandard()` until active.
2. **Deployment, defined but never starting** (~0.5k lines). `DEPLOYMENT_TAPROOT`
   with `nStartTime = NEVER_ACTIVE` on mainnet and testnet, started on devnet and
   regtest; `GetBlockScriptFlags`, `AreInputsStandard`, `IsTaprootStandard`, #20165,
   `Chain::isTaprootActive()`, feature_taproot.py, versionbits test. Consensus code
   that cannot trigger on mainnet; the release note says "defined, not scheduled".
3. **Addresses, descriptors, PSBT, raw signing** (~3.5k lines, upstream 1:1).
   bech32m `dc`/`tdc`, #22051 #22156 #21365 #22275 #22512 #22166 #23540 #23486
   #24343 #24043 #22558 #23480 #26418 #23394, plus #25827 #25513 #36025 from the
   survey. All gated by `isTaprootActive()` where upstream gates on taproot, so
   nothing is reachable on mainnet before activation. Needs 1 and 2.
4. **Wallet and GUI** (~0.5k lines). `OutputType::TAPROOT`, one SPKM per output
   type, #22364 default `tr()`, `-addresstype`/`-changetype`, gui#459, #23578,
   #23789, #30048 + NUMS_H sizing, #29130 (`createwalletdescriptor` so wallets made
   before activation can add `tr()` without `importdescriptors`). Gated. Needs 3.
5. **Activation PR**: start times for mainnet/testnet, release notes, and the
   consensus minimal-push rule in `ParseTaprootStack` (must land before any
   activation, can be in 2 as well). This is the only PR with breaking changes.
6. Follow-ups, independent: address index for P2TR; #26567 + gui#766 (descriptor
   based input size estimation, closes the watch-only script-path fee gap);
   miniscript in tapscript (#24148 #24149 #27255 and ~25 follow-ups); #32473
   (per-input sighash midstate cache for legacy inputs, unrelated to taproot but
   the only upstream relief for the quadratic legacy sighash short of DIP-0143).

Alternative with fewer PRs: merge 1+2 (engine and never-starting deployment) and
3+4 (everything user-facing, gated). Two PRs of ~3k and ~4k lines before the
activation PR.

## PR 8089 review findings (2026-11-11)

Verified against the code and fixed on the branch (fixups to the named commits
unless stated):

- Tapscript did not charge DIP0020 `OP_CHECKDATASIG(VERIFY)` against the BIP342
  validation weight budget (into "script: restrict tapscript OP_SUCCESSx").
  `dash/datasig_budget` in feature_taproot.py fails one byte short of the budget.
- `ParseTaprootStack` accepted non-minimal pushes, so a miner could re-encode a
  push and change the txid. Now consensus `SCRIPT_ERR_MINIMALDATA` (into
  "consensus: validate BIP341 taproot spends"); `dash/*_nonminimal_push` cases.
- The Schnorr sighash hashed the full special-tx payload per signature; it now
  commits to `m_extra_payload_single_hash` precomputed in
  `PrecomputedTransactionData::Init` (into "consensus: commit to the Dash tx
  type and payload"); Python and unit vectors updated.
- Taproot outputs were standard to create before activation while being
  anyone-can-spend: `IsStandardTx` now takes `taproot_active` (into "policy:
  reject non-standard taproot spends"); checked in feature_taproot.py.
- PSBT: bitcoin#25513 (tree depth/leaf version validation, an abort via
  `decodepsbt` before) and bitcoin#25858 (tap tree only with a script path,
  fixes the inverted merge condition) backported as commits.
- `MasternodeWidgetUtil::freshAddress` asks for `OutputType::LEGACY` explicitly.
- `getrawchangeaddress` honours `-changetype`; both RPC helps use `DefaultHint`.
- `outputtype.cpp` fallthrough (clang `-Wimplicit-fallthrough`), descriptor
  `pkh` error text without `wsh()`, Qt dropdown strings through `tr()`.
- `evo_snapshot_tests` fixture needs more MNHF signals than deployments.
- script_assets: `WITNESS` dropped from the dumped flags, stale imports removed,
  `script_tests.cpp` and the `script_flags` fuzzer keep `SCRIPT_VERIFY_TAPROOT`
  fixed when varying flags (a taproot spend is a plain script without it).
- wallet_taproot.py checks external/internal keypool sizes of a generated wallet
  (bitcoin#22364 coverage).
- `ci/dash/test_unittests.sh`: the no-op `DIR_UNIT_TEST_DATA` export is gone.

Declined or deferred, with the reason:

- Dummy signer picks the key path when the internal key is merely described:
  identical to upstream; bitcoin#26567 (descriptor-based size estimation) is
  the upstream answer, follow-up.
- `CKey::SignSchnorr` early returns without `memory_cleanse`: same as upstream.
- `-addresstype=unknown` accepted: same as upstream.
- Receive tab has no "Address type" label: upstream gui#459 has none either.
- `TEST_RUNNER_TIMEOUT_FACTOR` 4 -> 40 in ci/test/00_setup_env.sh is upstream
  bitcoin#20292 as is; keep or drop is a Dash CI decision.
- No qa-assets corpus in Dash CI: `script_assets_test` stays skipped unless
  `DIR_UNIT_TEST_DATA` is provided; generating a Dash corpus is a follow-up.
  Passing the variable in `ci/dash/test_unittests.sh` alone is a no-op
  (2026-11-15 check): the #19953 CI hunks target `ci/test/04_install.sh` and
  `06_script_b.sh`, which develop deleted in e9b40c44b2 as never wired; Dash CI
  clones no qa-assets; and bitcoin-core's `script_assets_test.json` is dumped
  by Bitcoin's feature_taproot (witness stack, `WITNESS` flag) so it would fail
  under the scriptSig-carried taproot rather than skip. Real follow-up:
  `feature_taproot.py --dumptests`, shrink with `script_assets_test_minimizer`,
  host the JSON (dashpay qa-assets), then curl it in `test_unittests.sh` and
  export `DIR_UNIT_TEST_DATA` before `make check` (shape of bitcoin#23938).
  The #19953 commit body now states the dropped hunks.

## Sixth pass (2026-11-23): review round 4, fixups on the engine tip

GitHub head `07e46ccfd6` is content-identical to local `db78b84548`
(range-diff shows only hash changes). Three fixup commits sit on top of
`bp-taproot` (not yet squashed, wallet branch still based on `db78b84548`):

- `ddc259920e` fixup to `b3cf4b64aa` (feature_taproot test): the
  `is_standard_tx` predicate said `nVersion <= 2`, Dash's
  `TX_MAX_STANDARD_VERSION` is 3 and the Dash version choice
  `random.randint(0, 0x7fff)` hits 3 roughly once per 30k transactions, so
  the test could expect a -26 rejection the node does not return
  (CodeRabbit 2026-11-22). Now `<= 3`. Verified by forcing every transaction
  to version 3: feature_taproot.py passed (109 s).
- `cefc8e2603` fixup to `5eaba7d18d` (#19953) and `863f9ccf2b` fixup to
  `e6ae38c356` (#24217): the #19953 resolution had already written the two
  tapscript validation weight constants as `int64_t`, which is #24217's whole
  change, so #24217 was an empty commit. #19953 goes back to upstream's
  `uint64_t`; #24217 carries the `int64_t` change. The engine tip tree is
  unchanged.

Dashification on top (`bp-taproot` tip, separate commit, droppable): the
tapscript validation budget is denominated in scriptSig bytes here, so
`VALIDATION_WEIGHT_*` -> `VALIDATION_SIZE_*`, `m_validation_weight_left`
-> `m_validation_size_left`, `SCRIPT_ERR_TAPSCRIPT_VALIDATION_WEIGHT` ->
`SCRIPT_ERR_TAPSCRIPT_VALIDATION_SIZE`, feature_taproot.py `sigops_weight`
-> `sigops` (plain sigop count against MAX_BLOCK_SIGOPS). Upstream never
touched these identifiers after #19953. Not built (rename only, grep shows
no leftover); the wallet branch has no further references.

Findings answered without code (replies drafted in the report):

- "#23540 leaves uncompressed legacy keys out of the type checks": the
  `pubkey`/`multisig` asserts for uncompressed keys live in sections that
  upstream `4f933b3d23` (p2wpkh/p2wsh decodescript) added; Dash's
  rpc_decodescript.py has no uncompressed-key section at all, so the hunks
  touch absent code and are dropped like every SegWit-only hunk.
- "Python signer hashes a different version word for negative versions":
  messages.py `CTransaction.deserialize` masks `nVersion` to
  `ver32bit & 0xffff` and `serialize` packs `nVersion | (nType << 16)`;
  the sighash line hashes exactly those bytes. Negative versions are not
  representable in Dash's framework and feature_taproot draws from
  `[0, 0x7fff]`. Pre-existing develop convention, nothing for this PR.
- "Rolling back taproot activation can stop miners from getting block
  templates": declined again. `MaybeUpdateMempoolForReorg` only re-checks
  finality, sequence locks and coinbase maturity; the same holds for every
  Dash next-block mempool rule (`CheckSharedCollateralSpends` under V24,
  `CheckSpecialTx` against the tip) after `invalidateblock` across a fork
  height. Bitcoin's SegWit used a template-time filter
  (`fIncludeWitness`, bitcoin `6dd4bc289c`, removed by `40e871d9b4`) and
  never re-validated the mempool on reorg. A reorg across the activation
  height needs manual `invalidateblock`; ChainLocks rule out the organic
  case. Follow-up option if wanted: re-run `CheckInputScripts` in the reorg
  filter when the next block drops the flag.
- "Mempool activation rules disagree at an intermediate commit": the
  disagreement starts at the upstream #20165 pick, not at the Dash policy
  commit; folding `30bb1db1ac` (local `ee3887025c`) into `5fb4187392`
  (local `c8a4185548`) would not make #20165 coherent. Kept separate; a
  fold is one `rebase -i` if the maintainer prefers.
- "Retain keypool coverage from #22364": #22364 is on the wallet branch,
  not in PR 8089. There the tr() default is gated on `isTaprootActive()`,
  the upstream 3-to-4 key count does not apply, and wallet_taproot.py
  checks keypool sizes for a wallet created after activation (2 * 100 - 2,
  refill to 2 * 120) and the no-tr() case before activation. Open: the
  wallet #22364 commit body has no "Dash:" note about the dropped
  wallet_createwallet.py / wallet_keypool.py hunks (reword when the wallet
  branch is next rebased).
- "#24343 descriptor tests", "missing wallet/PSBT/RPC/GUI chain": PR
  description mismatch, PR 8089 is engine-only; the description rewrite is
  still pending.
- `linux64_asan-test` lost its runner in the last CI run (no log).

## Fifth pass (2026-11-20): CI failure, review round 3, rebase onto 8202

Backups: `bp-taproot-pre-rebase5`, `bp-taproot-wallet-pre-rebase5`.
develop moved to `b281437c43` (dash#8202 CI jobs tuning, dash#8191 test data
lists, bitcoin#29401 struct.pack removal, 105 commits).

CI failure in the pasted log: `feature_llmq_connections.py` bumps mocktime by
`120 * timeout_factor`; the `#20292` backport raised Dash CI's
`TEST_RUNNER_TIMEOUT_FACTOR` from 4 to 40, so `mockscheduler` rejected
4800 s (limit 3600). Fix: the ci hunk is dropped from `#20292` (commit body
says why). CodeRabbit had flagged the same hunk on 2026-11-10.

Reviewer findings (PastaClaw 2026-11-15 and 2026-11-18, CodeRabbit
2026-11-15 and 2026-11-18) and what was done:

- Sighash `nVersion | (nType << 16)` sign-extends a negative version
  (real, blocking): `SignatureHashSchnorr` now uses `PackVersionAndType`,
  folded into the sighash commit. The Python framework already hashes the
  serialized word, so it needed no change.
- `decodescript` returned a `p2sh` address for a taproot script (real,
  blocking): bitcoin#23486 moved from the wallet branch into the engine,
  with the vector adapted (no address, `raw()` descriptor) until #22051.
- `script_flags` fuzz target asserted on P2TR prevouts (real, blocking):
  bitcoin#20242 backported 1:1 (spent outputs initialise `txdata`).
- `script` fuzz target asserted on P2TR because the engine's
  `ExtractDestination` returns false for TAPROOT (real): TAPROOT added to
  the no-destination group in #19953, removed again in #22051.
- Retry mask stripped `SCRIPT_VERIFY_TAPROOT` (real): the flag now lives in
  `MANDATORY_SCRIPT_VERIFY_FLAGS` as upstream's bitcoin#26291 (already in
  develop) has it, instead of the standard-only set; done in #19953.
- Mempool flags inconsistent around activation (real, blocking): new Dash
  commit "validation: apply SCRIPT_VERIFY_TAPROOT in the mempool exactly
  when the next block does" (`Workspace::m_taproot_active`, policy flags
  drop the bit before activation, the consensus recheck adds it when the
  next block enforces it). Reorg re-validation of mempool entries was
  declined: no soft fork does that here or upstream, and ChainLocks make a
  reorg across the activation height impractical.
- Final script-asset vectors run without the taproot bit (real,
  suggestion): the success loop now also requires `same_taproot`.
- "bitcoin#23394 is unmerged": wrong, upstream merge `5ccab7187b`.
- "post-#21246 tests missing" / "wallet chain missing" / keypool test:
  PR-description mismatch, the GitHub head was the engine branch while the
  description still listed the wallet chain. #23540, #24217, #24799, #26383
  and #26934 touch engine files only and moved into the engine branch.
- Script-asset corpus in CI (carried blocker): still open; needs a Dash
  corpus hosted somewhere CI can fetch (bitcoin#23938 shape).

Engine branch: `bp-taproot`, 28 commits on `b281437c43`; the six moved
backports sit after the two Dash test commits. Wallet branch
`bp-taproot-wallet`: 26 commits on the engine (notes last), duplicates
dropped, #22051 updates the decodescript vector (address, `addr()`
descriptor) and restores the fuzz invariant; #23394 registers its vectors
in develop's `target_json_data_sources` upstream list (dash#8191).

Verification: engine tip built (CMake, Debug, WERROR), ctest 188/188,
functional feature_taproot, feature_block, rpc_blockchain, mempool_accept,
rpc_psbt, rpc_rawtransaction, rpc_signrawtransactionwithkey, wallet_basic,
rpc_decodescript, feature_llmq_connections green; `script_flags` fuzz
target replayed with a P2TR prevout and a 64-byte signature push under
SCRIPT_VERIFY_TAPROOT exits 0 (input kept in the scratchpad, not run
against the old binary). flake8 (repo rule set) clean on both branches.
Wallet tip: built, ctest 188/188, 26 functional scripts green (feature_taproot,
wallet_taproot, rpc_psbt, rpc_decodescript, wallet_createwallet,
wallet_descriptor, wallet_importdescriptors, wallet_send, wallet_keypool,
wallet_change_address and the engine set among them; legacy-wallet
variants skipped without BDB).

## Rebase onto the CMake develop (2026-11-17, fourth pass)

Base: origin/develop 9d30e4e078 (177 commits since 0a163bb0a7: dash#7481
replaces Autotools with CMake, blst is a vendored subtree under src/blst,
bitcoin#24914 reorders wallet record loading, many backports). Backups:
`bp-taproot-pre-rebase4`, `bp-taproot-wallet-pre-rebase4`. Still 20 engine +
32 wallet commits; `bp-taproot` = engine tip, `bp-taproot-wallet` on top.

Conflicts and what changed:
- #19953: `configure.ac` and `src/Makefile.test.include` are gone. The
  secp256k1 subtree's CMake enables schnorrsig and extrakeys by default, so
  the `--enable-module-schnorrsig` hunk has no equivalent (develop already
  compiles those modules); the minimizer is listed in
  `src/test/fuzz/CMakeLists.txt`. Noted in the commit body.
- #23394: `bip341_wallet_vectors.json` registered in `src/test/CMakeLists.txt`
  (`generate_header_from_json` plus the `.json.h` in the test sources).
- #22051: doc/descriptors.md (keep develop's new sortedmulti example and the
  tr() line), `getaddressinfo` help (`isscript` is optional on develop; keep
  `output_key`).
- "wallet: activate one ScriptPubKeyMan per output type": walletdb.cpp is
  restructured by bitcoin#24914; the optional type byte now lives in
  `LoadActiveSPKMs` (`if (!key.empty()) key >> output_type;`), the
  Write/Erase side applied unchanged.
- "test: rename sign_input to sign_input_legacy": develop's new
  mempool_accept.py calls `sign_input`; the rename commit now updates it too
  (found by the functional run, fixed in a second pass).

Build on this VM now (system packages, no depends):
`cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug -DWERROR=ON
-DENABLE_CRASH_HOOKS=ON -DENABLE_STACKTRACES=ON -DBUILD_GUI=ON
-DBUILD_GUI_TESTS=ON -DWITH_ZMQ=ON -DBUILD_BENCH=ON -DBUILD_FUZZ_BINARY=ON`,
then `cmake --build build -j16`, `ctest --test-dir build -j10`,
`build/test/functional/test_runner.py -j15 ...`. Binaries are in `build/bin`.
The old Autotools artifacts were removed with `git clean -fdX src` (root-level
ignored files such as `.claude/` and the user's `build.*.log` were left
alone). The 39 "warnings" in a from-scratch build are all in src/blst
(C, -Wstack-protector and -Wunterminated-string-initialization), not under
-Werror and not ours.

Verified: engine tip and wallet tip build with no warnings outside blst,
ctest 185/185 on both, functional sets green (engine: feature_taproot,
feature_block, rpc_blockchain, mempool_accept, rpc_psbt, rpc_rawtransaction,
rpc_signrawtransactionwithkey, wallet_basic, rpc_decodescript; wallet: the 19
of the previous passes plus mempool_accept), decodescript on a P2TR script at
the engine tip has no address field, flake8 with the repo rule set clean on
all changed python files.

## Cleanup of the #19953 commit (2026-11-15, third pass)

Base moved to origin/develop 0a163bb0a7 (three script-only commits). The
Merge #19953 commit no longer carries intermediate scaffolding; later commits
no longer undo it. Backups of the previous layout: `bp-taproot-pre-clean`,
`bp-taproot-wallet-pre-clean`.

Moved into #19953 because upstream has it 1:1 (develop API where it differs):
the OP_IF/OP_NOTIF MINIMALIF rule in EvalScript, the sigops/size budget check
in EvalChecksigTapscript, the full BIP341 "data about the input" block
(spend_type, prevout, annex) in SignatureHashSchnorr, its MissingDataBehavior
parameter plus HandleMissingData use (develop already has the enum from
bitcoin#21365), the explicit template instantiations and header declaration,
live VALIDATION_WEIGHT_* constants in script.h, taproot detection in
PrecomputedTransactionData::Init through `force` and the 34-byte OP_1 check
(upstream shape; the carrier commit swaps in `IsPayToTaproot()`).

Removed from #19953: six duplicated "replace it to real detection" TODOs, the
commented-out VerifyTaprootCommitment/VerifyWitnessProgram block, the
commented-out weight constants, `[[maybe_unused]] ext_flag` with its TODO,
HASHER_TAPTWEAK (unused once the block is gone), the sigcache.h "swap storeIn"
TODO (the constructor is byte-identical to develop), the policy.h "use it or
remove" TODO (`static constexpr`, brace on the same line as upstream), the
drive-by doc rewrite in standard.h, the dropped "no default case" comment in
GetTxnOutputType, `if False:` / `if True: pass` scaffolding and commented
imports in feature_taproot.py.

Bug fixed in the engine-only state: ExtractDestination returned true with
CNoDestination for TAPROOT, so decodescript/getrawtransaction printed
`"address": ""` once Solver recognised the type. It now returns false like the
other address-less types; the #22051 backport sets the real destination.
Verified with decodescript on the engine tip: type "taproot", no address.

Consequences for later commits: #20207 and #21246 lose their
VerifyTaprootCommitment comment hunks (noted in their bodies); the carrier
commit introduces the function with the final comments and its message no
longer claims the sighash completion. VerifyTaprootCommitment stays out of
#19953 because without VerifyWitnessProgram it would be an unused static
function (-Werror). Conflicts resolved: #20207/#21246 (drop hunk), carrier
(interpreter.cpp, script.h: its original post-image), policy commit
(policy.h constant line), #22051 and the TaprootDestination rename
(standard.h doc comment: develop text plus the new destination line;
standard.cpp: the real destination case).

Verified: the #19953 commit alone builds with zero warnings; engine tip
eab82dc64e and wallet tip build with zero warnings, `make check` incl.
test_dash-qt green, functional sets green (engine: feature_taproot,
feature_block, rpc_blockchain, mempool_accept, rpc_psbt, rpc_rawtransaction,
rpc_signrawtransactionwithkey, wallet_basic, rpc_decodescript; wallet: the
19 from the previous pass). Lesson: never `git add -A` in this checkout, it
picked up the untracked relic autoheader files; removed in a second pass.

Still not 1:1 in #19953, left for a later pass if wanted: the Dash copy of
feature_taproot.py is already de-witnessed there (the final test commit
reworks it again); `SIG_TAPROOT_SIZE` is upstream's `WITNESS_V1_TAPROOT_SIZE`;
the carrier commit carries bitcoin#22051-era refactors
(ComputeTapleafHash/ComputeTaprootMerkleRoot, XOnlyPubKey::CheckTapTweak).

## Two branches (2026-11-15, after the second rebase onto develop)

Rebased onto `origin/develop` at 3a6a621887 (dash#8150). dash#8080 and
dash#8150 are merged there, so the two #8080 commits and the branch's own
`evo_snapshot_tests` fixture change are gone (develop's test fills every
version bit). Backups: `bp-taproot-pre-rebase3`, `bp-taproot-engine-pre-rebase3`
(both on the old base), `bp-taproot-engine-rebased-v1`,
`bp-taproot-engine-pre-fold` / `bp-taproot-pre-fold` (the short-lived
three-branch layout with a separate `bp-taproot-prereq`; the user wants no
prerequisite PR, the scripted-diff belongs to #19953).

- `bp-taproot` (was `bp-taproot-engine`; 20 commits, 3020 insertions, PR 8089,
  tracks `knst/bp-taproot`): the Dash commit
  "test: rename sign_input to sign_input_legacy to match upstream" (the
  bitcoin#28025 backport had dropped the suffix; upstream tests import the long
  name; earlier this hid under a "Merge #17141" label although #17141 renames
  `SegwitVersion1SignatureHash`, which Dash never had), then bitcoin#19953 as
  one commit (incl. its scripted-diff "put ECDSA in name of signature
  functions", minus the spent-outputs refactor develop already has and the
  SegWit-only `VerifyWitnessProgram` rename), #20161 .. #21246, the four Dash
  consensus/policy commits, the two test commits. Checked alone on develop:
  build with zero warnings, `make check` incl. `test_dash-qt`, flake8 with the
  repo rule set, 10 functional tests (feature_taproot, feature_block,
  rpc_blockchain, mempool_accept, rpc_psbt, rpc_rawtransaction,
  rpc_signrawtransactionwithkey, wallet_basic, feature_dip0020_activation).
- `bp-taproot-wallet` (was `bp-taproot`) = engine + 31 user-facing commits +
  this notes commit (2nd PR, push as `knst/bp-taproot-wallet`). Checked
  on 3a6a621887: build with zero warnings, `make check` incl. `test_dash-qt`,
  flake8, 19 functional tests (feature_taproot, wallet_taproot, wallet_signer,
  rpc_psbt, rpc_decodescript, the descriptor-wallet set, rpc_createmultisig,
  rpc_deriveaddresses, rpc_getdescriptorinfo, feature_block, rpc_blockchain).

Not split out, on purpose: `--enable-module-schnorrsig` plus `XOnlyPubKey`
(dead code and longer compiles until the engine lands, user's call);
develop already has `m_spent_outputs`, `TaggedHash` and `SpanPopBack`, so the
other #19953 refactor has nothing left to split; #20180/#20245 only move code
that #19953 introduces (`script_assets_test`); the python taproot helpers are
used by feature_taproot only; the `TEST_RUNNER_TIMEOUT_FACTOR` 4 -> 40 line
(#20292) is still the user's decision.

Conflicts in this rebase, all small: `configure.ac` (develop dropped
`src/dashbls` from `AC_CONFIG_SUBDIRS`, dash#7678; keep `--enable-module-schnorrsig`),
`evo_snapshot_tests.cpp` (take develop), `descriptor_tests.cpp` (develop's
partial bitcoin#24149 added `SIGNABLE_FAILS = 256` and the hash-preimage
`sigdata`; keep both, sign through `ProduceSignature` with the taproot
`txdata`, as upstream does), `rpc_psbt.py` (develop's whitelist extra_args
join the `-vbparams` line; the `tr()` section uses `generate_keypair(wif=True)`
from bitcoin#27733 instead of `ECKey`). Two leftovers cleaned in the #19953
commit while resolving: commented-out BIP143 fields in
`PrecomputedTransactionData`, and a `default:` label next to
`case TxoutType::TAPROOT` in `wallet/rpc/backup.cpp` (the switch is meant to
warn on missing cases).

Build note: develop now needs blst (dash#7678), shipped only through depends.
`make -C depends -j8 blst` builds and caches it but does not install; extract
`depends/built/x86_64-pc-linux-gnu/blst/blst-*.tar.gz` into
`depends/x86_64-pc-linux-gnu/` and configure with
`BLST_CPPFLAGS=-I$PWD/depends/x86_64-pc-linux-gnu/include`
`BLST_LIBS=-L$PWD/depends/x86_64-pc-linux-gnu/lib` (no `--prefix`, so Qt and
the rest stay system packages).

PR 8089 review state: no new findings since 2026-11-10; the one open thread
(snapshot fixture) is closed by dash#8150.

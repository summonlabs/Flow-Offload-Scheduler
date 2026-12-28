// Flow Offload Scheduler - internal engine representation.
// Copyright 2026 Summon Software Labs.
// Licensed under the Apache License, Version 2.0.
//
// Locking contract
// ----------------
//  * Impl::state_mutex guards every field of Impl except the async operation
//    table, which has its own Impl::operation_mutex.
//  * The two locks are never held at the same time. A worker computes a
//    placement holding only state_mutex, releases it, and only then takes
//    operation_mutex to publish the result. There is therefore no lock order to
//    invert.
//  * No callback, no event emission and no join ever happens under state_mutex
//    except the durable commit, which is a leaf operation that acquires no
//    lock owned by this runtime.
//  * ThreadPool::shutdown() joins workers that themselves take state_mutex, so
//    it is always called with state_mutex released.

#ifndef FLOW_OFFLOAD_SRC_ENGINE_INTERNAL_HPP
#define FLOW_OFFLOAD_SRC_ENGINE_INTERNAL_HPP

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

#include "flow_offload/engine.hpp"

namespace flow_offload {

/// Deterministic rank tuple. Comparison is lexicographic over these fields; the
/// final field is the target identity, which is unique, so the order is total
/// and cannot depend on the order in which targets were supplied.
struct RankKey {
  std::uint8_t sticky{1};
  std::uint8_t domain_rank{1};
  std::uint8_t cost_rank{255};
  std::uint32_t utilisation_ppm{0};
  std::uint64_t target{0};
};

[[nodiscard]] int compare_rank(const RankKey& a, const RankKey& b) noexcept;

/// Saturating addition for counters, so accounting can never wrap to a small
/// value that looks like a fresh baseline.
[[nodiscard]] constexpr std::uint64_t saturating_add(std::uint64_t a, std::uint64_t b) noexcept {
  return a > (std::numeric_limits<std::uint64_t>::max() - b) ? std::numeric_limits<std::uint64_t>::max()
                                                             : a + b;
}

/// The load actually offered to a target, and whether it is known at all.
struct EffectiveLoad {
  bool known{false};
  CapacityVector used{};
  ReasonCode reason{ReasonCode::RejectedMissingEvidence};
};

struct TargetState {
  TargetDescriptor descriptor{};
  /// True only when the target's descriptor is trustworthy in this coordinator
  /// incarnation, which requires an explicit declaration. A restored or
  /// invalidated target is not declared, so it can never accept a flow no matter
  /// what lifecycle value was persisted.
  bool declared{false};
  bool has_load{false};
  LoadEvidence load{};
  bool conflicting{false};
  CapacityVector scheduled{};
};

struct StateHolder {
  FlowId flow{};
  FlowGeneration flow_generation{};
  TargetId target{};
  TargetIncarnation incarnation{};
  AssignmentId assignment{};
  bool handoff_pending{false};
  MigrationAttemptId pending_attempt{};
};

/// State of one asynchronous placement. Every field is guarded by
/// Impl::operation_mutex.
/// Whether an attempt can still change anything.
[[nodiscard]] constexpr bool attempt_is_open(MigrationPhase phase) noexcept {
  return phase != MigrationPhase::Completed && phase != MigrationPhase::Aborted &&
         phase != MigrationPhase::Fenced;
}

/// True when \p mask has a bit this runtime does not define.
[[nodiscard]] constexpr bool has_unknown_capability(CapabilityMask mask) noexcept {
  return (mask >> kCapabilityCount) != 0U;
}

struct AsyncOperation {
  OperationId id{};
  OperationState state{OperationState::Pending};
  ReasonCode reason{ReasonCode::Ok};
  bool has_result{false};
  bool cancel_requested{false};
  PlacementResult result{};
  std::condition_variable ready{};
};

/// Priority used to pick the single most informative refusal reason for a flow
/// when every candidate was rejected. Deterministic: higher wins, ties go to the
/// numerically lower reason code.
[[nodiscard]] int refusal_priority(ReasonCode code) noexcept;

/// Everything an operation can change, and what is derived from it. An operation
/// whose durable commit is refused puts all of it back: what was not committed
/// did not happen, in memory either.
struct EngineImage {
  CoordinatorEpoch epoch{};
  BootId boot{};
  PolicyGeneration policy_generation{};
  ScheduleGeneration schedule_generation{};
  TopologyGeneration topology_generation{};
  Policy policy{};
  bool policy_present{false};

  std::map<FlowId, FlowDescriptor> flows;
  std::map<TargetId, TargetState> targets;
  std::map<FlowId, Assignment> assignments;
  std::map<ExclusiveStateKeyId, StateHolder> holders;
  std::map<MigrationAttemptId, MigrationRecord> migrations;
  std::map<MigrationContractId, MigrationContract> contracts;
  std::map<FenceId, FenceRecord> fences;
  std::map<EvidenceSourceId, SourceWatermark> watermarks;
  std::map<RequestId, RequestRecord> requests;
  std::map<std::uint32_t, std::uint64_t> refusal_counts;
  std::map<AuthorizationId, Authorization> authorizations;
  std::map<RecommendationId, Recommendation> recommendations;

  Counters counters{};
  std::uint64_t next_assignment{1};
  std::uint64_t next_recommendation{1};
  std::uint64_t next_authorization{1};
  std::uint64_t next_attempt{1};
  std::uint64_t next_fence{1};
};

struct Engine::Impl : EngineImage {
  explicit Impl(const EngineConfig& config);
  ~Impl();

  EngineConfig config{};

  mutable std::mutex state_mutex;
  bool open{false};
  bool shutting_down{false};

  std::uint64_t next_operation{1};

  Store store;
  RecoveryReport recovery{};
  ThreadPool pool{};

  mutable std::mutex operation_mutex;
  std::map<OperationId, std::shared_ptr<AsyncOperation>> operations;

  // --- helpers; state_mutex must be held -----------------------------------
  [[nodiscard]] Status persist_locked();
  /// The state to go back to when the commit of an operation is refused. Empty
  /// when nothing is persisted, because then no commit can be refused.
  [[nodiscard]] std::optional<EngineImage> image_locked() const;
  /// Persists, and puts \p before back when that is refused.
  [[nodiscard]] Status commit_locked(std::optional<EngineImage>& before);
  void record_refusal_locked(ReasonCode code);
  [[nodiscard]] DurableState build_durable_locked() const;
  [[nodiscard]] EffectiveLoad effective_load_locked(const TargetState& state,
                                                    Timestamp instant) const;
  [[nodiscard]] FenceId issue_fence_locked(FlowId flow, TargetId target, ReasonCode reason,
                                           Timestamp instant);
  void fence_all_active_locked(Timestamp instant);
  void rebuild_holders_locked();
  [[nodiscard]] const StateHolder* find_holder_locked(ExclusiveStateKeyId key) const;
  [[nodiscard]] std::size_t migrations_in_flight_locked() const;
  [[nodiscard]] bool attempt_in_flight_locked(FlowId flow) const;
  /// Ends an attempt that will not complete, with everything that hung on it:
  /// the handoff of the exclusive state, the fence, and the effect it claimed.
  void end_attempt_locked(MigrationRecord& record, MigrationPhase phase, ReasonCode reason);
  /// Ends every open attempt that starts from or goes to \p target.
  void end_attempts_at_locked(TargetId target, ReasonCode reason);
  /// \p latest is the request just recorded; it is never the one to go.
  void evict_history_locked(RequestId latest = RequestId{});
  void restore_locked(const DurableState& state);
  [[nodiscard]] ReasonCode dominant_refusal_locked(const std::vector<ReasonCode>& reasons) const;
  [[nodiscard]] CapacityVector committed_demand_for_locked(TargetId target) const;
  void recompute_scheduled_locked();
  [[nodiscard]] Policy effective_policy_locked() const;
  /// Whether policy lets a flow run in \p domain, by preference or as fallback.
  [[nodiscard]] bool domain_permitted_locked(ExecutionDomain domain) const;
  [[nodiscard]] ReasonCode evaluate_target_locked(const FlowDescriptor& flow,
                                                  const TargetState& target, Timestamp instant,
                                                  CandidateView& out) const;
};

/// Runs a placement request with state_mutex already held. Implemented in
/// placement.cpp so the decision procedure is readable on its own.
[[nodiscard]] PlacementResult place_locked(Engine::Impl& state, const PlacementRequest& request);

/// Runs a bounded rebalance with state_mutex already held.
[[nodiscard]] RebalanceReport rebalance_locked(Engine::Impl& state, const RebalanceRequest& request);

/// Canonical digest of a placement result's decision-relevant content.
[[nodiscard]] Sha256Digest placement_result_digest(const PlacementResult& result) noexcept;

/// Canonical digest of a placement request.
[[nodiscard]] Sha256Digest placement_request_digest(const PlacementRequest& request) noexcept;

}  // namespace flow_offload

#endif  // FLOW_OFFLOAD_SRC_ENGINE_INTERNAL_HPP

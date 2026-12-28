// Flow Offload Scheduler - contract of targets, evidence and placement.
// Copyright 2026 Summon Software Labs.
// Licensed under the Apache License, Version 2.0.

#include "contract.hpp"

using namespace contract;

FOS_TEST(the_next_request_sees_the_last_placement) {
  Engine engine;
  FOS_REQUIRE(ready(engine, policy(), {target(1)}));
  FOS_REQUIRE(engine.register_flow(flow(1, 60)).ok());
  FOS_REQUIRE(engine.register_flow(flow(2, 60)).ok());
  FOS_CHECK(place(engine, 1, 1).accepted);
  FOS_CHECK_EQ(place(engine, 2, 2).outcome, ReasonCode::RejectedCapacityInsufficient);
}

FOS_TEST(a_placed_flow_is_not_counted_twice) {
  Engine engine;
  FOS_REQUIRE(ready(engine, policy(), {target(1)}));
  FOS_REQUIRE(engine.register_flow(flow(1, 60)).ok());
  FOS_CHECK(place(engine, 1, 1).accepted);
  FOS_REQUIRE(engine.declare_target(target(2, 10)).ok());
  FOS_CHECK_EQ(place(engine, 2, 1).outcome, ReasonCode::AcceptedStickyRetention);
}

FOS_TEST(missing_evidence_does_not_hide_what_was_committed) {
  Policy chosen = policy();
  chosen.allow_placement_without_load_evidence = true;
  Engine engine;
  FOS_REQUIRE(engine.open().ok());
  FOS_REQUIRE(engine.set_policy(chosen).ok());
  FOS_REQUIRE(engine.declare_target(target(1)).ok());
  FOS_REQUIRE(engine.register_flow(flow(1, 60)).ok());
  FOS_REQUIRE(engine.register_flow(flow(2, 60)).ok());
  const PlacementResult result = engine.place(request(1, {1, 2}));
  FOS_REQUIRE(result.placements.size() == 2U);
  FOS_CHECK_EQ(result.placements[0].outcome, ReasonCode::AcceptedWithoutLoadEvidence);
  FOS_CHECK(!result.placements[1].accepted);
}

FOS_TEST(no_load_model_over_commits_a_target) {
  Policy chosen = policy();
  chosen.load_model = LoadModel::ObservedOnly;
  Engine engine;
  FOS_REQUIRE(ready(engine, chosen, {target(1)}));
  FOS_REQUIRE(engine.register_flow(flow(1, 60)).ok());
  FOS_REQUIRE(engine.register_flow(flow(2, 60)).ok());
  const PlacementResult result = engine.place(request(1, {1, 2}));
  FOS_REQUIRE(result.placements.size() == 2U);
  FOS_CHECK(result.placements[0].accepted);
  FOS_CHECK_EQ(result.placements[1].outcome, ReasonCode::RejectedCapacityInsufficient);
}

FOS_TEST(two_flows_of_one_batch_do_not_get_the_same_state) {
  Engine engine;
  FOS_REQUIRE(ready(engine, policy(), {target(1), target(2)}));
  FOS_REQUIRE(engine.register_flow(stateful(1, 7)).ok());
  FOS_REQUIRE(engine.register_flow(stateful(2, 7)).ok());
  const PlacementResult result = engine.place(request(1, {1, 2}));
  FOS_REQUIRE(result.placements.size() == 2U);
  FOS_CHECK(result.placements[0].accepted);
  FOS_CHECK_EQ(result.placements[1].outcome, ReasonCode::RejectedExclusiveStateConflict);
}

FOS_TEST(exclusive_state_moves_only_by_a_migration) {
  Engine engine;
  FOS_REQUIRE(ready(engine, policy(), {target(1, 100, ExecutionDomain::Host), target(2)}));
  FOS_REQUIRE(engine.register_flow(stateful(1, 7)).ok());
  FOS_CHECK_EQ(place(engine, 1, 1).target, TargetId{2});
  TargetDescriptor draining = target(2);
  draining.lifecycle = TargetLifecycle::Draining;
  FOS_REQUIRE(engine.declare_target(draining).ok());
  FOS_CHECK(!place(engine, 2, 1).accepted);
  FOS_CHECK_EQ(assignment(engine, 1).target, TargetId{2});
  // With its target the state is gone, and the flow starts over.
  FOS_REQUIRE(engine.remove_target(TargetId{2}, TargetIncarnation{1}, Timestamp{2000}).ok());
  FOS_CHECK_EQ(place(engine, 3, 1).target, TargetId{1});
}

FOS_TEST(targets_without_a_device_are_not_on_the_same_one) {
  Policy chosen = policy();
  chosen.domain_preference = DomainPreference::HostOnly;
  Engine engine;
  FOS_REQUIRE(ready(engine, chosen, {target(1, 100, ExecutionDomain::Host)}));
  FOS_REQUIRE(engine.register_flow(flow(1)).ok());
  FlowDescriptor beside = flow(2);
  beside.locality = LocalityKind::SameDeviceAsFlow;
  beside.locality_anchor = FlowId{1};
  FOS_REQUIRE(engine.register_flow(beside).ok());
  FOS_CHECK(place(engine, 1, 1).accepted);
  FOS_CHECK_EQ(place(engine, 2, 2).outcome, ReasonCode::RejectedAffinityUnsatisfiable);
}

FOS_TEST(a_forbidden_fallback_hides_no_preferred_target) {
  Policy hosts = policy(1);
  hosts.domain_preference = DomainPreference::HostFirst;
  Engine engine;
  FOS_REQUIRE(ready(engine, hosts, {target(1, 100, ExecutionDomain::Host), target(2)}));
  FOS_REQUIRE(engine.register_flow(flow(1)).ok());
  FOS_CHECK_EQ(place(engine, 1, 1).target, TargetId{1});
  Policy offload = policy(2);
  offload.fallback = FallbackPolicy::Forbid;
  FOS_REQUIRE(engine.set_policy(offload).ok());
  const FlowPlacement moved = place(engine, 2, 1);
  FOS_CHECK(moved.accepted);
  FOS_CHECK_EQ(moved.target, TargetId{2});
}

FOS_TEST(evidence_without_a_horizon_is_still_evidence) {
  EngineConfig config{};
  config.evidence_freshness = Duration{0};
  Policy chosen = policy();
  chosen.allow_placement_without_load_evidence = true;
  Engine engine(config);
  FOS_REQUIRE(ready(engine, chosen, {target(1)}));
  FOS_REQUIRE(engine.register_flow(flow(1)).ok());
  FOS_CHECK_EQ(place(engine, 1, 1).outcome, ReasonCode::AcceptedOffloadPlacement);
}

FOS_TEST(a_kept_placement_names_the_capabilities_it_was_kept_for) {
  Engine engine;
  FOS_REQUIRE(ready(engine, policy(), {target(1)}));
  FOS_REQUIRE(engine.register_flow(flow(1)).ok());
  FOS_CHECK(place(engine, 1, 1).accepted);
  TargetDescriptor advanced = target(1);
  advanced.capability_generation = CapabilityGeneration{2};
  FOS_REQUIRE(engine.declare_target(advanced).ok());
  FOS_REQUIRE(engine.ingest_load(idle(1, 2, 1500, 2), Timestamp{1500}).ok());
  FOS_CHECK_EQ(place(engine, 2, 1).outcome, ReasonCode::AcceptedStickyRetention);
  FOS_CHECK_EQ(assignment(engine, 1).capability_generation, CapabilityGeneration{2});
}

FOS_TEST(every_eligible_target_takes_part_in_the_ranking) {
  constexpr std::uint64_t kTargets = kMaxRankedCandidates + 2U;
  Policy chosen = policy();
  chosen.allow_placement_without_load_evidence = true;
  Engine engine;
  FOS_REQUIRE(engine.open().ok());
  FOS_REQUIRE(engine.set_policy(chosen).ok());
  for (std::uint64_t id = 1; id <= kTargets; ++id) {
    TargetDescriptor entry = target(id);
    entry.cost_class = id == kTargets ? CostClass::Economy : CostClass::Standard;
    FOS_REQUIRE(engine.declare_target(entry).ok());
  }
  FOS_REQUIRE(engine.register_flow(flow(1)).ok());
  FOS_CHECK_EQ(place(engine, 1, 1).target, TargetId{kTargets});
}

FOS_TEST(the_same_target_is_declared_again_for_a_newer_topology) {
  Engine engine;
  FOS_REQUIRE(ready(engine, policy(), {target(1)}));
  FOS_REQUIRE(engine.set_topology_generation(TopologyGeneration{2}).ok());
  TargetDescriptor again = target(1);
  again.topology_generation = TopologyGeneration{2};
  FOS_CHECK_EQ(engine.declare_target(again).code(), ReasonCode::AcceptedTargetUpdated);
  FOS_CHECK_EQ(engine.snapshot().live_targets, static_cast<std::size_t>(1));
}

FOS_TEST(a_removed_target_never_returns_in_place) {
  Sandbox sandbox("fos-removed");
  {
    Engine engine(durable(sandbox));
    FOS_REQUIRE(ready(engine, policy(), {target(1)}));
    FOS_REQUIRE(engine.remove_target(TargetId{1}, TargetIncarnation{1}, Timestamp{2000}).ok());
    FOS_CHECK_EQ(engine.declare_target(target(1)).code(), ReasonCode::RejectedTargetRemoved);
  }
  Engine engine(durable(sandbox));
  FOS_REQUIRE(engine.open().ok());
  FOS_CHECK_EQ(engine.declare_target(target(1)).code(), ReasonCode::RejectedTargetRemoved);
  TargetDescriptor replacement = target(1);
  replacement.incarnation = TargetIncarnation{2};
  FOS_CHECK_EQ(engine.declare_target(replacement).code(), ReasonCode::AcceptedTargetUpdated);
}

FOS_TEST(a_late_declaration_changes_nothing) {
  Engine engine;
  FOS_REQUIRE(ready(engine, policy(), {}));
  TargetDescriptor draining = target(1);
  draining.source_sequence = EvidenceSequence{5};
  draining.lifecycle = TargetLifecycle::Draining;
  FOS_REQUIRE(engine.declare_target(draining).ok());
  TargetDescriptor earlier = target(1);
  earlier.source_sequence = EvidenceSequence{4};
  FOS_CHECK_EQ(engine.declare_target(earlier).code(), ReasonCode::RejectedReplayedEvidence);
  FOS_CHECK_EQ(engine.snapshot().live_targets, static_cast<std::size_t>(0));
}

FOS_TEST(a_target_is_removed_once) {
  Engine engine;
  FOS_REQUIRE(ready(engine, policy(), {target(1)}));
  FOS_CHECK_EQ(engine.remove_target(TargetId{1}, TargetIncarnation{1}, Timestamp{2000}).code(),
               ReasonCode::AcceptedTargetRemoved);
  FOS_CHECK_EQ(engine.remove_target(TargetId{1}, TargetIncarnation{1}, Timestamp{2000}).code(),
               ReasonCode::AcceptedNoChangeRequired);
  FOS_CHECK_EQ(engine.snapshot().counters.targets_removed, static_cast<std::uint64_t>(1));
}

FOS_TEST(nothing_is_observed_before_it_happens) {
  Engine engine;
  FOS_REQUIRE(ready(engine, policy(), {}));
  FOS_REQUIRE(engine.declare_target(target(1)).ok());
  FOS_CHECK_EQ(engine.ingest_load(idle(1, 1, 5000), Timestamp{1000}).code(),
               ReasonCode::RejectedOutOfOrderEvidence);
  FOS_CHECK_EQ(engine.ingest_load(idle(1, 1, 1000), Timestamp{1000}).code(),
               ReasonCode::AcceptedEvidenceRecorded);
}

FOS_TEST(a_sequence_number_names_one_observation) {
  Engine engine;
  FOS_REQUIRE(ready(engine, policy(), {}));
  FOS_REQUIRE(engine.declare_target(target(1)).ok());
  FOS_REQUIRE(engine.declare_target(target(2)).ok());
  LoadEvidence first = idle(1);
  LoadEvidence second = idle(2);
  second.source = first.source;
  FOS_CHECK(engine.ingest_load(first, Timestamp{1000}).ok());
  FOS_CHECK_EQ(engine.ingest_load(second, Timestamp{1000}).code(),
               ReasonCode::RejectedConflictingDuplicate);
}

FOS_TEST(a_conflict_lasts_until_something_newer_is_seen) {
  Engine engine;
  FOS_REQUIRE(ready(engine, policy(), {target(1)}));
  FOS_REQUIRE(engine.register_flow(flow(1)).ok());
  LoadEvidence other = idle(1);
  other.source = EvidenceSourceId{50};
  other.utilized = amount(30);
  FOS_CHECK(engine.ingest_load(other, Timestamp{1000}).ok());
  // The same source again, about the same instant: the two still disagree.
  other.source_sequence = EvidenceSequence{2};
  FOS_CHECK(engine.ingest_load(other, Timestamp{1000}).ok());
  FOS_CHECK_EQ(place(engine, 1, 1).outcome, ReasonCode::RejectedConflictingEvidence);
  FOS_CHECK(engine.ingest_load(idle(1, 2, 1100), Timestamp{1100}).ok());
  FOS_CHECK(place(engine, 2, 1).accepted);
}

FOS_TEST(a_known_load_and_an_unsupported_one_disagree) {
  Engine engine;
  FOS_REQUIRE(ready(engine, policy(), {target(1)}));
  LoadEvidence other = idle(1);
  other.source = EvidenceSourceId{50};
  other.state = EvidenceState::Unsupported;
  FOS_CHECK(engine.ingest_load(other, Timestamp{1000}).ok());
  FOS_CHECK_EQ(engine.snapshot().counters.evidence_conflicts, static_cast<std::uint64_t>(1));
}

FOS_TEST(the_number_of_sources_is_bounded) {
  EngineConfig config{};
  config.max_evidence_sources = 1;
  Engine engine(config);
  FOS_REQUIRE(ready(engine, policy(), {target(1)}));
  LoadEvidence other = idle(1, 1, 900);
  other.source = EvidenceSourceId{50};
  FOS_CHECK_EQ(engine.ingest_load(other, Timestamp{1000}).code(),
               ReasonCode::RejectedResourceExhausted);
  FOS_CHECK_EQ(engine.durable_state().watermarks.size(), static_cast<std::size_t>(1));
}

FOS_TEST(every_refused_observation_is_counted) {
  Engine engine;
  FOS_REQUIRE(ready(engine, policy(), {target(1)}));
  LoadEvidence stale = idle(1, 2);
  stale.incarnation = TargetIncarnation{9};
  FOS_CHECK_EQ(engine.ingest_load(stale, Timestamp{1000}).code(), ReasonCode::RejectedStaleIncarnation);
  FOS_CHECK_EQ(engine.ingest_load(idle(77), Timestamp{1000}).code(), ReasonCode::RejectedUnknownTarget);
  FOS_CHECK_EQ(engine.snapshot().counters.evidence_rejected, static_cast<std::uint64_t>(2));
}

FOS_TEST(the_oldest_request_is_forgotten_first) {
  EngineConfig config{};
  config.max_requests = 2;
  Engine engine(config);
  FOS_REQUIRE(ready(engine, policy(), {target(1)}));
  for (std::uint64_t id = 1; id <= 3; ++id) {
    FOS_REQUIRE(engine.register_flow(flow(id)).ok());
  }
  FOS_CHECK(place(engine, 10, 1).accepted);
  FOS_CHECK(place(engine, 5, 2).accepted);
  FOS_CHECK(place(engine, 1, 3).accepted);
  FOS_CHECK_EQ(engine.place(request(1, {3})).status, ReasonCode::AcceptedIdempotentReplay);
}

FOS_TEST(unknown_capabilities_are_refused_everywhere) {
  Engine engine;
  FOS_REQUIRE(ready(engine, policy(), {}));
  constexpr CapabilityMask kUnknown = static_cast<CapabilityMask>(1U) << 40U;
  TargetDescriptor strange_target = target(1);
  strange_target.capabilities |= kUnknown;
  FlowDescriptor strange_flow = flow(1);
  strange_flow.required_capabilities |= kUnknown;
  Policy strange_policy = policy(2);
  strange_policy.required_capabilities |= kUnknown;
  FOS_CHECK_EQ(engine.declare_target(strange_target).code(), ReasonCode::RejectedUnknownCapability);
  FOS_CHECK_EQ(engine.register_flow(strange_flow).code(), ReasonCode::RejectedUnknownCapability);
  FOS_CHECK_EQ(engine.set_policy(strange_policy).code(), ReasonCode::RejectedUnknownCapability);
}

// Flow Offload Scheduler - contract of authority and migration.
// Copyright 2026 Summon Software Labs.
// Licensed under the Apache License, Version 2.0.

#include "contract.hpp"

using namespace contract;

namespace {

/// A stateless flow of 60 on target 2, with an idle target 3 to move to.
bool two_devices(Engine& engine, const TargetDescriptor& destination = target(3)) {
  // Target 2 is the cheaper one, so the flow starts there.
  TargetDescriptor source = target(2);
  source.cost_class = CostClass::Economy;
  return ready(engine, policy(), {source, destination}) && engine.register_flow(flow(1, 60)).ok();
}

}  // namespace

FOS_TEST(a_destination_has_to_be_able_to_run_the_flow) {
  Engine engine;
  TargetDescriptor bare = target(3);
  bare.capabilities = 0;
  FOS_REQUIRE(two_devices(engine, bare));
  MigrationIntent intent = move(1, 3);
  FOS_CHECK_EQ(engine.issue_intent(authorize(engine, 1, 1), intent).code(),
               ReasonCode::RejectedUnsupportedCapability);
}

FOS_TEST(a_destination_has_to_have_room_for_the_flow) {
  Engine engine;
  FOS_REQUIRE(two_devices(engine, target(3, 50)));
  MigrationIntent intent = move(1, 3);
  FOS_CHECK_EQ(engine.issue_intent(authorize(engine, 1, 1), intent).code(),
               ReasonCode::RejectedCapacityInsufficient);
}

FOS_TEST(a_move_respects_a_forbidden_fallback) {
  Policy chosen = policy();
  chosen.fallback = FallbackPolicy::Forbid;
  Engine engine;
  FOS_REQUIRE(ready(engine, chosen, {target(1, 100, ExecutionDomain::Host), target(2)}));
  FOS_REQUIRE(engine.register_flow(flow(1)).ok());
  MigrationIntent intent = move(1, 1);
  FOS_CHECK_EQ(engine.issue_intent(authorize(engine, 1, 1), intent).code(),
               ReasonCode::RejectedPolicyForbidsDomain);
}

FOS_TEST(room_is_kept_for_a_flow_on_its_way) {
  Engine engine;
  FOS_REQUIRE(two_devices(engine));
  MigrationIntent intent = move(1, 3);
  FOS_REQUIRE(engine.issue_intent(authorize(engine, 1, 1), intent).ok());
  // Neither target has 60 left: one still runs the flow, one is promised to it.
  FOS_REQUIRE(engine.register_flow(flow(2, 60)).ok());
  FOS_CHECK_EQ(place(engine, 2, 2).outcome, ReasonCode::RejectedCapacityInsufficient);
  FOS_CHECK_EQ(engine.observe(apply(engine, intent)).code(),
               ReasonCode::AcceptedVerifiedEffectRecorded);
  FOS_CHECK_EQ(place(engine, 3, 2).target, TargetId{2});
}

FOS_TEST(a_flow_has_one_attempt_at_a_time) {
  Engine engine;
  FOS_REQUIRE(two_devices(engine));
  const Authorization authority = authorize(engine, 1, 1);
  MigrationIntent first = move(1, 3);
  MigrationIntent second = move(1, 3);
  FOS_CHECK(engine.issue_intent(authority, first).ok());
  FOS_CHECK_EQ(engine.issue_intent(authority, second).code(),
               ReasonCode::RejectedMigrationAlreadyInFlight);
}

FOS_TEST(a_flow_on_its_way_is_not_placed_elsewhere) {
  Engine engine;
  FOS_REQUIRE(two_devices(engine));
  FOS_REQUIRE(engine.declare_target(target(4)).ok());
  FOS_REQUIRE(engine.ingest_load(idle(4), Timestamp{1000}).ok());
  MigrationIntent intent = move(1, 3);
  FOS_REQUIRE(engine.issue_intent(authorize(engine, 1, 1), intent).ok());
  TargetDescriptor draining = target(2);
  draining.cost_class = CostClass::Economy;
  draining.lifecycle = TargetLifecycle::Draining;
  FOS_REQUIRE(engine.declare_target(draining).ok());
  FOS_CHECK(!place(engine, 2, 1).accepted);
  FOS_CHECK_EQ(assignment(engine, 1).target, TargetId{2});
  FOS_CHECK(engine.observe(apply(engine, intent)).ok());
  FOS_CHECK_EQ(assignment(engine, 1).target, TargetId{3});
}

FOS_TEST(a_replaced_destination_lets_the_flow_try_again) {
  Engine engine;
  TargetDescriptor source = target(2);
  source.cost_class = CostClass::Economy;
  FOS_REQUIRE(ready(engine, policy(), {source, target(3)}));
  FOS_REQUIRE(engine.register_flow(stateful(1, 7)).ok());
  FOS_REQUIRE(engine.register_migration_contract(safe_contract(1, 1, 3)).ok());
  FOS_REQUIRE(engine.register_migration_contract(safe_contract(2, 1, 3, 2)).ok());
  MigrationIntent first = move(1, 3);
  FOS_REQUIRE(engine.issue_intent(authorize(engine, 1, 1), first).ok());
  TargetDescriptor replacement = target(3);
  replacement.incarnation = TargetIncarnation{2};
  FOS_REQUIRE(engine.declare_target(replacement).ok());
  LoadEvidence load = idle(3, 2, 1500);
  load.incarnation = TargetIncarnation{2};
  FOS_REQUIRE(engine.ingest_load(load, Timestamp{1500}).ok());
  MigrationIntent second = move(1, 3, 2);
  FOS_CHECK_EQ(engine.issue_intent(authorize(engine, 2, 1), second).code(),
               ReasonCode::AcceptedMigrationIntentIssued);
}

FOS_TEST(new_capabilities_end_an_attempt) {
  Engine engine;
  FOS_REQUIRE(two_devices(engine));
  MigrationIntent intent = move(1, 3);
  FOS_REQUIRE(engine.issue_intent(authorize(engine, 1, 1), intent).ok());
  TargetDescriptor advanced = target(3);
  advanced.capability_generation = CapabilityGeneration{2};
  advanced.capabilities = 0;
  FOS_REQUIRE(engine.declare_target(advanced).ok());
  MigrationRecord record{};
  FOS_REQUIRE(engine.lookup_migration(intent.attempt, record));
  FOS_CHECK_EQ(record.intent.phase, MigrationPhase::Aborted);
  FOS_CHECK_EQ(record.abort_reason, ReasonCode::RejectedStaleCapabilityGeneration);
}

FOS_TEST(an_attempt_that_ended_leaves_nothing_behind) {
  Engine engine;
  FOS_REQUIRE(two_devices(engine));
  MigrationIntent intent = move(1, 3);
  FOS_REQUIRE(engine.issue_intent(authorize(engine, 1, 1), intent).ok());
  FOS_CHECK_EQ(
      engine.acknowledge(acknowledgement(intent, MigrationActor::Source, false)).code(),
      ReasonCode::AcceptedMigrationAborted);
  FOS_CHECK_EQ(assignment(engine, 1).effect, EffectState::Unknown);
  for (const FenceRecord& fence : engine.active_fences()) {
    FOS_CHECK(fence.id != intent.fence);
  }
}

FOS_TEST(an_authorization_of_an_earlier_life_is_refused) {
  Sandbox sandbox("fos-earlier");
  Authorization earlier{};
  {
    Engine engine(durable(sandbox));
    FOS_REQUIRE(two_devices(engine));
    earlier = authorize(engine, 1, 1);
    FOS_REQUIRE(earlier.id.is_valid());
  }
  Engine engine(durable(sandbox));
  FOS_REQUIRE(engine.open().ok());
  TargetDescriptor source = target(2);
  source.cost_class = CostClass::Economy;
  for (const TargetDescriptor& entry : {source, target(3)}) {
    FOS_REQUIRE(engine.declare_target(entry).ok());
    FOS_REQUIRE(engine.ingest_load(idle(entry.target.value(), 2), Timestamp{1000}).ok());
  }
  // The new incarnation has granted the same number again.
  const Authorization current = authorize(engine, 2, 1);
  FOS_CHECK_EQ(current.id, earlier.id);
  MigrationIntent intent = move(1, 3);
  FOS_CHECK_EQ(engine.issue_intent(earlier, intent).code(), ReasonCode::RejectedFencedByRestart);
  FOS_CHECK(engine.issue_intent(current, intent).ok());
}

FOS_TEST(a_restart_without_a_store_is_a_restart) {
  Engine engine;
  FOS_REQUIRE(two_devices(engine));
  const Authorization earlier = authorize(engine, 1, 1);
  const EngineSnapshot before = engine.snapshot();
  engine.shutdown();
  FOS_REQUIRE(engine.open().ok());
  FOS_CHECK(engine.snapshot().epoch > before.epoch);
  FOS_CHECK(engine.snapshot().boot != before.boot);
  FOS_CHECK_EQ(engine.snapshot().live_targets, static_cast<std::size_t>(0));
  MigrationIntent intent = move(1, 3);
  FOS_CHECK(engine.issue_intent(earlier, intent).failed());
}

FOS_TEST(an_authorization_ends_with_the_place_it_was_granted_for) {
  Engine engine;
  FOS_REQUIRE(two_devices(engine));
  const Authorization authority = authorize(engine, 1, 1);
  MigrationIntent there = move(1, 3);
  FOS_REQUIRE(engine.issue_intent(authority, there).ok());
  FOS_REQUIRE(engine.observe(apply(engine, there)).ok());
  MigrationIntent back = move(1, 2);
  FOS_CHECK_EQ(engine.issue_intent(authority, back).code(),
               ReasonCode::RejectedRecommendationMismatch);
}

FOS_TEST(an_observation_of_another_flow_generation_verifies_nothing) {
  Engine engine;
  FOS_REQUIRE(two_devices(engine));
  MigrationIntent intent = move(1, 3);
  FOS_REQUIRE(engine.issue_intent(authorize(engine, 1, 1), intent).ok());
  EffectObservation seen = apply(engine, intent);
  seen.flow_generation = FlowGeneration{7};
  FOS_CHECK_EQ(engine.observe(seen).code(), ReasonCode::RejectedStaleFlowGeneration);
}

FOS_TEST(attempts_that_ended_are_bounded_history) {
  EngineConfig config{};
  config.max_history = 2;
  Engine engine(config);
  FOS_REQUIRE(two_devices(engine));
  for (std::uint64_t round = 1; round <= 5; ++round) {
    MigrationIntent intent = move(1, 3);
    FOS_REQUIRE(engine.issue_intent(authorize(engine, round, 1), intent).ok());
    FOS_REQUIRE(engine.abort_migration(intent.attempt, ReasonCode::Ok, Timestamp{2000}).ok());
  }
  FOS_CHECK_EQ(engine.durable_state().migrations.size(), static_cast<std::size_t>(2));
}

FOS_TEST(a_rebalance_plans_only_what_can_be_issued) {
  Policy chosen = policy();
  Engine engine;
  TargetDescriptor fixed = target(2);
  fixed.cost_class = CostClass::Economy;
  fixed.supports_migration = false;
  FOS_REQUIRE(ready(engine, chosen, {fixed, target(3)}));
  FOS_REQUIRE(engine.register_flow(flow(1, 60)).ok());
  FOS_CHECK_EQ(place(engine, 1, 1).target, TargetId{2});
  // Make the source look busy, so that moving away would help.
  LoadEvidence busy = idle(2, 2, 1500);
  busy.utilized = amount(90);
  FOS_REQUIRE(engine.ingest_load(busy, Timestamp{1500}).ok());
  RebalanceRequest rebalance{};
  rebalance.request = RequestId{9};
  rebalance.evaluation_instant = Timestamp{2000};
  FOS_CHECK(engine.rebalance(rebalance).intents.empty());
}

FOS_TEST(a_rebalance_leaves_a_flow_on_its_way_alone) {
  Engine engine;
  FOS_REQUIRE(two_devices(engine));
  MigrationIntent intent = move(1, 3);
  FOS_REQUIRE(engine.issue_intent(authorize(engine, 1, 1), intent).ok());
  FOS_REQUIRE(engine.declare_target(target(4)).ok());
  FOS_REQUIRE(engine.ingest_load(idle(4), Timestamp{1000}).ok());
  LoadEvidence busy = idle(2, 2, 1500);
  busy.utilized = amount(90);
  FOS_REQUIRE(engine.ingest_load(busy, Timestamp{1500}).ok());
  RebalanceRequest rebalance{};
  rebalance.request = RequestId{9};
  rebalance.evaluation_instant = Timestamp{2000};
  FOS_CHECK(engine.rebalance(rebalance).intents.empty());
}

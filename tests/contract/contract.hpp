// Flow Offload Scheduler - what the contract cases share.
// Copyright 2026 Summon Software Labs.
// Licensed under the Apache License, Version 2.0.
#ifndef FOS_TEST_CONTRACT_HPP
#define FOS_TEST_CONTRACT_HPP

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

#include "flow_offload/engine.hpp"
#include "flow_offload/service.hpp"
#include "flow_offload/store.hpp"
#include "harness.hpp"
#include "support/process.hpp"

namespace contract {

using namespace flow_offload;

/// The same amount in every dimension.
inline CapacityVector amount(std::uint64_t value) {
  return CapacityVector{value, value, value, value};
}

inline Policy policy(std::uint64_t generation = 1) {
  Policy out{};
  out.generation = PolicyGeneration{generation};
  out.domain_preference = DomainPreference::OffloadFirst;
  out.fallback = FallbackPolicy::AllowHostFallback;
  out.max_cost_class = CostClass::Standard;
  out.allow_migration = true;
  return out;
}

inline TargetDescriptor target(std::uint64_t id, std::uint64_t capacity = 100,
                               ExecutionDomain domain = ExecutionDomain::OffloadDevice) {
  TargetDescriptor out{};
  out.target = TargetId{id};
  out.incarnation = TargetIncarnation{1};
  out.capability_generation = CapabilityGeneration{1};
  out.topology_generation = TopologyGeneration{1};
  out.domain = domain;
  out.kind = domain == ExecutionDomain::Host ? TargetKind::HostKernelPath : TargetKind::SmartNic;
  out.host = HostId{1};
  out.device = domain == ExecutionDomain::Host ? DeviceId{0} : DeviceId{id};
  out.capabilities = capability_bit(Capability::ConnectionTracking);
  out.capacity = amount(capacity);
  out.cost_class = CostClass::Standard;
  out.lifecycle = TargetLifecycle::Ready;
  out.supports_stateful = true;
  out.supports_migration = true;
  out.source = EvidenceSourceId{1};
  out.source_sequence = EvidenceSequence{1};
  out.issued_at = Timestamp{100};
  return out;
}

inline FlowDescriptor flow(std::uint64_t id, std::uint64_t demand = 10) {
  FlowDescriptor out{};
  out.flow = FlowId{id};
  out.generation = FlowGeneration{1};
  out.function = ProcessingFunctionId{1};
  out.statefulness = Statefulness::Stateless;
  out.required_capabilities = capability_bit(Capability::ConnectionTracking);
  out.max_cost_class = CostClass::Standard;
  out.demand = amount(demand);
  out.allow_migration = true;
  return out;
}

inline FlowDescriptor stateful(std::uint64_t id, std::uint64_t key, std::uint64_t demand = 10) {
  FlowDescriptor out = flow(id, demand);
  out.statefulness = Statefulness::Stateful;
  out.exclusive_state_key = ExclusiveStateKeyId{key};
  return out;
}

/// An idle target, observed at \p at by a source of its own.
inline LoadEvidence idle(std::uint64_t id, std::uint64_t sequence = 1, std::uint64_t at = 1000,
                         std::uint64_t capability = 1) {
  LoadEvidence out{};
  out.target = TargetId{id};
  out.incarnation = TargetIncarnation{1};
  out.capability_generation = CapabilityGeneration{capability};
  out.source = EvidenceSourceId{1000 + id};
  out.source_sequence = EvidenceSequence{sequence};
  out.observed_at = Timestamp{at};
  out.state = EvidenceState::Known;
  return out;
}

inline PlacementRequest request(std::uint64_t id, const std::vector<std::uint64_t>& flows,
                                std::uint64_t at = 2000) {
  PlacementRequest out{};
  out.request = RequestId{id};
  out.evaluation_instant = Timestamp{at};
  for (const std::uint64_t entry : flows) {
    out.items.push_back(PlacementItem{FlowId{entry}, FlowGeneration{}});
  }
  return out;
}

/// Places one flow and says what became of it.
inline FlowPlacement place(Engine& engine, std::uint64_t id, std::uint64_t flow_id,
                           std::uint64_t at = 2000) {
  const PlacementResult result = engine.place(request(id, {flow_id}, at));
  return result.placements.empty() ? FlowPlacement{} : result.placements.front();
}

/// Opens \p engine with a policy and idle targets.
inline bool ready(Engine& engine, const Policy& chosen, const std::vector<TargetDescriptor>& targets) {
  if (engine.open().failed() || engine.set_policy(chosen).failed()) {
    return false;
  }
  for (const TargetDescriptor& entry : targets) {
    if (engine.declare_target(entry).failed() ||
        engine.ingest_load(idle(entry.target.value()), Timestamp{1000}).failed()) {
      return false;
    }
  }
  return true;
}

inline Assignment assignment(const Engine& engine, std::uint64_t flow_id) {
  Assignment out{};
  (void)engine.lookup_assignment(FlowId{flow_id}, out);
  return out;
}

/// The authority to move a flow from where it was placed just now.
inline Authorization authorize(Engine& engine, std::uint64_t id, std::uint64_t flow_id) {
  Authorization out{};
  (void)engine.authorize(place(engine, id, flow_id).recommendation, Timestamp{2000}, out);
  return out;
}

inline MigrationIntent move(std::uint64_t flow_id, std::uint64_t destination,
                            std::uint64_t incarnation = 1, std::uint64_t capability = 1) {
  MigrationIntent out{};
  out.flow = FlowId{flow_id};
  out.destination_target = TargetId{destination};
  out.destination_incarnation = TargetIncarnation{incarnation};
  out.destination_capability_generation = CapabilityGeneration{capability};
  out.issued_at = Timestamp{2000};
  return out;
}

inline MigrationContract safe_contract(std::uint64_t id, std::uint64_t flow_id,
                                       std::uint64_t destination, std::uint64_t incarnation = 1) {
  MigrationContract out{};
  out.id = MigrationContractId{id};
  out.flow = FlowId{flow_id};
  out.flow_generation = FlowGeneration{1};
  out.statefulness = Statefulness::Stateful;
  out.state_transfer_defined = true;
  out.ordering_preserved = true;
  out.rollback_defined = true;
  out.exclusive_handoff = true;
  out.destination_target = TargetId{destination};
  out.destination_incarnation = TargetIncarnation{incarnation};
  out.destination_capability_generation = CapabilityGeneration{1};
  out.policy_generation = PolicyGeneration{1};
  return out;
}

inline MigrationAcknowledgement acknowledgement(const MigrationIntent& intent, MigrationActor actor,
                                                bool accepted = true) {
  const bool source = actor == MigrationActor::Source;
  MigrationAcknowledgement out{};
  out.attempt = intent.attempt;
  out.actor = actor;
  out.target = source ? intent.source_target : intent.destination_target;
  out.incarnation = source ? intent.source_incarnation : intent.destination_incarnation;
  out.capability_generation =
      source ? intent.source_capability_generation : intent.destination_capability_generation;
  out.epoch = intent.epoch;
  out.boot = intent.boot;
  out.accepted = accepted;
  out.acknowledged_at = Timestamp{2100};
  return out;
}

/// Acknowledges and applies an attempt, and returns the observation that would
/// verify it.
inline EffectObservation apply(Engine& engine, const MigrationIntent& intent) {
  FOS_CHECK(engine.acknowledge(acknowledgement(intent, MigrationActor::Source)).ok());
  FOS_CHECK(engine.acknowledge(acknowledgement(intent, MigrationActor::Destination)).ok());
  AppliedEffect effect{};
  effect.attempt = intent.attempt;
  effect.target = intent.destination_target;
  effect.incarnation = intent.destination_incarnation;
  effect.capability_generation = intent.destination_capability_generation;
  effect.epoch = intent.epoch;
  effect.boot = intent.boot;
  effect.effect_digest = Sha256::of(std::string_view{"effect"});
  effect.applied_at = Timestamp{2200};
  FOS_CHECK(engine.report_applied(effect).ok());
  EffectObservation out{};
  out.flow = intent.flow;
  out.flow_generation = intent.flow_generation;
  out.target = effect.target;
  out.incarnation = effect.incarnation;
  out.capability_generation = effect.capability_generation;
  out.source = EvidenceSourceId{9};
  out.source_sequence = EvidenceSequence{intent.attempt.value()};
  out.state = EvidenceState::Known;
  out.lifecycle = TargetLifecycle::Ready;
  out.effect_digest = effect.effect_digest;
  out.observed_at = Timestamp{2300};
  return out;
}

/// A store directory that removes itself.
class Sandbox {
 public:
  explicit Sandbox(const std::string& label) : path_(fostest::make_temp_directory(label)) {}
  ~Sandbox() { fostest::remove_directory(path_); }
  Sandbox(const Sandbox&) = delete;
  Sandbox& operator=(const Sandbox&) = delete;
  [[nodiscard]] const std::string& path() const { return path_; }
  [[nodiscard]] std::filesystem::path journal() const {
    return std::filesystem::path{path_} / "state.journal";
  }
  [[nodiscard]] std::filesystem::path snapshot() const {
    return std::filesystem::path{path_} / "state.snapshot";
  }

 private:
  std::string path_;
};

inline EngineConfig durable(const Sandbox& sandbox) {
  EngineConfig out{};
  out.persistence_enabled = true;
  out.store.directory = sandbox.path();
  return out;
}

inline std::vector<char> read_file(const std::filesystem::path& path) {
  std::ifstream stream(path, std::ios::binary);
  return std::vector<char>(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
}

inline void write_file(const std::filesystem::path& path, const std::vector<char>& bytes) {
  std::ofstream stream(path, std::ios::binary | std::ios::trunc);
  stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

}  // namespace contract

#endif  // FOS_TEST_CONTRACT_HPP

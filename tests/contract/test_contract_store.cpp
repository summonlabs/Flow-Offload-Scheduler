// Flow Offload Scheduler - contract of the durable store.
// Copyright 2026 Summon Software Labs.
// Licensed under the Apache License, Version 2.0.

#include "contract.hpp"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

using namespace contract;

namespace {

StoreConfig plain(const Sandbox& sandbox) {
  StoreConfig out{};
  out.directory = sandbox.path();
  out.compaction_record_threshold = 1000;
  return out;
}

/// A state with \p flows flows; about a hundred bytes each.
DurableState state_with(std::uint64_t flows) {
  DurableState out{};
  out.epoch = CoordinatorEpoch{1};
  out.boot = BootId{1, 1};
  for (std::uint64_t id = 1; id <= flows; ++id) {
    out.flows.push_back(flow(id));
  }
  return out;
}

/// Commits states of one, two, ... \p count flows and closes the store.
void commit_states(const Sandbox& sandbox, std::uint64_t count) {
  Store store(plain(sandbox));
  FOS_CHECK(store.open().usable);
  for (std::uint64_t flows = 1; flows <= count; ++flows) {
    FOS_CHECK(store.commit(state_with(flows)).ok());
  }
}

std::size_t flows_after_reopen(const Sandbox& sandbox) {
  Store store(plain(sandbox));
  return store.open().usable && store.has_state() ? store.state().flows.size() : 0U;
}

}  // namespace

FOS_TEST(a_damaged_journal_header_is_no_empty_store) {
  Sandbox sandbox("fos-header");
  commit_states(sandbox, 2);
  std::vector<char> bytes = read_file(sandbox.journal());
  bytes[0] = 'X';
  write_file(sandbox.journal(), bytes);
  Store store(plain(sandbox));
  FOS_CHECK_EQ(store.open().kind, RecoveryKind::Corrupt);
  FOS_CHECK(read_file(sandbox.journal()) == bytes);
}

FOS_TEST(a_missing_snapshot_is_no_empty_store) {
  Sandbox sandbox("fos-missing");
  {
    Store store(plain(sandbox));
    FOS_REQUIRE(store.open().usable);
    FOS_REQUIRE(store.commit(state_with(2)).ok());
    FOS_REQUIRE(store.compact(state_with(2)).ok());
  }
  std::filesystem::remove(sandbox.snapshot());
  Store store(plain(sandbox));
  FOS_CHECK(!store.open().usable);
}

FOS_TEST(a_damaged_length_is_no_torn_tail) {
  Sandbox sandbox("fos-length");
  commit_states(sandbox, 3);
  std::vector<char> bytes = read_file(sandbox.journal());
  // The first record now ends far behind the last one.
  bytes[kJournalHeaderBytes + 1U] = 1;
  write_file(sandbox.journal(), bytes);
  Store store(plain(sandbox));
  FOS_CHECK_EQ(store.open().kind, RecoveryKind::Corrupt);
  FOS_CHECK_EQ(read_file(sandbox.journal()).size(), bytes.size());
}

FOS_TEST(a_torn_tail_takes_nothing_with_it) {
  Sandbox sandbox("fos-tail");
  commit_states(sandbox, 2);
  std::vector<char> bytes = read_file(sandbox.journal());
  bytes.insert(bytes.end(), 10U, '\0');
  write_file(sandbox.journal(), bytes);
  // Opening repairs the tail; whoever stops right after it has lost nothing.
  FOS_CHECK_EQ(flows_after_reopen(sandbox), static_cast<std::size_t>(2));
  FOS_CHECK_EQ(flows_after_reopen(sandbox), static_cast<std::size_t>(2));
}

FOS_TEST(a_torn_first_record_is_cut_away) {
  Sandbox sandbox("fos-first");
  commit_states(sandbox, 1);
  std::vector<char> bytes = read_file(sandbox.journal());
  bytes.resize(bytes.size() - 20U);
  write_file(sandbox.journal(), bytes);
  {
    Store store(plain(sandbox));
    FOS_REQUIRE(store.open().usable);
    FOS_CHECK(store.commit(state_with(3)).ok());
  }
  FOS_CHECK_EQ(flows_after_reopen(sandbox), static_cast<std::size_t>(3));
}

FOS_TEST(a_durable_commit_is_accepted_though_compaction_fails) {
  Sandbox sandbox("fos-compaction");
  StoreConfig config = plain(sandbox);
  config.compaction_record_threshold = 1;
  std::filesystem::create_directories(sandbox.snapshot() / "in-the-way");
  std::filesystem::remove_all(sandbox.snapshot());
  Store store(config);
  FOS_REQUIRE(store.open().usable);
  std::filesystem::create_directories(sandbox.snapshot() / "in-the-way");
  FOS_CHECK(store.commit(state_with(2)).ok());
  std::filesystem::remove_all(sandbox.snapshot());
  store.close();
  FOS_CHECK_EQ(flows_after_reopen(sandbox), static_cast<std::size_t>(2));
}

FOS_TEST(a_full_journal_goes_on_in_the_snapshot) {
  Sandbox sandbox("fos-full");
  StoreConfig config = plain(sandbox);
  config.max_journal_bytes = 400;
  Store store(config);
  FOS_REQUIRE(store.open().usable);
  FOS_CHECK(store.commit(state_with(20)).ok());
  store.close();
  FOS_CHECK_EQ(flows_after_reopen(sandbox), static_cast<std::size_t>(20));
}

FOS_TEST(only_what_can_be_read_back_becomes_durable) {
  Sandbox sandbox("fos-readable");
  commit_states(sandbox, 1);
  {
    Store store(plain(sandbox));
    FOS_REQUIRE(store.open().usable);
    DurableState strange = state_with(2);
    strange.flows[0].required_capabilities = static_cast<CapabilityMask>(1U) << 40U;
    FOS_CHECK_EQ(store.commit(strange).code(), ReasonCode::RejectedUnknownCapability);
  }
  FOS_CHECK_EQ(flows_after_reopen(sandbox), static_cast<std::size_t>(1));
}

FOS_TEST(a_half_written_record_is_taken_back) {
  Sandbox sandbox("fos-half");
  Store store(plain(sandbox));
  FOS_REQUIRE(store.open().usable);
  FOS_REQUIRE(store.commit(state_with(1)).ok());
#if defined(_WIN32)
  // The end of the next record cannot be written: another process holds it.
  const HANDLE file =
      ::CreateFileW(sandbox.journal().c_str(), GENERIC_READ | GENERIC_WRITE,
                    FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
  FOS_REQUIRE(file != INVALID_HANDLE_VALUE);
  OVERLAPPED at{};
  at.Offset = static_cast<DWORD>(store.journal_bytes()) + 9000U;
  FOS_REQUIRE(::LockFileEx(file, LOCKFILE_EXCLUSIVE_LOCK, 0, 1U << 20U, 0, &at) != 0);
  FOS_CHECK(store.commit(state_with(100)).failed());
  FOS_CHECK(::UnlockFileEx(file, 0, 1U << 20U, 0, &at) != 0);
  ::CloseHandle(file);
#endif
  FOS_CHECK(store.commit(state_with(3)).ok());
  store.close();
  FOS_CHECK_EQ(flows_after_reopen(sandbox), static_cast<std::size_t>(3));
}

FOS_TEST(a_store_directory_may_have_any_name) {
  Sandbox sandbox("fos-name");
  StoreConfig config = plain(sandbox);
  config.directory = std::filesystem::path{sandbox.path()} / u"\u6d41-\u0416";
  Store store(config);
  FOS_REQUIRE(store.open().usable);
  FOS_CHECK(store.commit(state_with(1)).ok());
}

FOS_TEST(a_store_without_a_directory_has_no_integrity) {
  const Store store{StoreConfig{}};
  FOS_CHECK_EQ(store.verify_integrity().kind, RecoveryKind::Unavailable);
}

namespace {

/// An engine whose store has room for a small state only.
EngineConfig cramped(const Sandbox& sandbox) {
  EngineConfig out = durable(sandbox);
  out.store.max_journal_bytes = 6000;
  out.store.max_snapshot_bytes = 6000;
  return out;
}

}  // namespace

FOS_TEST(a_refused_commit_changes_nothing) {
  Sandbox sandbox("fos-refused");
  Engine engine(cramped(sandbox));
  FOS_REQUIRE(engine.open().ok());
  std::uint64_t id = 1;
  while (id < 200U && engine.register_flow(flow(id)).ok()) {
    ++id;
  }
  FOS_REQUIRE(id < 200U);
  FlowDescriptor found{};
  FOS_CHECK(!engine.lookup_flow(FlowId{id}, found));
  // Asking again must not turn the refusal into "nothing to do".
  FOS_CHECK(engine.register_flow(flow(id)).failed());
  FOS_CHECK_EQ(engine.flow_count(), static_cast<std::size_t>(id - 1U));
}

FOS_TEST(a_placement_is_accepted_only_when_it_is_durable) {
  Sandbox sandbox("fos-durable");
  ScheduleGeneration promised{};
  {
    Policy chosen = policy();
    chosen.sticky = false;
    Engine engine(cramped(sandbox));
    FOS_REQUIRE(ready(engine, chosen, {target(1)}));
    FOS_REQUIRE(engine.register_flow(flow(1)).ok());
    for (std::uint64_t id = 1; id <= 200U; ++id) {
      const PlacementResult result = engine.place(request(id, {1}));
      if (result.accepted) {
        promised = result.schedule_generation;
      }
    }
  }
  Engine engine(durable(sandbox));
  FOS_REQUIRE(engine.open().ok());
  FOS_CHECK_EQ(engine.snapshot().schedule_generation, promised);
}

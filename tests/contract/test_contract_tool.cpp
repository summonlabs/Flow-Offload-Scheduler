// Flow Offload Scheduler - contract of the command line tools.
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

/// A tool built next to this program.
std::string beside(const std::string& name) {
#if defined(_WIN32)
  wchar_t own[MAX_PATH] = {};
  ::GetModuleFileNameW(nullptr, own, MAX_PATH);
  return (std::filesystem::path{own}.parent_path() / (name + ".exe")).string();
#else
  return (std::filesystem::read_symlink("/proc/self/exe").parent_path() / name).string();
#endif
}

int run(const std::string& tool, const std::vector<std::string>& arguments) {
  fostest::ChildProcess child;
  if (!child.launch(beside(tool), arguments).empty()) {
    return -1;
  }
  std::string line;
  while (child.read_line(line)) {
  }
  int code = -1;
  return child.wait_for_exit(code) ? code : -1;
}

}  // namespace

FOS_TEST(a_command_that_worked_says_so) {
  Sandbox sandbox("fos-tool");
  FOS_CHECK_EQ(run("fos_ctl", {"--store", sandbox.path(), "declare-target", "--target", "5"}), 0);
  FOS_CHECK_EQ(run("fos_ctl", {"--store", sandbox.path(), "register-flow", "--flow", "3"}), 0);
  FOS_CHECK_EQ(run("fos_ctl", {"--store", sandbox.path(), "set-policy"}), 0);
  FOS_CHECK_EQ(run("fos_ctl", {"--store", sandbox.path(), "declare-target", "--target", "0"}), 1);
}

FOS_TEST(a_value_is_read_completely_or_refused) {
  FOS_CHECK_EQ(run("fos_ctl", {"declare-target", "--target", "5x"}), 2);
  FOS_CHECK_EQ(run("fos_ctl", {"declare-target", "--target", "-5"}), 2);
  FOS_CHECK_EQ(run("fos_ctl", {"declare-target", "--target", "5", "--caps", "warp-drive"}), 2);
  FOS_CHECK_EQ(run("fos_ctl", {"declare-target", "--target", "5", "--kind", "toaster"}), 2);
}

FOS_TEST(missing_evidence_is_allowed_by_a_flag) {
  FOS_CHECK_EQ(run("fos_ctl", {"set-policy", "--allow-missing-evidence"}), 0);
}

FOS_TEST(an_integrity_check_needs_a_store) {
  FOS_CHECK_EQ(run("fos_ctl", {"verify"}), 1);
}

FOS_TEST(a_port_is_never_cut_to_size) {
  // The address does not exist, so nothing is ever served here.
  FOS_CHECK_EQ(run("fos_schedd", {"--bind", "256.0.0.1", "--port", "70000"}), 2);
}

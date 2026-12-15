//===----------------------------------------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "lldb/Core/ConstraintRecorder.h"
#include "Plugins/Platform/MacOSX/PlatformMacOSX.h"
#include "Plugins/Platform/MacOSX/PlatformRemoteMacOSX.h"
#include "TestingSupport/SubsystemRAII.h"
#include "TestingSupport/TestUtilities.h"
#include "lldb/Core/Debugger.h"
#include "lldb/Core/DebuggerEvents.h"
#include "lldb/Host/FileSystem.h"
#include "lldb/Host/HostInfo.h"
#include "lldb/Target/Statistics.h"
#include "lldb/Utility/ConstraintError.h"
#include "lldb/Utility/Instrumentation.h"
#include "lldb/Utility/Listener.h"
#include "lldb/Utility/Policy.h"
#include "llvm/Testing/Support/Error.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"

using namespace lldb;
using namespace lldb_private;
using testing::HasSubstr;
using testing::Not;

static const constexpr std::chrono::seconds TIMEOUT(0);

static Constraint::OwnerSP MakeOwner(std::string kind, std::string name) {
  return std::make_shared<const Constraint::Owner>(
      Constraint::Owner{std::move(kind), std::move(name), FileSpec()});
}

static Constraint::ViolationSnapshot
MakeViolation(Constraint::Scope scope, Constraint::OwnerSP owner = {},
              Constraint constraint = Constraint::ControlProcess,
              llvm::StringRef chokepoint = "Process::Resume",
              std::string sb_entry = "SBProcess::Continue") {
  Constraint::ViolationSnapshot violation(constraint);
  violation.scope = scope;
  violation.site.chokepoint = chokepoint;
  violation.site.sb_entry = std::move(sb_entry);
  violation.caller.owner = std::move(owner);
  return violation;
}

TEST(ConstraintRecorderTest, CountsAndKeepsFirstSighting) {
  ConstraintRecorder recorder;
  Constraint::OwnerSP owner = MakeOwner("scripted frame provider", "Provider");

  EXPECT_TRUE(recorder.Record(
      MakeViolation(Constraint::Scope::ScriptedExtensionCall, owner),
      eConstraintEnforcementShadow));
  EXPECT_FALSE(
      recorder.Record(MakeViolation(Constraint::Scope::ScriptedExtensionCall,
                                    owner, Constraint::ControlProcess,
                                    "Process::Halt", "SBProcess::Stop"),
                      eConstraintEnforcementShadow));
  // An owner with the same kind and name is the same key, whichever object
  // carries it.
  EXPECT_FALSE(recorder.Record(
      MakeViolation(Constraint::Scope::ScriptedExtensionCall,
                    MakeOwner("scripted frame provider", "Provider")),
      eConstraintEnforcementShadow));

  std::vector<ConstraintRecorder::Entry> snapshot = recorder.GetSnapshot();
  ASSERT_EQ(snapshot.size(), 1u);
  EXPECT_EQ(snapshot[0].count, 3u);
  EXPECT_EQ(snapshot[0].chokepoint, "Process::Resume");
  EXPECT_EQ(snapshot[0].sb_entry, "SBProcess::Continue");
  EXPECT_EQ(snapshot[0].enforcement, eConstraintEnforcementShadow);
}

TEST(ConstraintRecorderTest, KeysReportingMode) {
  ConstraintRecorder recorder;
  Constraint::OwnerSP owner = MakeOwner("scripted hook", "hooks.MyHook");

  // The same violation recorded and refused are separate entries, so the
  // refusal shows in statistics on its own.
  EXPECT_TRUE(
      recorder.Record(MakeViolation(Constraint::Scope::ScriptedHookCall, owner),
                      eConstraintEnforcementShadow));
  EXPECT_TRUE(
      recorder.Record(MakeViolation(Constraint::Scope::ScriptedHookCall, owner),
                      eConstraintEnforcementError));
  EXPECT_FALSE(
      recorder.Record(MakeViolation(Constraint::Scope::ScriptedHookCall, owner),
                      eConstraintEnforcementError));

  std::vector<ConstraintRecorder::Entry> snapshot = recorder.GetSnapshot();
  ASSERT_EQ(snapshot.size(), 2u);
  EXPECT_EQ(snapshot[0].enforcement, eConstraintEnforcementShadow);
  EXPECT_EQ(snapshot[0].count, 1u);
  EXPECT_EQ(snapshot[1].enforcement, eConstraintEnforcementError);
  EXPECT_EQ(snapshot[1].count, 2u);
  llvm::json::Value value = snapshot[1].ToJSON();
  EXPECT_EQ(value.getAsObject()->getString("enforcement"), "error");
}

TEST(ConstraintRecorderTest, KeysConstraintsOwnersAndScopes) {
  ConstraintRecorder recorder;
  Constraint::OwnerSP a = MakeOwner("breakpoint callback", "a");
  Constraint::OwnerSP b = MakeOwner("breakpoint callback", "b");
  Constraint::OwnerSP a_summary = MakeOwner("summary provider", "a");

  EXPECT_TRUE(recorder.Record(MakeViolation(Constraint::Scope::PrivateState),
                              eConstraintEnforcementShadow));
  EXPECT_TRUE(
      recorder.Record(MakeViolation(Constraint::Scope::BreakpointCallback, a),
                      eConstraintEnforcementShadow));
  EXPECT_TRUE(
      recorder.Record(MakeViolation(Constraint::Scope::BreakpointCallback, b),
                      eConstraintEnforcementShadow));
  EXPECT_TRUE(recorder.Record(
      MakeViolation(Constraint::Scope::BreakpointCallback, a_summary),
      eConstraintEnforcementShadow));
  EXPECT_TRUE(recorder.Record(
      MakeViolation(Constraint::Scope::ScriptedExtensionCall, a),
      eConstraintEnforcementShadow));
  EXPECT_TRUE(recorder.Record(
      MakeViolation(Constraint::Scope::Base, {}, Constraint::RunLockHeld),
      eConstraintEnforcementShadow));
  EXPECT_TRUE(recorder.Record(
      MakeViolation(Constraint::Scope::Base, a, Constraint::RunLockHeld),
      eConstraintEnforcementShadow));
  EXPECT_FALSE(recorder.Record(MakeViolation(Constraint::Scope::PrivateState),
                               eConstraintEnforcementShadow));
  EXPECT_FALSE(
      recorder.Record(MakeViolation(Constraint::Scope::BreakpointCallback, a),
                      eConstraintEnforcementShadow));

  std::vector<ConstraintRecorder::Entry> snapshot = recorder.GetSnapshot();
  ASSERT_EQ(snapshot.size(), 7u);

  // Entries come in the order their keys were first seen.
  EXPECT_EQ(snapshot[0].scope, Constraint::Scope::PrivateState);
  EXPECT_EQ(snapshot[0].owner_kind, "");
  EXPECT_EQ(snapshot[0].owner_name, "");
  EXPECT_EQ(snapshot[0].constraint, Constraint::ControlProcess);
  EXPECT_EQ(snapshot[0].count, 2u);

  EXPECT_EQ(snapshot[1].scope, Constraint::Scope::BreakpointCallback);
  EXPECT_EQ(snapshot[1].owner_kind, "breakpoint callback");
  EXPECT_EQ(snapshot[1].owner_name, "a");
  EXPECT_EQ(snapshot[1].count, 2u);

  EXPECT_EQ(snapshot[2].owner_name, "b");
  EXPECT_EQ(snapshot[3].owner_kind, "summary provider");
  EXPECT_EQ(snapshot[4].scope, Constraint::Scope::ScriptedExtensionCall);

  EXPECT_EQ(snapshot[5].constraint, Constraint::RunLockHeld);
  EXPECT_EQ(snapshot[5].scope, Constraint::Scope::Base);
  EXPECT_EQ(snapshot[5].owner_name, "");

  EXPECT_EQ(snapshot[6].constraint, Constraint::RunLockHeld);
  EXPECT_EQ(snapshot[6].scope, Constraint::Scope::Base);
  EXPECT_EQ(snapshot[6].owner_name, "a");

  for (size_t i = 2; i < snapshot.size(); ++i)
    EXPECT_EQ(snapshot[i].count, 1u);
}

TEST(ConstraintRecorderTest, SnapshotContents) {
  ConstraintRecorder recorder;
  EXPECT_TRUE(recorder.GetSnapshot().empty());

  recorder.Record(MakeViolation(Constraint::Scope::BreakpointCallback,
                                MakeOwner("breakpoint callback", "on_stop")),
                  eConstraintEnforcementShadow);
  recorder.Record(MakeViolation(Constraint::Scope::Base, {},
                                Constraint::RunLockHeld,
                                "Process::ResumeSynchronous", ""),
                  eConstraintEnforcementShadow);

  std::vector<ConstraintRecorder::Entry> snapshot = recorder.GetSnapshot();
  ASSERT_EQ(snapshot.size(), 2u);

  const ConstraintRecorder::Entry &callback = snapshot[0];
  EXPECT_EQ(callback.constraint, Constraint::ControlProcess);
  EXPECT_EQ(callback.scope, Constraint::Scope::BreakpointCallback);
  EXPECT_EQ(callback.owner_kind, "breakpoint callback");
  EXPECT_EQ(callback.owner_name, "on_stop");
  EXPECT_EQ(callback.chokepoint, "Process::Resume");
  EXPECT_EQ(callback.sb_entry, "SBProcess::Continue");
  EXPECT_EQ(callback.count, 1u);

  llvm::json::Value value = callback.ToJSON();
  const llvm::json::Object *object = value.getAsObject();
  ASSERT_NE(object, nullptr);
  EXPECT_EQ(object->getString("constraint"), "control-process");
  EXPECT_EQ(object->getString("family"), "process-state-change");
  EXPECT_EQ(object->getString("scope"), "breakpoint-callback");
  EXPECT_EQ(object->getString("owner_kind"), "breakpoint callback");
  EXPECT_EQ(object->getString("owner_name"), "on_stop");
  // The chokepoint only means something to LLDB developers.
#ifndef NDEBUG
  EXPECT_EQ(object->getString("chokepoint"), "Process::Resume");
#else
  EXPECT_EQ(object->get("chokepoint"), nullptr);
#endif
  EXPECT_EQ(object->getString("sb_entry"), "SBProcess::Continue");
  EXPECT_EQ(object->getString("enforcement"), "shadow");
  EXPECT_EQ(object->getInteger("count"), 1);

  value = snapshot[1].ToJSON();
  object = value.getAsObject();
  ASSERT_NE(object, nullptr);
  EXPECT_EQ(object->getString("constraint"), "run-lock-held");
  EXPECT_EQ(object->getString("scope"), "base");
  EXPECT_EQ(object->getString("owner_kind"), "");
  EXPECT_EQ(object->getString("sb_entry"), "");
}

TEST(ConstraintRecorderTest, OwnerFile) {
  ConstraintRecorder recorder;
  recorder.Record(
      MakeViolation(Constraint::Scope::ScriptedExtensionCall,
                    std::make_shared<const Constraint::Owner>(Constraint::Owner{
                        "frame provider", "providers.MyProvider",
                        FileSpec("/tmp/providers.py")})),
      eConstraintEnforcementShadow);
  recorder.Record(
      MakeViolation(Constraint::Scope::BreakpointCallback,
                    MakeOwner("breakpoint callback", "callbacks.on_stop")),
      eConstraintEnforcementShadow);

  std::vector<ConstraintRecorder::Entry> snapshot = recorder.GetSnapshot();
  ASSERT_EQ(snapshot.size(), 2u);
  EXPECT_EQ(snapshot[0].owner_file, "/tmp/providers.py");
  llvm::json::Value value = snapshot[0].ToJSON();
  EXPECT_EQ(value.getAsObject()->getString("owner_file"), "/tmp/providers.py");
  // A file that wasn't known when the violation was recorded is left out.
  value = snapshot[1].ToJSON();
  EXPECT_EQ(value.getAsObject()->get("owner_file"), nullptr);
}

TEST(ConstraintRecorderTest, OwnerMethod) {
  ConstraintRecorder recorder;
  Constraint::OwnerSP hook = MakeOwner("scripted hook", "hooks.MyHook");
  Constraint::ViolationSnapshot violation =
      MakeViolation(Constraint::Scope::ScriptedHookCall, hook);
  violation.caller.method = "handle_stop";
  EXPECT_TRUE(recorder.Record(violation, eConstraintEnforcementShadow));
  // Another method of the same class is the same key, and the entry keeps the
  // method it was first seen in.
  violation.caller.method = "handle_module_loaded";
  EXPECT_FALSE(recorder.Record(violation, eConstraintEnforcementShadow));
  recorder.Record(
      MakeViolation(Constraint::Scope::BreakpointCallback,
                    MakeOwner("breakpoint callback", "callbacks.on_stop")),
      eConstraintEnforcementShadow);

  std::vector<ConstraintRecorder::Entry> snapshot = recorder.GetSnapshot();
  ASSERT_EQ(snapshot.size(), 2u);
  EXPECT_EQ(snapshot[0].owner_method, "handle_stop");
  EXPECT_EQ(snapshot[0].count, 2u);
  llvm::json::Value value = snapshot[0].ToJSON();
  EXPECT_EQ(value.getAsObject()->getString("owner_method"), "handle_stop");
  // A function has no method, so the entry leaves it out.
  value = snapshot[1].ToJSON();
  EXPECT_EQ(value.getAsObject()->get("owner_method"), nullptr);
}

TEST(ConstraintRecorderTest, QualifiedFunctionName) {
  using instrumentation::GetQualifiedFunctionName;
  EXPECT_EQ(
      GetQualifiedFunctionName("lldb::SBError lldb::SBProcess::Continue()"),
      "SBProcess::Continue");
  EXPECT_EQ(GetQualifiedFunctionName("const char *lldb::SBValue::GetSummary()"),
            "SBValue::GetSummary");
  EXPECT_EQ(GetQualifiedFunctionName("lldb::SBValue &lldb::SBValue::operator=("
                                     "const lldb::SBValue &)"),
            "SBValue::operator=");
  EXPECT_EQ(
      GetQualifiedFunctionName("bool lldb::SBValue::operator bool() const"),
      "SBValue::operator bool");
  EXPECT_EQ(GetQualifiedFunctionName(
                "class lldb::SBError __cdecl lldb::SBProcess::Continue(void)"),
            "SBProcess::Continue");
}

TEST(ConstraintRecorderTest, CurrentAPIMethodIsInnermost) {
  EXPECT_EQ(instrumentation::GetCurrentAPIMethod(), "");
  {
    instrumentation::Instrumenter outer(
        "lldb::SBValue lldb::SBFrame::FindVariable(const char *)");
    EXPECT_EQ(instrumentation::GetCurrentAPIMethod(), "SBFrame::FindVariable");
    {
      instrumentation::Instrumenter inner(
          "lldb::SBError lldb::SBProcess::Continue()");
      EXPECT_EQ(instrumentation::GetCurrentAPIMethod(), "SBProcess::Continue");
    }
    EXPECT_EQ(instrumentation::GetCurrentAPIMethod(), "SBFrame::FindVariable");
  }
  EXPECT_EQ(instrumentation::GetCurrentAPIMethod(), "");
}

namespace {
class ConstraintEnforcementTest : public ::testing::Test {
public:
  void SetUp() override {
    FileSystem::Initialize();
    HostInfo::Initialize();
    PlatformMacOSX::Initialize();
    std::call_once(TestUtilities::g_debugger_initialize_flag,
                   []() { Debugger::Initialize(nullptr); });
    ArchSpec arch("x86_64-apple-macosx-");
    Platform::SetHostPlatform(
        PlatformRemoteMacOSX::CreateInstance(true, &arch));
    m_debugger_sp = Debugger::CreateInstance();
  }

  void TearDown() override {
    Debugger::Destroy(m_debugger_sp);
    PlatformMacOSX::Terminate();
    HostInfo::Terminate();
    FileSystem::Terminate();
  }

  Debugger &GetDebugger() { return *m_debugger_sp; }

  llvm::Error Set(llvm::StringRef setting, llvm::StringRef value) {
    return m_debugger_sp
        ->SetPropertyValue(nullptr, eVarSetOperationAssign, setting, value)
        .ToError();
  }

  llvm::Error SetOverrides(llvm::StringRef value) {
    if (llvm::Error error =
            m_debugger_sp
                ->SetPropertyValue(nullptr, eVarSetOperationClear,
                                   "constraint-enforcement-overrides", "")
                .ToError())
      return error;
    return Set("constraint-enforcement-overrides", value);
  }

  ConstraintEnforcement GetMode(Constraint constraint) {
    return m_debugger_sp->GetConstraintEnforcement(constraint);
  }

  std::vector<ConstraintRecorder::Entry> GetSnapshot() {
    return m_debugger_sp->GetConstraintRecorder().GetSnapshot();
  }

  ListenerSP ListenForWarnings() {
    ListenerSP listener_sp = Listener::MakeListener("constraint-warnings");
    listener_sp->StartListeningForEvents(&m_debugger_sp->GetBroadcaster(),
                                         lldb::eBroadcastBitWarning);
    return listener_sp;
  }

  ListenerSP ListenForErrors() {
    ListenerSP listener_sp = Listener::MakeListener("constraint-errors");
    listener_sp->StartListeningForEvents(&m_debugger_sp->GetBroadcaster(),
                                         lldb::eBroadcastBitError);
    return listener_sp;
  }

private:
  DebuggerSP m_debugger_sp;
};
} // namespace

TEST_F(ConstraintEnforcementTest, ModeResolution) {
  const ConstraintEnforcement build_default =
      GetMode(Constraint::ControlProcess);
  EXPECT_NE(build_default, eConstraintEnforcementDefault);
  EXPECT_EQ(GetMode(Constraint::RunAllThreads), build_default);

  ASSERT_THAT_ERROR(Set("constraint-enforcement", "shadow"), llvm::Succeeded());
  EXPECT_EQ(GetMode(Constraint::ControlProcess), eConstraintEnforcementShadow);
  EXPECT_EQ(GetMode(Constraint::RunAllThreads), eConstraintEnforcementShadow);

  ASSERT_THAT_ERROR(SetOverrides("control-process=error"), llvm::Succeeded());
  EXPECT_EQ(GetMode(Constraint::ControlProcess), eConstraintEnforcementError);
  EXPECT_EQ(GetMode(Constraint::RunAllThreads), eConstraintEnforcementShadow);

  // An override of 'default' defers to constraint-enforcement.
  ASSERT_THAT_ERROR(SetOverrides("control-process=default"), llvm::Succeeded());
  EXPECT_EQ(GetMode(Constraint::ControlProcess), eConstraintEnforcementShadow);

  // constraint-enforcement 'default' defers to the build's default, and
  // overrides still take precedence over it.
  ASSERT_THAT_ERROR(Set("constraint-enforcement", "default"),
                    llvm::Succeeded());
  ASSERT_THAT_ERROR(SetOverrides("run-all-threads=warn try-all-threads=off"),
                    llvm::Succeeded());
  EXPECT_EQ(GetMode(Constraint::ControlProcess), build_default);
  EXPECT_EQ(GetMode(Constraint::RunAllThreads), eConstraintEnforcementWarn);
  EXPECT_EQ(GetMode(Constraint::TryAllThreads), eConstraintEnforcementOff);

  EXPECT_THAT_ERROR(Set("constraint-enforcement", "loud"), llvm::Failed());
  EXPECT_THAT_ERROR(
      Set("constraint-enforcement-overrides", "control-process=loud"),
      llvm::Failed());
}

TEST_F(ConstraintEnforcementTest, FamilyOverrides) {
  ASSERT_THAT_ERROR(Set("constraint-enforcement", "shadow"), llvm::Succeeded());

  // A family's override covers every constraint in the family.
  ASSERT_THAT_ERROR(SetOverrides("process-state-change=warn"),
                    llvm::Succeeded());
  for (Constraint constraint :
       {Constraint::ControlProcess, Constraint::RunAllThreads,
        Constraint::TryAllThreads, Constraint::JITExpressions,
        Constraint::RunLockHeld})
    EXPECT_EQ(GetMode(constraint), eConstraintEnforcementWarn);

  // A constraint's override wins over its family's.
  ASSERT_THAT_ERROR(
      SetOverrides("process-state-change=warn control-process=error"),
      llvm::Succeeded());
  EXPECT_EQ(GetMode(Constraint::ControlProcess), eConstraintEnforcementError);
  EXPECT_EQ(GetMode(Constraint::JITExpressions), eConstraintEnforcementWarn);

  // A constraint's 'default' defers to its family's override, and a family's
  // 'default' to constraint-enforcement.
  ASSERT_THAT_ERROR(
      SetOverrides("process-state-change=error control-process=default"),
      llvm::Succeeded());
  EXPECT_EQ(GetMode(Constraint::ControlProcess), eConstraintEnforcementError);
  ASSERT_THAT_ERROR(SetOverrides("process-state-change=default"),
                    llvm::Succeeded());
  EXPECT_EQ(GetMode(Constraint::ControlProcess), eConstraintEnforcementShadow);

  // Another family's override, or a name that is neither a constraint nor a
  // family, doesn't apply.
  ASSERT_THAT_ERROR(
      SetOverrides("extension-reentry=error no-such-family=error"),
      llvm::Succeeded());
  EXPECT_EQ(GetMode(Constraint::ControlProcess), eConstraintEnforcementShadow);

  // Chokepoints follow a family's override too.
  ASSERT_THAT_ERROR(SetOverrides("process-state-change=error"),
                    llvm::Succeeded());
  PolicyStack::Guard guard = PolicyStack::Get().PushObservedScope(
      Constraint::Scope::BreakpointCallback,
      MakeOwner("breakpoint callback", "on_stop"));
  EXPECT_THAT_ERROR(GetDebugger().CheckConstraint(Constraint::ControlProcess,
                                                  "Process::Resume"),
                    llvm::Failed());
}

TEST_F(ConstraintEnforcementTest, NothingAppliedIsNotRecorded) {
  ASSERT_THAT_ERROR(Set("constraint-enforcement", "error"), llvm::Succeeded());
  // An observed scope that applies nothing by itself.
  PolicyStack::Guard guard =
      PolicyStack::Get().PushObservedScope(Constraint::Scope::HandlingStop);
  EXPECT_THAT_ERROR(GetDebugger().CheckConstraint(Constraint::ControlProcess,
                                                  "Process::Resume"),
                    llvm::Succeeded());
  EXPECT_TRUE(GetSnapshot().empty());
}

TEST_F(ConstraintEnforcementTest, OffRecordsNothing) {
  ASSERT_THAT_ERROR(Set("constraint-enforcement", "off"), llvm::Succeeded());
  PolicyStack::Guard guard = PolicyStack::Get().PushObservedScope(
      Constraint::Scope::BreakpointCallback,
      MakeOwner("breakpoint callback", "f"));
  EXPECT_THAT_ERROR(GetDebugger().CheckConstraint(Constraint::ControlProcess,
                                                  "Process::Resume"),
                    llvm::Succeeded());
  EXPECT_THAT_ERROR(
      GetDebugger().CheckConstraint(Constraint::RunLockHeld, "Process::Resume"),
      llvm::Succeeded());
  EXPECT_TRUE(GetSnapshot().empty());
}

TEST_F(ConstraintEnforcementTest, ShadowRecordsSilently) {
  ASSERT_THAT_ERROR(Set("constraint-enforcement", "shadow"), llvm::Succeeded());
  ListenerSP listener_sp = ListenForWarnings();
  {
    PolicyStack::Guard stop =
        PolicyStack::Get().PushObservedScope(Constraint::Scope::HandlingStop);
    PolicyStack::Guard callback = PolicyStack::Get().PushObservedScope(
        Constraint::Scope::BreakpointCallback,
        MakeOwner("breakpoint callback", "on_stop"));
    instrumentation::Instrumenter instr(
        "lldb::SBError lldb::SBProcess::Continue()");
    EXPECT_THAT_ERROR(GetDebugger().CheckConstraint(Constraint::ControlProcess,
                                                    "Process::Resume"),
                      llvm::Succeeded());
  }

  EventSP event_sp;
  EXPECT_FALSE(listener_sp->GetEvent(event_sp, TIMEOUT));

  std::vector<ConstraintRecorder::Entry> snapshot = GetSnapshot();
  ASSERT_EQ(snapshot.size(), 1u);
  EXPECT_EQ(snapshot[0].constraint, Constraint::ControlProcess);
  EXPECT_EQ(snapshot[0].scope, Constraint::Scope::BreakpointCallback);
  EXPECT_EQ(snapshot[0].owner_kind, "breakpoint callback");
  EXPECT_EQ(snapshot[0].owner_name, "on_stop");
  EXPECT_EQ(snapshot[0].chokepoint, "Process::Resume");
  EXPECT_EQ(snapshot[0].sb_entry, "SBProcess::Continue");
  EXPECT_EQ(snapshot[0].enforcement, eConstraintEnforcementShadow);
  EXPECT_EQ(snapshot[0].count, 1u);
}

TEST_F(ConstraintEnforcementTest, WarnOncePerConstraintScopeAndOwner) {
  ASSERT_THAT_ERROR(Set("constraint-enforcement", "warn"), llvm::Succeeded());
  ListenerSP listener_sp = ListenForWarnings();
  auto check = [&](llvm::StringRef owner_name) {
    PolicyStack::Guard guard = PolicyStack::Get().PushObservedScope(
        Constraint::Scope::BreakpointCallback,
        MakeOwner("breakpoint callback", owner_name.str()));
    EXPECT_THAT_ERROR(GetDebugger().CheckConstraint(Constraint::ControlProcess,
                                                    "Process::Resume"),
                      llvm::Succeeded());
  };

  check("f");
  check("f");
  EventSP event_sp;
  ASSERT_TRUE(listener_sp->GetEvent(event_sp, TIMEOUT));
  const DiagnosticEventData *data =
      DiagnosticEventData::GetEventDataFromEvent(event_sp.get());
  ASSERT_NE(data, nullptr);
  EXPECT_THAT(data->GetMessage(), HasSubstr("control-process"));
  EXPECT_THAT(data->GetMessage(), HasSubstr("'f'"));
  EXPECT_FALSE(listener_sp->GetEvent(event_sp, TIMEOUT));

  check("g");
  EXPECT_TRUE(listener_sp->GetEvent(event_sp, TIMEOUT));
  EXPECT_FALSE(listener_sp->GetEvent(event_sp, TIMEOUT));

  std::vector<ConstraintRecorder::Entry> snapshot = GetSnapshot();
  ASSERT_EQ(snapshot.size(), 2u);
  EXPECT_EQ(snapshot[0].count, 2u);
  EXPECT_EQ(snapshot[1].count, 1u);
}

/// The message and the detailed message of \p error, a ConstraintError.
static std::pair<std::string, std::string>
GetConstraintErrorMessages(llvm::Error error) {
  std::pair<std::string, std::string> messages;
  llvm::handleAllErrors(std::move(error), [&](const ConstraintError &e) {
    messages = {e.message(), e.GetDetailedMessage().str()};
  });
  return messages;
}

TEST_F(ConstraintEnforcementTest, ErrorRefusesWithExplanation) {
  ASSERT_THAT_ERROR(Set("constraint-enforcement", "error"), llvm::Succeeded());
  ListenerSP listener_sp = ListenForErrors();
  {
    PolicyStack::Guard guard = PolicyStack::Get().PushObservedScope(
        Constraint::Scope::BreakpointCallback,
        MakeOwner("breakpoint callback", "on_stop"));
    instrumentation::Instrumenter instr(
        "lldb::SBError lldb::SBProcess::Continue()");
    llvm::Error error = GetDebugger().CheckConstraint(
        Constraint::ControlProcess, "Process::Resume");
    ASSERT_TRUE(bool(error));
    auto [message, detailed] = GetConstraintErrorMessages(std::move(error));
    // User code that LLDB called can drop the error, so the explanation is
    // reported, and the error only names what was refused.
    EXPECT_EQ(message, "SBProcess::Continue() was refused by the "
                       "control-process constraint");
    EventSP event_sp;
    ASSERT_TRUE(listener_sp->GetEvent(event_sp, TIMEOUT));
    const DiagnosticEventData *data =
        DiagnosticEventData::GetEventDataFromEvent(event_sp.get());
    ASSERT_NE(data, nullptr);
    EXPECT_EQ(data->GetMessage(), detailed);
    EXPECT_THAT(detailed, HasSubstr("SBProcess::Continue() is not permitted"));
    EXPECT_THAT(detailed,
                HasSubstr(Constraint::ControlProcess.GetInfo().explanation));
    EXPECT_THAT(
        detailed,
        HasSubstr("constraint: process-state-change > control-process"));
    EXPECT_THAT(detailed, HasSubstr("breakpoint callback 'on_stop'"));
    EXPECT_THAT(detailed, HasSubstr(Constraint::ControlProcess.GetFix(
                              Constraint::Scope::BreakpointCallback)));
  }

  // Without an SB method on the stack, the chokepoint is named instead.
  // Without an owner, the caller asked for the operation itself, so the error
  // carries the explanation and nothing is reported.
  llvm::Error error =
      GetDebugger().CheckConstraint(Constraint::RunLockHeld, "Process::Resume");
  ASSERT_TRUE(bool(error));
  auto [message, detailed] = GetConstraintErrorMessages(std::move(error));
  EXPECT_EQ(message, detailed);
  EXPECT_THAT(message, HasSubstr("Process::Resume() is not permitted"));
  EXPECT_THAT(message,
              HasSubstr(Constraint::RunLockHeld.GetInfo().explanation));
  EXPECT_THAT(message,
              HasSubstr("constraint: process-state-change > run-lock-held"));
  EXPECT_THAT(message, HasSubstr(Constraint::RunLockHeld.GetInfo().fix));
  EXPECT_THAT(message, Not(HasSubstr("owner:")));
  EventSP event_sp;
  EXPECT_FALSE(listener_sp->GetEvent(event_sp, TIMEOUT));

  std::vector<ConstraintRecorder::Entry> snapshot = GetSnapshot();
  ASSERT_EQ(snapshot.size(), 2u);
  EXPECT_EQ(snapshot[0].enforcement, eConstraintEnforcementError);
  EXPECT_EQ(snapshot[1].constraint, Constraint::RunLockHeld);
  EXPECT_EQ(snapshot[1].scope, Constraint::Scope::Base);
}

TEST_F(ConstraintEnforcementTest, RefusalNamesTheOwnerMethod) {
  ASSERT_THAT_ERROR(Set("constraint-enforcement", "error"), llvm::Succeeded());
  PolicyStack::Guard guard = PolicyStack::Get().PushScriptedExtensionCall(
      MakeOwner("scripted hook", "hooks.MyHook"),
      Constraint::Scope::ScriptedExtensionCall, "handle_stop");
  llvm::Error error = GetDebugger().CheckConstraint(Constraint::ControlProcess,
                                                    "Process::Resume");
  ASSERT_TRUE(bool(error));
  auto [message, detailed] = GetConstraintErrorMessages(std::move(error));
  EXPECT_THAT(detailed, HasSubstr("owner:      scripted hook 'hooks.MyHook' in "
                                  "handle_stop"));

  std::vector<ConstraintRecorder::Entry> snapshot = GetSnapshot();
  ASSERT_EQ(snapshot.size(), 1u);
  EXPECT_EQ(snapshot[0].owner_method, "handle_stop");
}

TEST_F(ConstraintEnforcementTest, ByThreadStateIsCheckedInEveryScope) {
  ASSERT_THAT_ERROR(Set("constraint-enforcement", "shadow"), llvm::Succeeded());
  // No scope applies run-lock-held, so the chokepoint's call is a violation
  // even where nothing applies, and names the owner of the current policy.
  ASSERT_FALSE(
      PolicyStack::Get().Current().AppliesConstraint(Constraint::RunLockHeld));
  EXPECT_THAT_ERROR(
      GetDebugger().CheckConstraint(Constraint::RunLockHeld, "Process::Resume"),
      llvm::Succeeded());
  {
    PolicyStack::Guard stop =
        PolicyStack::Get().PushObservedScope(Constraint::Scope::HandlingStop);
    PolicyStack::Guard hook = PolicyStack::Get().PushScriptedExtensionCall(
        MakeOwner("scripted hook", "hooks.MyHook"),
        Constraint::Scope::ScriptedHookCall, "handle_stop");
    EXPECT_THAT_ERROR(GetDebugger().CheckConstraint(Constraint::RunLockHeld,
                                                    "Process::Resume"),
                      llvm::Succeeded());
  }

  std::vector<ConstraintRecorder::Entry> snapshot = GetSnapshot();
  ASSERT_EQ(snapshot.size(), 2u);
  for (const ConstraintRecorder::Entry &entry : snapshot) {
    EXPECT_EQ(entry.constraint, Constraint::RunLockHeld);
    EXPECT_EQ(entry.scope, Constraint::Scope::Base);
  }
  EXPECT_EQ(snapshot[0].owner_name, "");
  EXPECT_EQ(snapshot[1].owner_name, "hooks.MyHook");
  EXPECT_EQ(snapshot[1].owner_method, "handle_stop");

  // It has its own reporting mode, so it can refuse while control-process
  // only records.
  ASSERT_THAT_ERROR(SetOverrides("run-lock-held=error"), llvm::Succeeded());
  EXPECT_EQ(GetMode(Constraint::RunLockHeld), eConstraintEnforcementError);
  EXPECT_EQ(GetMode(Constraint::ControlProcess), eConstraintEnforcementShadow);
  EXPECT_THAT_ERROR(
      GetDebugger().CheckConstraint(Constraint::RunLockHeld, "Process::Resume"),
      llvm::Failed());
}

TEST_F(ConstraintEnforcementTest, ByObjectOnlyCountsForTheScopesObject) {
  ASSERT_THAT_ERROR(Set("constraint-enforcement", "error"), llvm::Succeeded());
  int given = 0, created = 0;
  PolicyStack::Guard guard = PolicyStack::Get().PushObservedScope(
      Constraint::Scope::ModuleAddedToTargetCall,
      MakeOwner("script module", "my_module"), "__lldb_module_added_to_target",
      &given);

  // Selecting a target the script created goes ahead, and isn't recorded.
  EXPECT_THAT_ERROR(
      GetDebugger().CheckConstraint(Constraint::ChangeSelection,
                                    "TargetList::SetSelectedTarget", &created),
      llvm::Succeeded());
  EXPECT_TRUE(GetSnapshot().empty());

  // Selecting the target it was given is refused.
  llvm::Error error = GetDebugger().CheckConstraint(
      Constraint::ChangeSelection, "TargetList::SetSelectedTarget", &given);
  ASSERT_TRUE(bool(error));
  auto [message, detailed] = GetConstraintErrorMessages(std::move(error));
  EXPECT_THAT(detailed,
              HasSubstr("constraint: boundary-crossing > change-selection"));
  EXPECT_THAT(detailed, HasSubstr("script module 'my_module' in "
                                  "__lldb_module_added_to_target"));
  EXPECT_THAT(detailed, HasSubstr(Constraint::ChangeSelection.GetFix(
                            Constraint::Scope::ModuleAddedToTargetCall)));

  std::vector<ConstraintRecorder::Entry> snapshot = GetSnapshot();
  ASSERT_EQ(snapshot.size(), 1u);
  EXPECT_EQ(snapshot[0].constraint, Constraint::ChangeSelection);
  EXPECT_EQ(snapshot[0].scope, Constraint::Scope::ModuleAddedToTargetCall);
  EXPECT_EQ(snapshot[0].owner_name, "my_module");
  EXPECT_EQ(snapshot[0].owner_method, "__lldb_module_added_to_target");
  EXPECT_EQ(snapshot[0].chokepoint, "TargetList::SetSelectedTarget");
}

TEST_F(ConstraintEnforcementTest, ModuleInitCallAppliesToEveryObject) {
  ASSERT_THAT_ERROR(Set("constraint-enforcement", "shadow"), llvm::Succeeded());
  int target = 0;
  PolicyStack::Guard guard = PolicyStack::Get().PushObservedScope(
      Constraint::Scope::ModuleInitCall,
      MakeOwner("script module", "my_module"), "__lldb_init_module");
  EXPECT_THAT_ERROR(
      GetDebugger().CheckConstraint(Constraint::ChangeSelection,
                                    "TargetList::SetSelectedTarget", &target),
      llvm::Succeeded());
  EXPECT_THAT_ERROR(
      GetDebugger().CheckConstraint(Constraint::AccessTarget,
                                    "TargetList::GetSelectedTarget"),
      llvm::Succeeded());
  EXPECT_THAT_ERROR(GetDebugger().CheckConstraint(Constraint::AddToTarget,
                                                  "Target::CreateStopHook"),
                    llvm::Succeeded());
  // __lldb_init_module may delete targets: its scope doesn't apply
  // destroy-owner.
  EXPECT_THAT_ERROR(GetDebugger().CheckConstraint(Constraint::DestroyOwner,
                                                  "TargetList::DeleteTarget",
                                                  &target),
                    llvm::Succeeded());

  std::vector<ConstraintRecorder::Entry> snapshot = GetSnapshot();
  ASSERT_EQ(snapshot.size(), 3u);
  EXPECT_EQ(snapshot[0].constraint, Constraint::ChangeSelection);
  EXPECT_EQ(snapshot[1].constraint, Constraint::AccessTarget);
  EXPECT_EQ(snapshot[2].constraint, Constraint::AddToTarget);
  for (const ConstraintRecorder::Entry &entry : snapshot) {
    EXPECT_EQ(entry.scope, Constraint::Scope::ModuleInitCall);
    EXPECT_EQ(entry.owner_method, "__lldb_init_module");
  }
}

TEST_F(ConstraintEnforcementTest, ExistingConstraintsAreOnlyRecorded) {
  ASSERT_THAT_ERROR(Set("constraint-enforcement", "error"), llvm::Succeeded());
  ListenerSP listener_sp = ListenForWarnings();
  PolicyStack::Guard guard = PolicyStack::Get().PushObservedScope(
      Constraint::Scope::ScriptedExtensionCall,
      MakeOwner("scripted frame provider", "Provider"));
  ASSERT_TRUE(Constraint::RunAllThreads.GetInfo().existing);
  EXPECT_THAT_ERROR(GetDebugger().CheckConstraint(Constraint::RunAllThreads,
                                                  "Process::RunThreadPlan"),
                    llvm::Succeeded());

  ASSERT_THAT_ERROR(Set("constraint-enforcement", "warn"), llvm::Succeeded());
  EXPECT_THAT_ERROR(GetDebugger().CheckConstraint(Constraint::RunAllThreads,
                                                  "Process::RunThreadPlan"),
                    llvm::Succeeded());
  EventSP event_sp;
  EXPECT_FALSE(listener_sp->GetEvent(event_sp, TIMEOUT));

  // Each mode it was checked under is its own entry.
  std::vector<ConstraintRecorder::Entry> snapshot = GetSnapshot();
  ASSERT_EQ(snapshot.size(), 2u);
  for (const ConstraintRecorder::Entry &entry : snapshot) {
    EXPECT_EQ(entry.constraint, Constraint::RunAllThreads);
    EXPECT_EQ(entry.scope, Constraint::Scope::ScriptedExtensionCall);
    EXPECT_EQ(entry.count, 1u);
  }
  EXPECT_EQ(snapshot[0].enforcement, eConstraintEnforcementError);
  EXPECT_EQ(snapshot[1].enforcement, eConstraintEnforcementWarn);
}

TEST_F(ConstraintEnforcementTest, Diagnostics) {
  ASSERT_THAT_ERROR(Set("constraint-enforcement", "shadow"), llvm::Succeeded());
  {
    PolicyStack::Guard guard = PolicyStack::Get().PushScriptedExtensionCall(
        std::make_shared<const Constraint::Owner>(
            Constraint::Owner{"frame provider", "providers.MyProvider",
                              FileSpec("/tmp/providers.py")}));
    EXPECT_THAT_ERROR(GetDebugger().CheckConstraint(Constraint::ControlProcess,
                                                    "Process::Resume"),
                      llvm::Succeeded());
  }

  llvm::Expected<llvm::json::Value> value =
      llvm::json::parse(GetDebugger().GetConstraintDiagnostics());
  ASSERT_THAT_EXPECTED(value, llvm::Succeeded());
  const llvm::json::Array *entries = value->getAsArray();
  ASSERT_NE(entries, nullptr);
  ASSERT_EQ(entries->size(), 1u);
  const llvm::json::Object *entry = (*entries)[0].getAsObject();
  ASSERT_NE(entry, nullptr);
  EXPECT_EQ(entry->getString("owner_name"), "providers.MyProvider");
  EXPECT_EQ(entry->getString("owner_file"), "/tmp/providers.py");
  EXPECT_EQ(entry->getString("scope"), "scripted-extension-call");
}

TEST_F(ConstraintEnforcementTest, Statistics) {
  StatisticsOptions options;
  llvm::json::Value stats = nullptr;
  auto get_constraints = [&]() -> const llvm::json::Array * {
    stats = DebuggerStats::ReportStatistics(GetDebugger(), nullptr, options);
    const llvm::json::Object *object = stats.getAsObject();
    return object ? object->getArray("constraints") : nullptr;
  };

  ASSERT_THAT_ERROR(Set("constraint-enforcement", "shadow"), llvm::Succeeded());
  EXPECT_EQ(get_constraints(), nullptr);

  {
    PolicyStack::Guard guard = PolicyStack::Get().PushObservedScope(
        Constraint::Scope::BreakpointCallback,
        MakeOwner("breakpoint callback", "on_stop"));
    EXPECT_THAT_ERROR(GetDebugger().CheckConstraint(Constraint::ControlProcess,
                                                    "Process::Resume"),
                      llvm::Succeeded());
  }
  const llvm::json::Array *constraints = get_constraints();
  ASSERT_NE(constraints, nullptr);
  ASSERT_EQ(constraints->size(), 1u);
  const llvm::json::Object *entry = (*constraints)[0].getAsObject();
  ASSERT_NE(entry, nullptr);
  EXPECT_EQ(entry->getString("constraint"), "control-process");
  EXPECT_EQ(entry->getString("family"), "process-state-change");
  EXPECT_EQ(entry->getString("owner_name"), "on_stop");
  EXPECT_EQ(entry->getInteger("count"), 1);

  ASSERT_THAT_ERROR(Set("constraint-enforcement", "off"), llvm::Succeeded());
  EXPECT_EQ(get_constraints(), nullptr);
}

//===----------------------------------------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "lldb/Utility/Constraint.h"
#include "gtest/gtest.h"

#include <initializer_list>

using namespace lldb_private;

static Constraint::Set MakeSet(std::initializer_list<Constraint> constraints) {
  Constraint::Set set;
  for (Constraint constraint : constraints)
    set.set(constraint.GetIndex());
  return set;
}

TEST(ConstraintTest, Info) {
  const Constraint::Info &control = Constraint::ControlProcess.GetInfo();
  EXPECT_EQ(control.name, "control-process");
  EXPECT_EQ(control.family, Constraint::Family::ProcessStateChange);
  EXPECT_EQ(control.kind, Constraint::Kind::ByContext);
  EXPECT_FALSE(control.existing);
  EXPECT_FALSE(control.explanation.empty());
  EXPECT_EQ(control.fix,
            "return, and let the user or a command resume the process");

  EXPECT_TRUE(Constraint::RunAllThreads.GetInfo().existing);
  EXPECT_TRUE(Constraint::TryAllThreads.GetInfo().existing);

  EXPECT_EQ(Constraint::RunLockHeld.GetInfo().family,
            Constraint::Family::ProcessStateChange);

  for (Constraint by_object :
       {Constraint::DestroyOwner, Constraint::ChangeSelection})
    EXPECT_EQ(by_object.GetInfo().kind, Constraint::Kind::ByObject);
  EXPECT_EQ(Constraint::ExceedNestingLimit.GetInfo().kind,
            Constraint::Kind::ByDepth);
  EXPECT_EQ(Constraint::RunLockHeld.GetInfo().kind,
            Constraint::Kind::ByThreadState);
  for (Constraint by_context :
       {Constraint::RunAllThreads, Constraint::TryAllThreads,
        Constraint::JITExpressions, Constraint::AccessTarget,
        Constraint::AddToTarget, Constraint::PromptUser})
    EXPECT_EQ(by_context.GetInfo().kind, Constraint::Kind::ByContext);

  for (size_t i = 0; i < Constraint::kNumConstraints; ++i) {
    const Constraint::Info &info =
        Constraint(static_cast<Constraint::ID>(i)).GetInfo();
    EXPECT_FALSE(info.explanation.empty()) << info.name.str();
    EXPECT_FALSE(info.fix.empty()) << info.name.str();
  }
}

TEST(ConstraintTest, NameRoundTrip) {
  EXPECT_EQ(Constraint::kNumConstraints, 11u);
  for (size_t i = 0; i < Constraint::kNumConstraints; ++i) {
    Constraint constraint = Constraint(static_cast<Constraint::ID>(i));
    EXPECT_EQ(Constraint::FromName(constraint.GetName()), constraint);
  }
  EXPECT_EQ(Constraint::FromName("control-process"),
            Constraint::ControlProcess);
  EXPECT_EQ(Constraint::FromName("run-lock-held"), Constraint::RunLockHeld);
  EXPECT_EQ(Constraint::FromName("exceed-nesting-limit"),
            Constraint::ExceedNestingLimit);
  EXPECT_EQ(Constraint::FromName("ControlProcess"), std::nullopt);
  EXPECT_EQ(Constraint::FromName("private-state"), std::nullopt);
  EXPECT_EQ(Constraint::FromName(""), std::nullopt);
}

TEST(ConstraintTest, FamilyNames) {
  EXPECT_EQ(Constraint::kNumFamilies, 6u);
  for (size_t i = 0; i < Constraint::kNumFamilies; ++i) {
    Constraint::Family family = static_cast<Constraint::Family>(i);
    EXPECT_EQ(Constraint::GetFamilyFromName(Constraint::GetFamilyName(family)),
              family);
    EXPECT_FALSE(Constraint::GetFamilyRuleOfThumb(family).empty());
    EXPECT_FALSE(Constraint::GetFamilyExplanation(family).empty());
  }
  EXPECT_EQ(Constraint::GetFamilyName(Constraint::Family::ProcessStateChange),
            "process-state-change");
  EXPECT_EQ(Constraint::GetFamilyName(Constraint::Family::ExtensionReentry),
            "extension-reentry");
  EXPECT_EQ(Constraint::GetFamilyName(Constraint::Family::ExtensionAlteration),
            "extension-alteration");
  EXPECT_EQ(Constraint::GetFamilyName(Constraint::Family::BoundaryCrossing),
            "boundary-crossing");
  EXPECT_EQ(Constraint::GetFamilyName(Constraint::Family::TargetOwnership),
            "target-ownership");
  EXPECT_EQ(Constraint::GetFamilyName(Constraint::Family::UserInteraction),
            "user-interaction");
  EXPECT_EQ(
      Constraint::GetFamilyRuleOfThumb(Constraint::Family::ProcessStateChange),
      "Leave the process where it is");
  EXPECT_EQ(Constraint::GetFamilyFromName("ProcessStateChange"), std::nullopt);
  EXPECT_EQ(Constraint::GetFamilyFromName(""), std::nullopt);
  // A name is either a family's or a constraint's, never both.
  EXPECT_EQ(Constraint::GetFamilyFromName("control-process"), std::nullopt);
  EXPECT_EQ(Constraint::FromName("process-state-change"), std::nullopt);
}

TEST(ConstraintTest, EveryConstraintHasAFamily) {
  for (size_t i = 0; i < Constraint::kNumConstraints; ++i) {
    Constraint constraint = Constraint(static_cast<Constraint::ID>(i));
    Constraint::Family family = constraint.GetInfo().family;
    ASSERT_LT(static_cast<size_t>(family), Constraint::kNumFamilies);
    for (size_t j = 0; j < Constraint::kNumFamilies; ++j) {
      Constraint::Family other = static_cast<Constraint::Family>(j);
      EXPECT_EQ(Constraint::GetFamilyMembers(other).test(constraint.GetIndex()),
                other == family);
    }
  }
}

TEST(ConstraintTest, FamilyMembers) {
  EXPECT_EQ(
      Constraint::GetFamilyMembers(Constraint::Family::ProcessStateChange),
      MakeSet({Constraint::ControlProcess, Constraint::RunAllThreads,
               Constraint::TryAllThreads, Constraint::JITExpressions,
               Constraint::RunLockHeld}));
  EXPECT_EQ(Constraint::GetFamilyMembers(Constraint::Family::ExtensionReentry),
            MakeSet({Constraint::ExceedNestingLimit}));
  EXPECT_EQ(
      Constraint::GetFamilyMembers(Constraint::Family::ExtensionAlteration),
      MakeSet({Constraint::DestroyOwner}));
  EXPECT_EQ(Constraint::GetFamilyMembers(Constraint::Family::BoundaryCrossing),
            MakeSet({Constraint::AccessTarget, Constraint::ChangeSelection}));
  EXPECT_EQ(Constraint::GetFamilyMembers(Constraint::Family::TargetOwnership),
            MakeSet({Constraint::AddToTarget}));
  EXPECT_EQ(Constraint::GetFamilyMembers(Constraint::Family::UserInteraction),
            MakeSet({Constraint::PromptUser}));
}

TEST(ConstraintTest, ScopeNames) {
  EXPECT_EQ(Constraint::kNumScopes, 15u);
  EXPECT_EQ(Constraint::GetScopeName(Constraint::Scope::Base), "base");
  EXPECT_EQ(Constraint::GetScopeName(Constraint::Scope::PrivateState),
            "private-state");
  EXPECT_EQ(Constraint::GetScopeName(
                Constraint::Scope::PrivateStateRunningExpression),
            "private-state-running-expression");
  EXPECT_EQ(
      Constraint::GetScopeName(Constraint::Scope::PublicStateRunningExpression),
      "public-state-running-expression");
  EXPECT_EQ(Constraint::GetScopeName(Constraint::Scope::ScriptedExtensionCall),
            "scripted-extension-call");
  EXPECT_EQ(Constraint::GetScopeName(Constraint::Scope::ScriptedHookCall),
            "scripted-hook-call");
  EXPECT_EQ(Constraint::GetScopeName(Constraint::Scope::ScriptedProcessCall),
            "scripted-process-call");
  EXPECT_EQ(Constraint::GetScopeName(Constraint::Scope::OSPluginCall),
            "os-plugin-call");
  EXPECT_EQ(Constraint::GetScopeName(Constraint::Scope::ScriptedThreadCall),
            "scripted-thread-call");
  EXPECT_EQ(Constraint::GetScopeName(Constraint::Scope::ScriptedFrameCall),
            "scripted-frame-call");
  EXPECT_EQ(Constraint::GetScopeName(Constraint::Scope::BreakpointCallback),
            "breakpoint-callback");
  EXPECT_EQ(Constraint::GetScopeName(Constraint::Scope::FormatterCallback),
            "formatter-callback");
  EXPECT_EQ(Constraint::GetScopeName(Constraint::Scope::HandlingStop),
            "handling-stop");
  EXPECT_EQ(Constraint::GetScopeName(Constraint::Scope::ModuleInitCall),
            "module-init-call");
  EXPECT_EQ(
      Constraint::GetScopeName(Constraint::Scope::ModuleAddedToTargetCall),
      "module-added-to-target-call");
}

TEST(ConstraintTest, ScopeFixOverridesConstraintFix) {
  llvm::StringRef fallback = Constraint::ControlProcess.GetInfo().fix;

  llvm::StringRef private_state =
      Constraint::ControlProcess.GetFix(Constraint::Scope::PrivateState);
  EXPECT_NE(private_state, fallback);
  EXPECT_TRUE(private_state.starts_with("the private state thread"));

  EXPECT_EQ(
      Constraint::ControlProcess.GetFix(Constraint::Scope::BreakpointCallback),
      "return False from the callback to keep the process running");
  EXPECT_EQ(
      Constraint::ControlProcess.GetFix(Constraint::Scope::ScriptedHookCall),
      "to keep the process running after a stop, return False from "
      "handle_stop, or add the stop hook with --auto-continue");
  EXPECT_EQ(
      Constraint::ControlProcess.GetFix(Constraint::Scope::ScriptedProcessCall),
      "report state changes with ForceScriptedState from resume(), and "
      "let whoever launched the process continue it");
  EXPECT_EQ(
      Constraint::ControlProcess.GetFix(Constraint::Scope::ScriptedThreadCall),
      "return your answer, and let whoever launched the process "
      "continue it");
  EXPECT_EQ(Constraint::AccessTarget.GetFix(Constraint::Scope::ModuleInitCall),
            "do target specific work in __lldb_module_added_to_target, which "
            "is handed the target it is for");
}

TEST(ConstraintTest, ScopeFixFallsBackToConstraintFix) {
  EXPECT_EQ(Constraint::ControlProcess.GetFix(
                Constraint::Scope::ScriptedExtensionCall),
            Constraint::ControlProcess.GetInfo().fix);
  EXPECT_EQ(Constraint::RunAllThreads.GetFix(
                Constraint::Scope::ScriptedExtensionCall),
            Constraint::RunAllThreads.GetInfo().fix);
  // A formatter can't keep the process running by returning anything, so it
  // gets the constraint's own fix.
  EXPECT_EQ(
      Constraint::ControlProcess.GetFix(Constraint::Scope::FormatterCallback),
      Constraint::ControlProcess.GetInfo().fix);
  // A scope's fix only covers the constraint it was written for.
  EXPECT_EQ(Constraint::TryAllThreads.GetFix(Constraint::Scope::PrivateState),
            Constraint::TryAllThreads.GetInfo().fix);
  // No scope applies a ByThreadState constraint, so it always gets its own.
  EXPECT_EQ(Constraint::RunLockHeld.GetFix(Constraint::Scope::Base),
            "resume after that SB call returns, from a command or from "
            "another thread");
}

TEST(ConstraintTest, AppliedSets) {
  EXPECT_TRUE(Constraint::GetAppliedBy(Constraint::Scope::Base).none());
  EXPECT_EQ(Constraint::GetAppliedBy(Constraint::Scope::PrivateState),
            MakeSet({Constraint::ControlProcess}));
  EXPECT_TRUE(
      Constraint::GetAppliedBy(Constraint::Scope::PrivateStateRunningExpression)
          .none());
  EXPECT_TRUE(
      Constraint::GetAppliedBy(Constraint::Scope::PublicStateRunningExpression)
          .none());
  Constraint::Set scripted =
      MakeSet({Constraint::ControlProcess, Constraint::RunAllThreads,
               Constraint::TryAllThreads});
  for (Constraint::Scope scope : {Constraint::Scope::ScriptedExtensionCall,
                                  Constraint::Scope::ScriptedHookCall,
                                  Constraint::Scope::ScriptedProcessCall,
                                  Constraint::Scope::ScriptedThreadCall})
    EXPECT_EQ(Constraint::GetAppliedBy(scope), scripted);
  // OS plugins and scripted frames can't run code either, even on one thread.
  Constraint::Set describing =
      MakeSet({Constraint::ControlProcess, Constraint::RunAllThreads,
               Constraint::TryAllThreads, Constraint::JITExpressions});
  EXPECT_EQ(Constraint::GetAppliedBy(Constraint::Scope::OSPluginCall),
            describing);
  EXPECT_EQ(Constraint::GetAppliedBy(Constraint::Scope::ScriptedFrameCall),
            describing);
  EXPECT_EQ(Constraint::GetAppliedBy(Constraint::Scope::BreakpointCallback),
            MakeSet({Constraint::ControlProcess}));
  EXPECT_EQ(Constraint::GetAppliedBy(Constraint::Scope::FormatterCallback),
            MakeSet({Constraint::ControlProcess}));
  EXPECT_TRUE(Constraint::GetAppliedBy(Constraint::Scope::HandlingStop).none());
  EXPECT_EQ(Constraint::GetAppliedBy(Constraint::Scope::ModuleInitCall),
            MakeSet({Constraint::ControlProcess, Constraint::AddToTarget,
                     Constraint::AccessTarget, Constraint::ChangeSelection,
                     Constraint::PromptUser, Constraint::ExceedNestingLimit}));
  EXPECT_EQ(
      Constraint::GetAppliedBy(Constraint::Scope::ModuleAddedToTargetCall),
      MakeSet({Constraint::ControlProcess, Constraint::AccessTarget,
               Constraint::ChangeSelection, Constraint::DestroyOwner,
               Constraint::PromptUser}));
}

TEST(ConstraintTest, ScopeAppliesFamily) {
  // Applying a family applies its members, except the ByThreadState ones,
  // which no scope applies.
  Constraint::Set family =
      Constraint::GetFamilyMembers(Constraint::Family::ProcessStateChange);
  family.reset(Constraint::RunLockHeld.GetIndex());
  EXPECT_EQ(Constraint::GetAppliedBy(Constraint::Scope::OSPluginCall), family);
  EXPECT_EQ(Constraint::GetAppliedBy(Constraint::Scope::ScriptedFrameCall),
            family);
}

TEST(ConstraintTest, NoScopeAppliesByThreadState) {
  for (size_t i = 0; i < Constraint::kNumScopes; ++i)
    EXPECT_FALSE(Constraint::GetAppliedBy(static_cast<Constraint::Scope>(i))
                     .test(Constraint::RunLockHeld.GetIndex()))
        << Constraint::GetScopeName(static_cast<Constraint::Scope>(i)).str();
}

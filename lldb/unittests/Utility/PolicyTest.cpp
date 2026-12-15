//===-- PolicyTest.cpp ----------------------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "lldb/Utility/Policy.h"
#include "lldb/Utility/StreamString.h"
#include "llvm/Support/Process.h"
#include "gtest/gtest.h"

#include <initializer_list>
#include <thread>

using namespace lldb_private;

static Constraint::Set MakeSet(std::initializer_list<Constraint> constraints) {
  Constraint::Set set;
  for (Constraint constraint : constraints)
    set.set(constraint.GetIndex());
  return set;
}

static Constraint::OwnerSP MakeOwner(llvm::StringRef kind,
                                     llvm::StringRef name) {
  return std::make_shared<const Constraint::Owner>(
      Constraint::Owner{kind.str(), name.str(), FileSpec()});
}

static Constraint::ViolationSnapshot Capture(Constraint constraint) {
  return Constraint::ViolationSnapshot::Capture(constraint, "Test");
}

static void ExpectSameViewAndCapabilities(const Policy &lhs,
                                          const Policy &rhs) {
  EXPECT_EQ(lhs.view, rhs.view);
  const Policy::Capabilities &l = lhs.capabilities;
  const Policy::Capabilities &r = rhs.capabilities;
  EXPECT_EQ(l.can_evaluate_expressions, r.can_evaluate_expressions);
  EXPECT_EQ(l.can_run_all_threads, r.can_run_all_threads);
  EXPECT_EQ(l.can_try_all_threads, r.can_try_all_threads);
  EXPECT_EQ(l.can_run_breakpoint_actions, r.can_run_breakpoint_actions);
  EXPECT_EQ(l.can_load_frame_providers, r.can_load_frame_providers);
  EXPECT_EQ(l.can_run_frame_recognizers, r.can_run_frame_recognizers);
  EXPECT_EQ(l.can_bypass_target_api_mutex, r.can_bypass_target_api_mutex);
}

TEST(PolicyTest, DefaultIsPublicWithAllCapabilities) {
  Policy p;
  EXPECT_EQ(p.view, Policy::View::Public);
  EXPECT_TRUE(p.capabilities.can_evaluate_expressions);
  EXPECT_TRUE(p.capabilities.can_run_all_threads);
  EXPECT_TRUE(p.capabilities.can_try_all_threads);
  EXPECT_TRUE(p.capabilities.can_run_breakpoint_actions);
  EXPECT_TRUE(p.capabilities.can_load_frame_providers);
  EXPECT_TRUE(p.capabilities.can_run_frame_recognizers);
}

TEST(PolicyTest, PublicState) {
  Policy p = Policy::CreatePublicState();
  EXPECT_EQ(p.view, Policy::View::Public);
  EXPECT_TRUE(p.capabilities.can_evaluate_expressions);
  EXPECT_TRUE(p.capabilities.can_run_all_threads);
  EXPECT_TRUE(p.capabilities.can_try_all_threads);
  EXPECT_TRUE(p.capabilities.can_run_breakpoint_actions);
  EXPECT_TRUE(p.capabilities.can_load_frame_providers);
  EXPECT_TRUE(p.capabilities.can_run_frame_recognizers);
}

TEST(PolicyTest, PrivateState) {
  Policy p = Policy::CreatePrivateState();
  EXPECT_EQ(p.view, Policy::View::Private);
  EXPECT_TRUE(p.capabilities.can_evaluate_expressions);
  EXPECT_TRUE(p.capabilities.can_run_all_threads);
  EXPECT_TRUE(p.capabilities.can_try_all_threads);
  EXPECT_TRUE(p.capabilities.can_run_breakpoint_actions);
  EXPECT_TRUE(p.capabilities.can_load_frame_providers);
  EXPECT_TRUE(p.capabilities.can_run_frame_recognizers);
}

TEST(PolicyTest, PrivateStateRunningExpression) {
  Policy p = Policy::CreatePrivateState(
      Policy::PrivateStatePurpose::RunningExpression);
  EXPECT_EQ(p.view, Policy::View::Private);
  EXPECT_TRUE(p.capabilities.can_evaluate_expressions);
  EXPECT_TRUE(p.capabilities.can_run_all_threads);
  EXPECT_TRUE(p.capabilities.can_try_all_threads);
  EXPECT_TRUE(p.capabilities.can_run_breakpoint_actions);
  EXPECT_FALSE(p.capabilities.can_load_frame_providers);
  EXPECT_FALSE(p.capabilities.can_run_frame_recognizers);
}

TEST(PolicyTest, PublicStateRunningExpression) {
  Policy p = Policy::CreatePublicStateRunningExpression();
  EXPECT_EQ(p.view, Policy::View::Public);
  EXPECT_TRUE(p.capabilities.can_evaluate_expressions);
  EXPECT_TRUE(p.capabilities.can_run_all_threads);
  EXPECT_TRUE(p.capabilities.can_try_all_threads);
  EXPECT_FALSE(p.capabilities.can_run_breakpoint_actions);
  EXPECT_TRUE(p.capabilities.can_load_frame_providers);
  EXPECT_TRUE(p.capabilities.can_run_frame_recognizers);
}

TEST(PolicyTest, ScriptedExtensionCall) {
  Policy p = Policy::CreateScriptedExtensionCall();
  EXPECT_TRUE(p.capabilities.can_bypass_target_api_mutex);
  EXPECT_FALSE(p.capabilities.can_run_all_threads);
  EXPECT_FALSE(p.capabilities.can_try_all_threads);
  // An extension may still evaluate expressions and run commands; it just
  // can't let the inferior's other threads run while doing so.
  EXPECT_TRUE(p.capabilities.can_evaluate_expressions);

  PolicyStack::Guard guard = PolicyStack::Get().PushPrivateState();
  Policy nested = Policy::CreateScriptedExtensionCall();
  EXPECT_EQ(nested.view, Policy::View::Private);
  EXPECT_TRUE(nested.capabilities.can_bypass_target_api_mutex);
  EXPECT_FALSE(nested.capabilities.can_run_all_threads);
}

TEST(PolicyTest, ScriptedExtensionCallWithdrawalIsInherited) {
  PolicyStack::Guard guard = PolicyStack::Get().PushScriptedExtensionCall();
  Policy nested = Policy::CreatePrivateState();
  EXPECT_FALSE(nested.capabilities.can_run_all_threads);
  EXPECT_FALSE(nested.capabilities.can_try_all_threads);
}

TEST(PolicyTest, StackDefaultIsPublicState) {
  Policy current = PolicyStack::Get().Current();
  EXPECT_EQ(current.view, Policy::View::Public);
  EXPECT_TRUE(current.capabilities.can_evaluate_expressions);
  EXPECT_TRUE(current.capabilities.can_load_frame_providers);
}

TEST(PolicyTest, StackPushPop) {
  {
    PolicyStack::Guard guard = PolicyStack::Get().PushPrivateState(
        Policy::PrivateStatePurpose::RunningExpression);
    EXPECT_EQ(PolicyStack::Get().Current().view, Policy::View::Private);
    EXPECT_FALSE(
        PolicyStack::Get().Current().capabilities.can_load_frame_providers);

    {
      PolicyStack::Guard inner =
          PolicyStack::Get().PushPublicStateRunningExpression();
      // PushPublicStateRunningExpression inherits from Current() and only
      // toggles bp_actions; view stays Private.
      EXPECT_EQ(PolicyStack::Get().Current().view, Policy::View::Private);
      EXPECT_FALSE(
          PolicyStack::Get().Current().capabilities.can_run_breakpoint_actions);
    }

    EXPECT_EQ(PolicyStack::Get().Current().view, Policy::View::Private);
  }

  EXPECT_EQ(PolicyStack::Get().Current().view, Policy::View::Public);
}

TEST(PolicyTest, GuardRAII) {
  EXPECT_EQ(PolicyStack::Get().Current().view, Policy::View::Public);

  {
    PolicyStack::Guard guard = PolicyStack::Get().PushPrivateState(
        Policy::PrivateStatePurpose::RunningExpression);
    EXPECT_EQ(PolicyStack::Get().Current().view, Policy::View::Private);
    EXPECT_FALSE(
        PolicyStack::Get().Current().capabilities.can_load_frame_providers);

    {
      PolicyStack::Guard inner =
          PolicyStack::Get().PushPublicStateRunningExpression();
      // Inherits Private view from outer guard.
      EXPECT_EQ(PolicyStack::Get().Current().view, Policy::View::Private);
      EXPECT_FALSE(
          PolicyStack::Get().Current().capabilities.can_run_breakpoint_actions);
    }

    EXPECT_EQ(PolicyStack::Get().Current().view, Policy::View::Private);
  }

  EXPECT_EQ(PolicyStack::Get().Current().view, Policy::View::Public);
}

TEST(PolicyTest, StackIsPerThread) {
  PolicyStack::Guard guard = PolicyStack::Get().PushPrivateState();

  Policy::View other_thread_view;
  std::thread t([&other_thread_view]() {
    other_thread_view = PolicyStack::Get().Current().view;
  });
  t.join();

  EXPECT_EQ(PolicyStack::Get().Current().view, Policy::View::Private);
  EXPECT_EQ(other_thread_view, Policy::View::Public);
}

TEST(PolicyTest, DumpPublicState) {
  StreamString s;
  Policy::CreatePublicState().Dump(s);
  EXPECT_EQ(s.GetString(),
            "policy: view=public, capabilities={"
            "eval_expr=true run_all=true try_all=true "
            "bp_actions=true frame_providers=true frame_recognizers=true "
            "bypass_api_mutex=false}, scope=base, applied={}");
}

TEST(PolicyTest, DumpPrivateState) {
  StreamString s;
  Policy::CreatePrivateState().Dump(s);
  EXPECT_EQ(s.GetString(),
            "policy: view=private, capabilities={"
            "eval_expr=true run_all=true try_all=true "
            "bp_actions=true frame_providers=true frame_recognizers=true "
            "bypass_api_mutex=false}, scope=private-state, "
            "applied={control-process}");
}

TEST(PolicyTest, DumpScriptedExtensionCall) {
  StreamString s;
  Policy::CreateScriptedExtensionCall().Dump(s);
  EXPECT_EQ(s.GetString(),
            "policy: view=public, capabilities={"
            "eval_expr=true run_all=false try_all=false "
            "bp_actions=true frame_providers=true frame_recognizers=true "
            "bypass_api_mutex=true}, scope=scripted-extension-call, "
            "applied={control-process run-all-threads try-all-threads}");
}

TEST(PolicyTest, DumpStack) {
  PolicyStack::Guard guard = PolicyStack::Get().PushPrivateState();

  StreamString s;
  PolicyStack::Get().Dump(s);
  EXPECT_NE(s.GetString().find("depth=2"), std::string::npos);
  EXPECT_NE(s.GetString().find("[0] policy: view=public"), std::string::npos);
  EXPECT_NE(s.GetString().find("[1] policy: view=private"), std::string::npos);
}

TEST(PolicyTest, GuardSameThreadMove) {
  // Move on the same thread is fine; the moved-into Guard still pops on
  // destruction and the moved-from Guard becomes a no-op.
  EXPECT_EQ(PolicyStack::Get().Current().view, Policy::View::Public);
  {
    PolicyStack::Guard outer = PolicyStack::Get().PushPrivateState();
    EXPECT_EQ(PolicyStack::Get().Current().view, Policy::View::Private);

    PolicyStack::Guard moved = std::move(outer);
    EXPECT_EQ(PolicyStack::Get().Current().view, Policy::View::Private);
  }
  EXPECT_EQ(PolicyStack::Get().Current().view, Policy::View::Public);
}

#if GTEST_HAS_DEATH_TEST
TEST(PolicyStackDeathTest, GuardDestroyedOnDifferentThread) {
  PolicyStack::Guard outer = PolicyStack::Get().PushPrivateState();
  // The move into the closure happens here, on the constructing thread, so
  // it doesn't trip the thread-affinity check. The closure (and thus the
  // Guard) is destroyed on the worker thread once it returns, which is
  // where the violation is detected.
  EXPECT_DEATH(
      {
        // The abort below is expected, so keep it away from the system crash
        // reporter, which would otherwise record it as a real crash. This must
        // stay inside the death-test statement so only the forked child is
        // affected.
        llvm::sys::Process::PreventCoreFiles();
        std::thread t([guard = std::move(outer)]() mutable { (void)guard; });
        t.join();
      },
      "PolicyStack::Guard");
}
#endif

TEST(PolicyTest, PushInheritsFromCurrent) {
  // Push* methods inherit from Current() rather than starting from a
  // default Policy: stacking PushPublicStateRunningExpression on top of
  // PushPrivateState(RunningExpression) must preserve the Private view.
  PolicyStack::Guard outer = PolicyStack::Get().PushPrivateState(
      Policy::PrivateStatePurpose::RunningExpression);
  EXPECT_EQ(PolicyStack::Get().Current().view, Policy::View::Private);

  PolicyStack::Guard inner =
      PolicyStack::Get().PushPublicStateRunningExpression();
  // Capability from inner push.
  EXPECT_FALSE(
      PolicyStack::Get().Current().capabilities.can_run_breakpoint_actions);
  // View inherited from outer push (would be Public if Push reset state).
  EXPECT_EQ(PolicyStack::Get().Current().view, Policy::View::Private);
  // Capabilities from outer push also inherited.
  EXPECT_FALSE(
      PolicyStack::Get().Current().capabilities.can_load_frame_providers);
}

TEST(PolicyTest, PublicStateScope) {
  Policy p = Policy::CreatePublicState();
  EXPECT_EQ(p.constraint_scope, Constraint::Scope::Base);
  EXPECT_TRUE(p.constraints_applied.none());
  EXPECT_EQ(p.constraint_owner, nullptr);
}

TEST(PolicyTest, PrivateStateScope) {
  Policy p = Policy::CreatePrivateState();
  EXPECT_EQ(p.constraint_scope, Constraint::Scope::PrivateState);
  EXPECT_EQ(p.constraints_applied, MakeSet({Constraint::ControlProcess}));
  EXPECT_TRUE(p.AppliesConstraint(Constraint::ControlProcess));
  EXPECT_FALSE(p.AppliesConstraint(Constraint::RunAllThreads));
}

TEST(PolicyTest, PrivateStateRunningExpressionScope) {
  Policy p = Policy::CreatePrivateState(
      Policy::PrivateStatePurpose::RunningExpression);
  EXPECT_EQ(p.constraint_scope,
            Constraint::Scope::PrivateStateRunningExpression);
  EXPECT_TRUE(p.constraints_applied.none());
}

TEST(PolicyTest, PublicStateRunningExpressionScope) {
  Policy p = Policy::CreatePublicStateRunningExpression();
  EXPECT_EQ(p.constraint_scope,
            Constraint::Scope::PublicStateRunningExpression);
  EXPECT_TRUE(p.constraints_applied.none());
}

TEST(PolicyTest, ScriptedExtensionCallScope) {
  Policy p = Policy::CreateScriptedExtensionCall();
  EXPECT_EQ(p.constraint_scope, Constraint::Scope::ScriptedExtensionCall);
  EXPECT_EQ(p.constraints_applied,
            MakeSet({Constraint::ControlProcess, Constraint::RunAllThreads,
                     Constraint::TryAllThreads}));
  EXPECT_EQ(p.constraint_owner, nullptr);

  Constraint::OwnerSP owner = MakeOwner("frame provider", "MyProvider");
  Policy owned = Policy::CreateScriptedExtensionCall(owner);
  EXPECT_EQ(owned.constraint_scope, Constraint::Scope::ScriptedExtensionCall);
  EXPECT_EQ(owned.constraint_owner, owner);
}

TEST(PolicyTest, ScriptedProcessCallScope) {
  Constraint::OwnerSP owner = MakeOwner("scripted process", "MyProcess");
  Policy p = Policy::CreateScriptedExtensionCall(
      owner, Constraint::Scope::ScriptedProcessCall);
  EXPECT_EQ(p.constraint_scope, Constraint::Scope::ScriptedProcessCall);
  EXPECT_EQ(p.constraint_owner, owner);
  EXPECT_EQ(p.constraints_applied,
            Constraint::GetAppliedBy(Constraint::Scope::ScriptedExtensionCall));
  ExpectSameViewAndCapabilities(p, Policy::CreateScriptedExtensionCall());
}

TEST(PolicyTest, OSPluginAndScriptedFrameScopesApplyJITExpressions) {
  for (Constraint::Scope scope : {Constraint::Scope::OSPluginCall,
                                  Constraint::Scope::ScriptedFrameCall}) {
    Constraint::OwnerSP owner = MakeOwner("scripted frame", "MyFrame");
    Policy p = Policy::CreateScriptedExtensionCall(owner, scope);
    EXPECT_EQ(p.constraint_scope, scope);
    EXPECT_EQ(p.constraint_owner, owner);
    EXPECT_TRUE(p.AppliesConstraint(Constraint::JITExpressions));
    EXPECT_TRUE(p.AppliesConstraint(Constraint::ControlProcess));
    // No capability stands for jit-expressions, so the capabilities are the
    // ones every other scripted extension call gets.
    ExpectSameViewAndCapabilities(p, Policy::CreateScriptedExtensionCall());
  }
  // The generic scope doesn't apply jit-expressions: a formatter or a stop
  // hook may still run code on the current thread.
  EXPECT_FALSE(Policy::CreateScriptedExtensionCall().AppliesConstraint(
      Constraint::JITExpressions));
  // Neither does a scripted thread's: LLDB never runs code in a scripted
  // process.
  EXPECT_FALSE(Policy::CreateScriptedExtensionCall(
                   nullptr, Constraint::Scope::ScriptedThreadCall)
                   .AppliesConstraint(Constraint::JITExpressions));
}

TEST(PolicyTest, ScriptedHookCallScope) {
  Constraint::OwnerSP owner = MakeOwner("stop hook", "MyStopHook");
  Policy p = Policy::CreateScriptedExtensionCall(
      owner, Constraint::Scope::ScriptedHookCall);
  EXPECT_EQ(p.constraint_scope, Constraint::Scope::ScriptedHookCall);
  EXPECT_EQ(p.constraint_owner, owner);
  EXPECT_EQ(p.constraints_applied,
            Constraint::GetAppliedBy(Constraint::Scope::ScriptedExtensionCall));
  ExpectSameViewAndCapabilities(p, Policy::CreateScriptedExtensionCall());
}

TEST(PolicyTest, InnerScopeKeepsWhatOuterScopesApply) {
  // A frame provider asked for its frames from a stop hook: the provider's
  // scope doesn't drop what the hook's scope applies, and the violations of
  // the constraints both apply land on the innermost one.
  PolicyStack &stack = PolicyStack::Get();
  Constraint::OwnerSP hook = MakeOwner("stop hook", "MyStopHook");
  Constraint::OwnerSP frame = MakeOwner("scripted frame", "MyFrame");
  PolicyStack::Guard outer = stack.PushScriptedExtensionCall(
      hook, Constraint::Scope::ScriptedHookCall);
  PolicyStack::Guard inner = stack.PushScriptedExtensionCall(
      frame, Constraint::Scope::ScriptedFrameCall);
  Policy current = stack.Current();
  EXPECT_EQ(current.constraint_scope, Constraint::Scope::ScriptedFrameCall);
  EXPECT_TRUE(current.AppliesConstraint(Constraint::ControlProcess));
  EXPECT_TRUE(current.AppliesConstraint(Constraint::JITExpressions));

  Constraint::ViolationSnapshot snapshot = Capture(Constraint::ControlProcess);
  EXPECT_EQ(snapshot.scope, Constraint::Scope::ScriptedFrameCall);
  EXPECT_EQ(snapshot.caller.owner, frame);
}

TEST(PolicyTest, AppliedIsInherited) {
  PolicyStack::Guard guard = PolicyStack::Get().PushScriptedExtensionCall();
  // These scopes apply nothing themselves but keep the constraints the
  // scripted extension call applies.
  Policy nested = Policy::CreatePublicStateRunningExpression();
  EXPECT_EQ(nested.constraint_scope,
            Constraint::Scope::PublicStateRunningExpression);
  EXPECT_EQ(nested.constraints_applied,
            Constraint::GetAppliedBy(Constraint::Scope::ScriptedExtensionCall));
  Policy observed =
      Policy::CreateObservedScope(Constraint::Scope::HandlingStop);
  EXPECT_EQ(observed.constraints_applied, nested.constraints_applied);
}

TEST(PolicyTest, ObservedScopeKeepsViewAndCapabilities) {
  for (Constraint::Scope scope :
       {Constraint::Scope::BreakpointCallback,
        Constraint::Scope::FormatterCallback, Constraint::Scope::HandlingStop,
        Constraint::Scope::ScriptedExtensionCall}) {
    Policy base = PolicyStack::Get().Current();
    Policy observed = Policy::CreateObservedScope(scope);
    ExpectSameViewAndCapabilities(observed, base);
    EXPECT_EQ(observed.constraint_scope, scope);
    EXPECT_EQ(observed.constraints_applied, Constraint::GetAppliedBy(scope));

    PolicyStack::Guard outer = PolicyStack::Get().PushPrivateState(
        Policy::PrivateStatePurpose::RunningExpression);
    PolicyStack::Guard inner = PolicyStack::Get().PushScriptedExtensionCall();
    Policy current = PolicyStack::Get().Current();
    Policy nested = Policy::CreateObservedScope(scope);
    ExpectSameViewAndCapabilities(nested, current);
    EXPECT_EQ(nested.constraint_scope, scope);
    Constraint::Set expected = current.constraints_applied;
    expected |= Constraint::GetAppliedBy(scope);
    EXPECT_EQ(nested.constraints_applied, expected);
  }
}

TEST(PolicyTest, ObservedScopeOwner) {
  Policy unowned =
      Policy::CreateObservedScope(Constraint::Scope::BreakpointCallback);
  EXPECT_EQ(unowned.constraint_owner, nullptr);

  Constraint::OwnerSP callback = MakeOwner("breakpoint callback", "on_hit");
  Policy owned = Policy::CreateObservedScope(
      Constraint::Scope::BreakpointCallback, callback);
  EXPECT_EQ(owned.constraint_owner, callback);

  // A scope pushed without an owner keeps the one it inherited.
  PolicyStack::Guard guard = PolicyStack::Get().PushObservedScope(
      Constraint::Scope::BreakpointCallback, callback);
  EXPECT_EQ(Policy::CreateObservedScope(Constraint::Scope::HandlingStop)
                .constraint_owner,
            callback);
  EXPECT_EQ(Policy::CreatePrivateState().constraint_owner, callback);
}

TEST(PolicyTest, CaptureFindsApplyingScope) {
  PolicyStack &stack = PolicyStack::Get();
  EXPECT_EQ(Capture(Constraint::ControlProcess).scope, Constraint::Scope::Base);

  // A scope that applies nothing itself is never the applying scope.
  PolicyStack::Guard stop =
      stack.PushObservedScope(Constraint::Scope::HandlingStop);
  EXPECT_EQ(Capture(Constraint::ControlProcess).scope, Constraint::Scope::Base);

  Constraint::OwnerSP provider = MakeOwner("frame provider", "MyProvider");
  PolicyStack::Guard extension = stack.PushScriptedExtensionCall(provider);
  Constraint::ViolationSnapshot snapshot = Capture(Constraint::ControlProcess);
  EXPECT_EQ(snapshot.scope, Constraint::Scope::ScriptedExtensionCall);
  EXPECT_EQ(snapshot.caller.owner, provider);

  // Inheriting the constraint doesn't make a policy the applying one.
  PolicyStack::Guard expression = stack.PushPublicStateRunningExpression();
  EXPECT_EQ(Capture(Constraint::ControlProcess).scope,
            Constraint::Scope::ScriptedExtensionCall);

  // When an inner scope applies the constraint again, the innermost one is the
  // applying scope, while the outer scope stays the applying scope for the
  // constraints only it applies.
  Constraint::OwnerSP callback = MakeOwner("breakpoint callback", "on_hit");
  PolicyStack::Guard script =
      stack.PushObservedScope(Constraint::Scope::BreakpointCallback, callback);
  snapshot = Capture(Constraint::ControlProcess);
  EXPECT_EQ(snapshot.scope, Constraint::Scope::BreakpointCallback);
  EXPECT_EQ(snapshot.caller.owner, callback);
  snapshot = Capture(Constraint::RunAllThreads);
  EXPECT_EQ(snapshot.scope, Constraint::Scope::ScriptedExtensionCall);
  EXPECT_EQ(snapshot.caller.owner, provider);
}

TEST(PolicyTest, ModuleCallbackScopes) {
  // The module callbacks only tag the policy: they never change what LLDB
  // does, they only name what their code may not do.
  Policy base = PolicyStack::Get().Current();
  Constraint::OwnerSP module = MakeOwner("script module", "my_module");
  int target = 0;
  Policy added = Policy::CreateObservedScope(
      Constraint::Scope::ModuleAddedToTargetCall, module,
      "__lldb_module_added_to_target", &target);
  ExpectSameViewAndCapabilities(added, base);
  EXPECT_EQ(added.constraint_owner, module);
  EXPECT_EQ(added.constraint_owner_method, "__lldb_module_added_to_target");
  EXPECT_EQ(added.constraint_subject, &target);

  // A policy names its own subject, or none, and never inherits one: from
  // inside __lldb_module_added_to_target, another module's __lldb_init_module
  // applies change-selection to every target.
  PolicyStack::Guard guard = PolicyStack::Get().PushObservedScope(
      Constraint::Scope::ModuleAddedToTargetCall, module,
      "__lldb_module_added_to_target", &target);
  EXPECT_EQ(PolicyStack::Get().Current().constraint_subject, &target);
  Policy init = Policy::CreateObservedScope(Constraint::Scope::ModuleInitCall,
                                            MakeOwner("script module", "other"),
                                            "__lldb_init_module");
  EXPECT_EQ(init.constraint_subject, nullptr);
  EXPECT_EQ(Policy::CreateObservedScope(Constraint::Scope::HandlingStop)
                .constraint_subject,
            nullptr);
}

TEST(PolicyTest, CaptureForObject) {
  auto capture = [](Constraint constraint, const void *object = nullptr) {
    return Constraint::ViolationSnapshot::Capture(constraint, "Test", object);
  };
  PolicyStack &stack = PolicyStack::Get();
  int given = 0, created = 0, other = 0;

  // __lldb_module_added_to_target applies change-selection to the target it
  // was given, and no other.
  PolicyStack::Guard outer =
      stack.PushObservedScope(Constraint::Scope::ModuleAddedToTargetCall,
                              MakeOwner("script module", "outer"),
                              "__lldb_module_added_to_target", &given);
  Constraint::ViolationSnapshot snapshot =
      capture(Constraint::ChangeSelection, &given);
  EXPECT_EQ(snapshot.scope, Constraint::Scope::ModuleAddedToTargetCall);
  EXPECT_EQ(snapshot.caller.owner->name, "outer");
  EXPECT_EQ(capture(Constraint::ChangeSelection, &created).scope,
            Constraint::Scope::Base);
  // Without an object, the policy counts, as for a ByContext constraint.
  EXPECT_EQ(capture(Constraint::ChangeSelection).scope,
            Constraint::Scope::ModuleAddedToTargetCall);
  // A ByContext constraint doesn't look at the object.
  EXPECT_EQ(capture(Constraint::AccessTarget, &created).scope,
            Constraint::Scope::ModuleAddedToTargetCall);

  // When the script creates a target and LLDB loads a module into that one,
  // the inner policy is pushed for the new target, but the outer policy still
  // applies change-selection to the target the outer script was given.
  PolicyStack::Guard inner =
      stack.PushObservedScope(Constraint::Scope::ModuleAddedToTargetCall,
                              MakeOwner("script module", "inner"),
                              "__lldb_module_added_to_target", &created);
  snapshot = capture(Constraint::ChangeSelection, &given);
  EXPECT_EQ(snapshot.scope, Constraint::Scope::ModuleAddedToTargetCall);
  EXPECT_EQ(snapshot.caller.owner->name, "outer");
  snapshot = capture(Constraint::ChangeSelection, &created);
  EXPECT_EQ(snapshot.caller.owner->name, "inner");
  EXPECT_EQ(capture(Constraint::ChangeSelection, &other).scope,
            Constraint::Scope::Base);

  // __lldb_init_module is pushed for no object, so it applies change-selection
  // to every target.
  PolicyStack::Guard init = stack.PushObservedScope(
      Constraint::Scope::ModuleInitCall, MakeOwner("script module", "init"),
      "__lldb_init_module");
  snapshot = capture(Constraint::ChangeSelection, &other);
  EXPECT_EQ(snapshot.scope, Constraint::Scope::ModuleInitCall);
  EXPECT_EQ(snapshot.caller.owner->name, "init");
}

TEST(PolicyTest, CountScopes) {
  PolicyStack &stack = PolicyStack::Get();
  EXPECT_EQ(stack.CountScopes(Constraint::Scope::ModuleInitCall), 0u);
  PolicyStack::Guard first =
      stack.PushObservedScope(Constraint::Scope::ModuleInitCall);
  PolicyStack::Guard stop =
      stack.PushObservedScope(Constraint::Scope::HandlingStop);
  {
    PolicyStack::Guard second =
        stack.PushObservedScope(Constraint::Scope::ModuleInitCall);
    EXPECT_EQ(stack.CountScopes(Constraint::Scope::ModuleInitCall), 2u);
    EXPECT_EQ(stack.CountScopes(Constraint::Scope::HandlingStop), 1u);
  }
  EXPECT_EQ(stack.CountScopes(Constraint::Scope::ModuleInitCall), 1u);
  EXPECT_EQ(stack.CountScopes(Constraint::Scope::Base), 1u);
}

TEST(PolicyTest, CaptureViolationSnapshot) {
  PolicyStack &stack = PolicyStack::Get();
  PolicyStack::Guard stop =
      stack.PushObservedScope(Constraint::Scope::HandlingStop);

  // A stop hook resuming the process: the snapshot names the scope that
  // applies control-process, and its owner and method.
  {
    Constraint::OwnerSP hook = MakeOwner("scripted hook", "MyStopHook");
    PolicyStack::Guard script = stack.PushScriptedExtensionCall(
        hook, Constraint::Scope::ScriptedHookCall, "handle_stop");
    Constraint::ViolationSnapshot snapshot =
        Constraint::ViolationSnapshot::Capture(Constraint::ControlProcess,
                                               "Process::Resume");
    EXPECT_EQ(snapshot.constraint, Constraint::ControlProcess);
    EXPECT_EQ(snapshot.site.chokepoint, "Process::Resume");
    EXPECT_TRUE(snapshot.site.sb_entry.empty());
    EXPECT_EQ(snapshot.scope, Constraint::Scope::ScriptedHookCall);
    EXPECT_EQ(snapshot.caller.owner, hook);
    EXPECT_EQ(snapshot.caller.method, "handle_stop");
    Constraint::ScopeChain chain = {"handling-stop", "scripted-hook-call"};
    EXPECT_EQ(snapshot.scope_chain, chain);
  }

  // No scope applies a ByThreadState constraint, so the snapshot has no
  // applying scope, and takes the current policy's owner.
  Constraint::OwnerSP hook = MakeOwner("scripted hook", "MyStopHook");
  PolicyStack::Guard script = stack.PushScriptedExtensionCall(
      hook, Constraint::Scope::ScriptedHookCall, "handle_stop");
  Constraint::ViolationSnapshot snapshot =
      Constraint::ViolationSnapshot::Capture(Constraint::RunLockHeld,
                                             "Process::Resume");
  EXPECT_EQ(snapshot.constraint, Constraint::RunLockHeld);
  EXPECT_EQ(snapshot.scope, Constraint::Scope::Base);
  EXPECT_EQ(snapshot.caller.owner, hook);
  EXPECT_EQ(snapshot.caller.method, "handle_stop");
}

TEST(PolicyTest, CaptureScopeChain) {
  PolicyStack &stack = PolicyStack::Get();
  EXPECT_TRUE(Capture(Constraint::ControlProcess).scope_chain.empty());

  PolicyStack::Guard stop =
      stack.PushObservedScope(Constraint::Scope::HandlingStop);
  PolicyStack::Guard extension = stack.PushScriptedExtensionCall();
  PolicyStack::Guard script =
      stack.PushObservedScope(Constraint::Scope::BreakpointCallback);
  Constraint::ScopeChain expected = {"handling-stop", "scripted-extension-call",
                                     "breakpoint-callback"};
  EXPECT_EQ(Capture(Constraint::ControlProcess).scope_chain, expected);
}

TEST(PolicyTest, CaptureCallerIsInherited) {
  // A ByThreadState constraint names the current policy's owner, whatever the
  // scopes.
  auto caller = [] { return Capture(Constraint::RunLockHeld).caller; };
  PolicyStack &stack = PolicyStack::Get();
  EXPECT_EQ(caller().owner, nullptr);

  PolicyStack::Guard stop =
      stack.PushObservedScope(Constraint::Scope::HandlingStop);
  EXPECT_EQ(caller().owner, nullptr);

  Constraint::OwnerSP provider = MakeOwner("frame provider", "MyProvider");
  {
    PolicyStack::Guard extension = stack.PushScriptedExtensionCall(
        provider, Constraint::Scope::ScriptedExtensionCall,
        "get_frame_at_index");
    EXPECT_EQ(caller().owner, provider);
    EXPECT_EQ(caller().method, "get_frame_at_index");

    // A policy pushed without an owner keeps the owner's method too.
    PolicyStack::Guard expression = stack.PushPublicStateRunningExpression();
    EXPECT_EQ(caller().owner, provider);
    EXPECT_EQ(caller().method, "get_frame_at_index");

    Constraint::OwnerSP callback = MakeOwner("breakpoint callback", "on_hit");
    {
      // A function owner doesn't show the method of the class that called it.
      PolicyStack::Guard script = stack.PushObservedScope(
          Constraint::Scope::BreakpointCallback, callback);
      EXPECT_EQ(caller().owner, callback);
      EXPECT_EQ(caller().method, "");
    }
    EXPECT_EQ(caller().owner, provider);
    EXPECT_EQ(caller().method, "get_frame_at_index");
  }
  EXPECT_EQ(caller().owner, nullptr);
}

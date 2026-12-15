//===-- Policy.cpp --------------------------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "lldb/Utility/Policy.h"
#include "lldb/Utility/LLDBLog.h"
#include "lldb/Utility/Log.h"
#include "lldb/Utility/Stream.h"
#include "lldb/Utility/StreamString.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/Support/ErrorHandling.h"

using namespace lldb_private;

// Declared out-of-line so every shared library resolves to the same
// instance: a function-local static in an inline function is not
// shared across shared library boundaries under hidden visibility.
PolicyStack &PolicyStack::Get() {
  static thread_local PolicyStack s_stack;
  return s_stack;
}

Policy PolicyStack::Current() const {
  Policy p = m_stack.back();
  // `Current()` is called on every read of the current policy (e.g. every
  // `Process::GetState()`, itself called on every prompt redraw), so log
  // only when verbose is set to avoid drowning out the process log.
  if (Log *log = GetLog(LLDBLog::Process)) {
    if (log->GetVerbose()) {
      StreamString s;
      p.Dump(s);
      LLDB_LOG(log, "{0}", s.GetData());
    }
  }
  return p;
}

// CreatePublicState is the baseline, not a transition. The stack returns to
// public state by popping the private-state guards, not by pushing a
// "public" policy on top. This factory exists only as a reference value
// (tests, dump comparisons); it never reads the current stack.
Policy Policy::CreatePublicState() { return {}; }

// Tags \p p with \p scope and adds the constraints \p scope applies to the
// ones the policies below it already apply, so a policy can only ever narrow
// what its callees may do. Without an owner of its own, \p p keeps the one it
// inherited and that owner's method, so a violation is still attributed to the
// running script. A new owner replaces both, so a function never shows the
// method of the class that called it. The subject is never inherited: a policy
// pushed for no object applies its scope's ByObject constraints to every
// object, whatever the policy below it was pushed for.
static void TagWithScope(Policy &p, Constraint::Scope scope,
                         Constraint::OwnerSP owner = {},
                         llvm::StringRef owner_method = {},
                         const void *subject = nullptr) {
  p.constraint_scope = scope;
  p.constraints_applied |= Constraint::GetAppliedBy(scope);
  p.constraint_subject = subject;
  if (owner) {
    p.constraint_owner = std::move(owner);
    p.constraint_owner_method = owner_method;
  }
}

Policy Policy::CreatePrivateState(PrivateStatePurpose purpose) {
  Policy p = PolicyStack::Get().Current();
  p.view = View::Private;
  switch (purpose) {
  case PrivateStatePurpose::Default:
    TagWithScope(p, Constraint::Scope::PrivateState);
    break;
  case PrivateStatePurpose::RunningExpression:
    p.capabilities.can_load_frame_providers = false;
    p.capabilities.can_run_frame_recognizers = false;
    TagWithScope(p, Constraint::Scope::PrivateStateRunningExpression);
    break;
  }
  return p;
}

Policy Policy::CreatePublicStateRunningExpression() {
  Policy p = PolicyStack::Get().Current();
  p.capabilities.can_run_breakpoint_actions = false;
  TagWithScope(p, Constraint::Scope::PublicStateRunningExpression);
  return p;
}

// A scripted extension invoked by the debugger must not perturb the state it
// was asked to describe, so an expression started from one stays on its own
// thread. This policy is not pushed for scripted commands, which the user
// invokes directly.
Policy Policy::CreateScriptedExtensionCall(Constraint::OwnerSP owner,
                                           Constraint::Scope scope,
                                           llvm::StringRef owner_method) {
  assert(Constraint::GetAppliedBy(scope).test(
             Constraint::RunAllThreads.GetIndex()) &&
         Constraint::GetAppliedBy(scope).test(
             Constraint::TryAllThreads.GetIndex()) &&
         "a scripted extension's scope must apply the constraints its "
         "capabilities stand for");
  Policy p = PolicyStack::Get().Current();
  p.capabilities.can_bypass_target_api_mutex = true;
  p.capabilities.can_run_all_threads = false;
  p.capabilities.can_try_all_threads = false;
  TagWithScope(p, scope, std::move(owner), owner_method);
  return p;
}

Policy Policy::CreateObservedScope(Constraint::Scope scope,
                                   Constraint::OwnerSP owner,
                                   llvm::StringRef owner_method,
                                   const void *subject) {
  Policy p = PolicyStack::Get().Current();
  TagWithScope(p, scope, std::move(owner), owner_method, subject);
  return p;
}

PolicyStack::Guard::~Guard() {
  if (!m_active)
    return;
  if (m_thread_id != std::this_thread::get_id())
    llvm::report_fatal_error(
        "PolicyStack::Guard destroyed on a different thread than the one "
        "that created it");
  Get().Pop();
}

PolicyStack::Guard::Guard(Guard &&other)
    : m_thread_id(other.m_thread_id), m_active(other.m_active) {
  if (m_active && m_thread_id != std::this_thread::get_id())
    llvm::report_fatal_error("PolicyStack::Guard moved across threads");
  other.m_active = false;
}

PolicyStack::Guard &PolicyStack::Guard::operator=(Guard &&other) {
  if (this != &other) {
    if (other.m_active && other.m_thread_id != std::this_thread::get_id())
      llvm::report_fatal_error("PolicyStack::Guard moved across threads");
    if (m_active) {
      if (m_thread_id != std::this_thread::get_id())
        llvm::report_fatal_error(
            "PolicyStack::Guard destroyed on a different thread than the "
            "one that created it");
      Get().Pop();
    }
    m_thread_id = other.m_thread_id;
    m_active = other.m_active;
    other.m_active = false;
  }
  return *this;
}

void Policy::Dump(Stream &s) const {
  s << "policy: view=" << (view == View::Public ? "public" : "private");
  s << ", capabilities={";
  s << "eval_expr=" << capabilities.can_evaluate_expressions;
  s << " run_all=" << capabilities.can_run_all_threads;
  s << " try_all=" << capabilities.can_try_all_threads;
  s << " bp_actions=" << capabilities.can_run_breakpoint_actions;
  s << " frame_providers=" << capabilities.can_load_frame_providers;
  s << " frame_recognizers=" << capabilities.can_run_frame_recognizers;
  s << " bypass_api_mutex=" << capabilities.can_bypass_target_api_mutex;
  s << "}, scope=" << Constraint::GetScopeName(constraint_scope);
  s << ", applied={";
  bool first = true;
  for (size_t i = 0; i < Constraint::kNumConstraints; ++i) {
    Constraint constraint = Constraint(static_cast<Constraint::ID>(i));
    if (!AppliesConstraint(constraint))
      continue;
    if (!first)
      s << ' ';
    s << constraint.GetName();
    first = false;
  }
  s << '}';
}

void PolicyStack::Dump(Stream &s) const {
  s.Printf("PolicyStack depth=%zu\n", m_stack.size());
  for (size_t i = 0; i < m_stack.size(); i++) {
    s.Printf("  [%zu] ", i);
    m_stack[i].Dump(s);
    s << '\n';
  }
}

size_t PolicyStack::CountScopes(Constraint::Scope scope) const {
  return llvm::count_if(m_stack, [&](const Policy &policy) {
    return policy.constraint_scope == scope;
  });
}

Constraint::ViolationSnapshot Constraint::ViolationSnapshot::Capture(
    Constraint constraint, llvm::StringRef chokepoint, const void *object) {
  // The policies are only valid until the next push or pop, so the snapshot
  // copies what it needs from them.
  llvm::ArrayRef<Policy> stack = PolicyStack::Get().m_stack;
  ViolationSnapshot snapshot(constraint);
  snapshot.site.chokepoint = chokepoint;

  // The caller is the code we blame for the violation, and there are two
  // cases:
  // - A scope on the stack applies the constraint. We blame the owner of the
  //   policy tagged with that scope, because the rule that was broken comes
  //   from that scope, and so does the fix we show. A policy's applied set
  //   also holds everything the policies below it apply, so it can't tell us
  //   which policy that is. Instead, we look for the innermost policy whose
  //   own scope applies the constraint.
  // - No scope applies it, which is always the case for a ByThreadState
  //   constraint. Then we blame the user code running on this thread, which is
  //   the owner of the current policy. It's empty when no user code is
  //   running, for instance when an SB API client calls LLDB from its own
  //   thread.
  const bool by_object = object && constraint.GetInfo().kind == Kind::ByObject;
  const Policy *caller = &stack.back();
  for (const Policy &policy : llvm::reverse(stack)) {
    if (!Constraint::GetAppliedBy(policy.constraint_scope)
             .test(constraint.GetIndex()))
      continue;
    // A policy pushed for another object doesn't apply a ByObject constraint
    // to this one, but a policy further out might, when it was pushed for this
    // object or for none.
    if (by_object && policy.constraint_subject &&
        policy.constraint_subject != object)
      continue;
    snapshot.scope = policy.constraint_scope;
    caller = &policy;
    break;
  }
  snapshot.caller.owner = caller->constraint_owner;
  snapshot.caller.method = caller->constraint_owner_method.str();

  for (const Policy &policy : llvm::drop_begin(stack))
    snapshot.scope_chain.push_back(
        Constraint::GetScopeName(policy.constraint_scope));
  return snapshot;
}

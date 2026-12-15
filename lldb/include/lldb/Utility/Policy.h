//===----------------------------------------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLDB_UTILITY_POLICY_H
#define LLDB_UTILITY_POLICY_H

#include "lldb/Utility/Constraint.h"
#include "llvm/ADT/SmallVector.h"

#include <cassert>
#include <thread>

namespace lldb_private {

class Stream;

/// Describes what view of the process a thread should see and what
/// operations it is allowed to perform.
///
/// This replaces ad-hoc checks like CurrentThreadIsPrivateStateThread() with
/// a unified, composable mechanism. Code consults the current policy on the
/// per-thread PolicyStack instead of comparing host thread identities.
///
/// One motivating case is frame providers, which layer a public illusion on
/// top of the private unwinder stack. The private state thread must see the
/// raw unwinder frames, while public clients see the augmented view. Rather
/// than checking thread identity at every callsite, the private state thread
/// pushes Policy::CreatePrivateState() and the rest follows from the policy.
///
/// Every Policy is also tagged with a Constraint::Scope, which names the kind
/// of context it was pushed for and the constraints that apply there; see
/// Constraint.h. A scope is to a Policy what a class is to its instances: the
/// Policy is one such context on one thread. When LLDB pushes it to call user
/// code, the Policy also names that code as its owner, so that a violation can
/// be attributed to it.
struct Policy {
  /// What view of the process this thread sees.
  enum class View {
    Public,  ///< Provider-augmented frames, public state, public run lock.
    Private, ///< Parent (unwinder) frames, private state, private run lock.
  };

  /// What operations this thread is allowed to perform.
  /// Checked at specific callsites, not by the policy itself.
  ///
  /// TODO: These overlap with the constraints the policy's scope applies,
  /// which is why Constraints.td marks run-all-threads and try-all-threads as
  /// Existing. Each capability should become a constraint that the scopes that
  /// need it apply, checked at its chokepoint through
  /// Debugger::CheckConstraint, so that a Policy only carries its view, its
  /// scope, the constraints applied so far and its owner.
  struct Capabilities {
    bool can_evaluate_expressions = true;
    /// Whether expression evaluation may resume all threads to avoid
    /// deadlocks (e.g. when a lock is held by another thread).
    bool can_run_all_threads = true;
    /// Whether the expression runner may fall back to running all threads
    /// after a single-thread attempt times out.
    bool can_try_all_threads = true;
    bool can_run_breakpoint_actions = true;
    bool can_load_frame_providers = true;
    bool can_run_frame_recognizers = true;
    bool can_bypass_target_api_mutex = false;
  };

  /// Why a private-state policy is being pushed. Distinguishes a PST's
  /// ordinary private-state processing from a PST created to service
  /// RunThreadPlan expression evaluation, which must not run frame
  /// providers or recognizers (see StackFrameList::SelectMostRelevantFrame
  /// and Thread::GetStackFrameList).
  enum class PrivateStatePurpose {
    Default,
    RunningExpression,
  };

  View view = View::Public;
  Capabilities capabilities;

  /// The scope of the context this policy was pushed for.
  Constraint::Scope constraint_scope = Constraint::Scope::Base;
  /// The constraints applied so far: the ones this policy's scope applies,
  /// and every one the policies below it apply. A chokepoint only has to test
  /// the innermost policy's set, never walk the stack.
  Constraint::Set constraints_applied;
  /// The user code this policy was pushed for, or when it was pushed without
  /// any, the owner of the policy below it.
  Constraint::OwnerSP constraint_owner;
  /// The method of \c constraint_owner LLDB called when it pushed this policy,
  /// such as "handle_stop", or the module function, such as
  /// "__lldb_init_module", or empty when the owner is a function. It points at
  /// the string the pusher passed, which outlives this entry and every entry
  /// pushed above it, because the pusher pops the policy before its call
  /// returns.
  llvm::StringRef constraint_owner_method;
  /// The object this policy was pushed for, such as the Target that
  /// __lldb_module_added_to_target was given, or nullptr. It is only compared
  /// by identity, never dereferenced: a ByObject constraint this policy's scope
  /// applies only covers an operation on this object, or on every object when
  /// this is nullptr. It isn't inherited: each policy names its own.
  const void *constraint_subject = nullptr;

  bool AppliesConstraint(Constraint constraint) const {
    return constraints_applied.test(constraint.GetIndex());
  }

  /// @name Factories
  ///
  /// CreatePublicState is the baseline (returns default Policy{}). The
  /// transition factories below start from PolicyStack::Get().Current() and
  /// apply their named change on top.
  /// @{
  static Policy CreatePublicState();
  static Policy CreatePrivateState(
      PrivateStatePurpose purpose = PrivateStatePurpose::Default);
  static Policy CreatePublicStateRunningExpression();
  /// \p owner is the extension LLDB is calling, \p owner_method the method it
  /// is calling, and \p scope the extension's own, such as ScriptedHookCall
  /// for a scripted stop hook. Every scope LLDB calls an extension in applies
  /// run-all-threads and try-all-threads, which is what the capabilities this
  /// factory removes stand for.
  static Policy CreateScriptedExtensionCall(
      Constraint::OwnerSP owner = {},
      Constraint::Scope scope = Constraint::Scope::ScriptedExtensionCall,
      llvm::StringRef owner_method = {});
  /// A policy that only tags the current one with \p scope, \p owner,
  /// \p owner_method and \p subject, and adds the constraints \p scope
  /// applies. It never changes view or capabilities, so pushing one can't
  /// change what LLDB does.
  ///
  /// TODO: Observed scopes only exist because the other factories still set
  /// Capabilities, and LLDB must not change behavior where it pushes one.
  /// Once Capabilities are gone, the factories above only tag a policy with
  /// their scope, and CreatePrivateState sets its view, so this becomes the
  /// one way to push a scope and stops being "observed".
  static Policy CreateObservedScope(Constraint::Scope scope,
                                    Constraint::OwnerSP owner = {},
                                    llvm::StringRef owner_method = {},
                                    const void *subject = nullptr);
  /// @}

  void Dump(Stream &s) const;
};

/// Per-thread policy stack.
///
/// The stack lives in thread_local storage. Each thread has its own stack,
/// initialized with a default-constructed base entry that is never popped.
/// RAII guards (Guard) push and pop policies.
///
/// Policies are pushed via named factory methods (PushPrivateState, etc.)
/// that return an RAII Guard. Direct Push is private to prevent callers
/// from assembling arbitrary capability combinations.
///
/// For thread pool workers that don't inherit thread_local storage, the
/// policy must be passed into the lambda and pushed onto the worker
/// thread's stack when the task starts.
class PolicyStack {
public:
  static PolicyStack &Get();

  Policy Current() const;

  void Dump(Stream &s) const;

  /// RAII guard that pops a policy on destruction.
  ///
  /// A Guard is bound to the thread that created it: the policy stack lives
  /// in thread_local storage, so popping from a different thread would
  /// corrupt that thread's stack. Guards may be moved, but only on the
  /// owning thread; a cross-thread move or destruction is a fatal error.
  class Guard {
    friend class PolicyStack;

  public:
    ~Guard();
    Guard(Guard &&other);
    Guard &operator=(Guard &&other);

    Guard(const Guard &) = delete;
    Guard &operator=(const Guard &) = delete;

  private:
    Guard() : m_thread_id(std::this_thread::get_id()), m_active(true) {}
    std::thread::id m_thread_id;
    bool m_active = false;
  };

  /// All Push* methods delegate to the named static factories on Policy,
  /// which already inherit from Current(). So the pushed policy preserves
  /// existing stack state instead of resetting unrelated fields.

  [[nodiscard]] Guard
  PushPrivateState(Policy::PrivateStatePurpose purpose =
                       Policy::PrivateStatePurpose::Default) {
    Push(Policy::CreatePrivateState(purpose));
    return Guard();
  }

  [[nodiscard]] Guard PushPublicStateRunningExpression() {
    Push(Policy::CreatePublicStateRunningExpression());
    return Guard();
  }

  [[nodiscard]] Guard PushScriptedExtensionCall(
      Constraint::OwnerSP owner = {},
      Constraint::Scope scope = Constraint::Scope::ScriptedExtensionCall,
      llvm::StringRef owner_method = {}) {
    Push(Policy::CreateScriptedExtensionCall(std::move(owner), scope,
                                             owner_method));
    return Guard();
  }

  [[nodiscard]] Guard PushObservedScope(Constraint::Scope scope,
                                        Constraint::OwnerSP owner = {},
                                        llvm::StringRef owner_method = {},
                                        const void *subject = nullptr) {
    Push(Policy::CreateObservedScope(scope, std::move(owner), owner_method,
                                     subject));
    return Guard();
  }

  /// How many policies on the stack have \p scope, which is how deep that
  /// scope is nested on this thread. A chokepoint for a ByDepth constraint
  /// checks it once this passes the constraint's limit.
  size_t CountScopes(Constraint::Scope scope) const;

private:
  /// Capture reads the whole stack to take a snapshot of it.
  friend struct Constraint::ViolationSnapshot;

  void Push(Policy policy) { m_stack.push_back(std::move(policy)); }

  void Pop() {
    assert(!m_stack.empty() && "can't pop the base policy");
    m_stack.pop_back();
  }

  llvm::SmallVector<Policy> m_stack = {Policy{}};
};

} // namespace lldb_private

#endif // LLDB_UTILITY_POLICY_H

//===----------------------------------------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLDB_UTILITY_CONSTRAINT_H
#define LLDB_UTILITY_CONSTRAINT_H

#include "lldb/Utility/FileSpec.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringRef.h"

#include <bitset>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

// LLDB runs user code in many contexts during a debugging session: breakpoint
// callbacks before it shows a stop, frame providers while it builds a thread's
// frames, formatters when it shows a value. That code often doesn't run at a
// prompt, after the process fully stopped, but while LLDB is still preparing
// the stop, and some operations that are fine at the prompt aren't safe there,
// such as continuing the process while LLDB builds its frames. Users shouldn't
// have to guess which operations those are, so LLDB names the contexts code
// runs in, and writes down the rules for each.
//
// The rules are written with these terms:
// - A constraint names an operation that isn't permitted in some contexts,
//   with an explanation of why. A constraint such as control-process
//   disallows resuming, halting, detaching or killing the process. Each one is
//   a constant of the Constraint class, such as Constraint::ControlProcess.
// - A family groups the constraints that follow from the same rule of thumb.
//   Every constraint belongs to exactly one family, such as
//   process-state-change for control-process.
// - A rule of thumb is the one sentence a family boils down to, so that a
//   script author can remember it, such as "Leave the process where it is".
// - A fix is what LLDB tells the user to do instead of an operation that
//   isn't permitted. Every constraint has one, and a scope can have its own
//   for a constraint it applies, when the right advice depends on the context.
// - A scope names one kind of context, such as the private state thread or a
//   scripted stop hook's handle_stop, and lists the constraints that apply
//   there.
// - A Policy describes the context the current thread is in. When LLDB enters
//   a context, it pushes a Policy tagged with that context's scope on the
//   thread's PolicyStack, and pops it when it leaves.
// - The owner of a Policy is the user code LLDB called when it pushed it, such
//   as a stop hook's class, and the method it called. Policies LLDB pushes for
//   its own work have no owner.
// - A chokepoint is the function that every request for an operation goes
//   through, whichever API it came from, such as Process::Resume for
//   resuming the process. It checks the constraint that covers the operation
//   by calling Debugger::CheckConstraint.
// - A kind says how a chokepoint decides that an operation violates its
//   constraint: from the scopes on the thread's PolicyStack (ByContext), from
//   those scopes and the object the operation is on (ByObject), from how
//   deep the operation nests (ByDepth), or from the state of the thread,
//   whatever its scopes (ByThreadState). Constraints.td describes each one.
// - Code violates a constraint when it asks for the operation where the
//   constraint applies: in a context whose scope applies it or, for a
//   ByThreadState constraint, while the thread is in the state it names.
//
// Policies nest, and they don't shadow the ones below them: the constraints
// that apply to the current thread are the union of what every nested
// policy's scope applies, since an operation that isn't safe in a stop hook
// isn't safe in anything the stop hook calls either. Each Policy keeps that
// union in a Constraint::Set, so a chokepoint only tests one bit of the
// innermost Policy to tell whether its constraint applies. No scope applies a
// ByThreadState constraint: its chokepoint checks it whenever it finds the
// thread in the state the constraint names.
//
// When a chokepoint finds a violation, Debugger::CheckConstraint takes a
// snapshot of the thread's PolicyStack with
// Constraint::ViolationSnapshot::Capture: the innermost scope that applies the
// constraint, the owner of the Policy tagged with it, and the scopes on the
// stack. The snapshot is a copy, since those policies are popped as soon as
// the owner returns. Debugger::CheckConstraint then records the violation in
// the debugger's ConstraintRecorder, and depending on the
// constraint-enforcement setting, warns about it or refuses the operation, with
// the fix of the scope that applies the constraint, or the constraint's own.
//
// The rulebook, lldb/source/Utility/Constraints.td, lists the families, the
// constraints and the scopes. lldb-tblgen turns it into Constraints.inc, which
// this header and Constraint.cpp include.

namespace lldb_private {

/// A rule that disallows an operation in the contexts whose scope applies it,
/// LLDB's own included. Every constraint in the rulebook is a constant of this
/// class, such as Constraint::ControlProcess.
class Constraint {
public:
  /// The rulebook's constraints, in rulebook order.
  enum class ID : uint8_t {
#define LLDB_CONSTRAINT(Enum, Name, Family, Explanation, Fix, Kind, Existing)  \
  Enum,
#include "lldb/Utility/Constraints.inc"
  };

  /// The rulebook's families. Each constraint names its family, and
  /// GetFamilyMembers returns the constraints of a family.
  enum class Family : uint8_t {
#define LLDB_CONSTRAINT_FAMILY(Enum, Name, RuleOfThumb, Explanation) Enum,
#include "lldb/Utility/Constraints.inc"
  };

  /// The rulebook's scopes, so a violation can name the one that applies the
  /// constraint.
  enum class Scope : uint8_t {
#define LLDB_CONSTRAINT_SCOPE(Enum, Name) Enum,
#include "lldb/Utility/Constraints.inc"
  };

  /// How a chokepoint decides that an operation violates the constraint; see
  /// ConstraintKind in Constraints.td.
  enum class Kind : uint8_t { ByContext, ByObject, ByDepth, ByThreadState };

  static constexpr size_t kNumConstraints = 0
#define LLDB_CONSTRAINT(Enum, Name, Family, Explanation, Fix, Kind, Existing) +1
#include "lldb/Utility/Constraints.inc"
      ;

  static constexpr size_t kNumFamilies = 0
#define LLDB_CONSTRAINT_FAMILY(Enum, Name, RuleOfThumb, Explanation) +1
#include "lldb/Utility/Constraints.inc"
      ;

  static constexpr size_t kNumScopes = 0
#define LLDB_CONSTRAINT_SCOPE(Enum, Name) +1
#include "lldb/Utility/Constraints.inc"
      ;

  /// What the rulebook says about a constraint.
  struct Info {
    llvm::StringRef name;
    Family family;
    llvm::StringRef explanation;
    llvm::StringRef fix;
    Kind kind;
    /// The refusal predates the rulebook and is made by existing code, so
    /// Debugger::CheckConstraint only records violations of it. This goes away
    /// once that code refuses through the constraint instead.
    bool existing;
  };

  /// A set of constraints, indexed by GetIndex(): what a scope applies, or
  /// what a family contains.
  using Set = std::bitset<kNumConstraints>;

  /// The user code a Policy was pushed for, so a violation can name it. Today
  /// that code is always a script: kind is the kind of extension, such as the
  /// scripted interface's plugin name, name is its class or function name, and
  /// file is the script's file. The file is only known when LLDB can get it
  /// without calling into the script.
  struct Owner {
    std::string kind;
    std::string name;
    FileSpec file;
  };
  using OwnerSP = std::shared_ptr<const Owner>;

  /// The names of the scopes on a thread's PolicyStack, outermost first.
  using ScopeChain = llvm::SmallVector<llvm::StringRef, 4>;

  /// A snapshot of the current thread's PolicyStack, taken when a chokepoint
  /// finds a violation; defined below the class.
  struct ViolationSnapshot;

#define LLDB_CONSTRAINT(Enum, Name, Family, Explanation, Fix, Kind, Existing)  \
  static const Constraint Enum;
#include "lldb/Utility/Constraints.inc"

  constexpr Constraint(ID id) : m_id(id) {}

  constexpr ID GetID() const { return m_id; }
  constexpr size_t GetIndex() const { return static_cast<size_t>(m_id); }

  const Info &GetInfo() const;
  llvm::StringRef GetName() const { return GetInfo().name; }

  /// The fix to show when \p scope applies this constraint: the scope's own
  /// fix if the rulebook has one, otherwise the constraint's.
  llvm::StringRef GetFix(Scope scope) const;

  static std::optional<Constraint> FromName(llvm::StringRef name);

  static llvm::StringRef GetFamilyName(Family family);
  static llvm::StringRef GetFamilyRuleOfThumb(Family family);
  static llvm::StringRef GetFamilyExplanation(Family family);
  static std::optional<Family> GetFamilyFromName(llvm::StringRef name);
  static Set GetFamilyMembers(Family family);

  static llvm::StringRef GetScopeName(Scope scope);
  /// What \p scope applies by itself, from the rulebook: the constraints it
  /// lists, and the members of the families it lists.
  static Set GetAppliedBy(Scope scope);

  friend constexpr bool operator==(Constraint lhs, Constraint rhs) {
    return lhs.m_id == rhs.m_id;
  }
  friend constexpr bool operator!=(Constraint lhs, Constraint rhs) {
    return lhs.m_id != rhs.m_id;
  }
  friend constexpr bool operator<(Constraint lhs, Constraint rhs) {
    return lhs.m_id < rhs.m_id;
  }

private:
  ID m_id;
};

#define LLDB_CONSTRAINT(Enum, Name, Family, Explanation, Fix, Kind, Existing)  \
  inline constexpr Constraint Constraint::Enum{Constraint::ID::Enum};
#include "lldb/Utility/Constraints.inc"

/// A snapshot of the current thread's PolicyStack, taken when a chokepoint
/// finds a violation. It's a copy rather than a view of the stack, because the
/// policies it was taken from are popped as soon as their owner returns.
struct Constraint::ViolationSnapshot {
  explicit ViolationSnapshot(Constraint constraint) : constraint(constraint) {}

  Constraint constraint;

  /// Where the violation was found.
  struct Site {
    /// The chokepoint, such as "Process::Resume".
    llvm::StringRef chokepoint;
    /// The innermost SB method running on this thread, if any.
    std::string sb_entry;
  } site;

  /// The innermost scope that applies the constraint, or Base when none does,
  /// which is always the case for a ByThreadState constraint.
  Scope scope = Scope::Base;

  /// The code that violated the constraint.
  struct Caller {
    /// The owner of the Policy tagged with \c scope, or when no scope applies
    /// the constraint, the owner of the current Policy.
    OwnerSP owner;
    /// The method of the owner LLDB was calling, such as "handle_stop", or
    /// empty when the owner is a function.
    std::string method;
  } caller;

  /// The scopes of the policies on the stack when the snapshot was taken.
  ScopeChain scope_chain;

  /// Takes the snapshot from the current thread's PolicyStack. The caller
  /// fills in what the stack doesn't know, such as site.sb_entry. For a
  /// ByObject constraint, \p object is the object the operation is on: a
  /// policy pushed for another object doesn't apply the constraint to this
  /// one, so when every policy that would apply it was pushed for another
  /// object, scope is Base.
  static ViolationSnapshot Capture(Constraint constraint,
                                   llvm::StringRef chokepoint,
                                   const void *object = nullptr);
};

} // namespace lldb_private

#endif // LLDB_UTILITY_CONSTRAINT_H

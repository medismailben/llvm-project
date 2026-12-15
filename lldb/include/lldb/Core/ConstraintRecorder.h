//===----------------------------------------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLDB_CORE_CONSTRAINTRECORDER_H
#define LLDB_CORE_CONSTRAINTRECORDER_H

#include "lldb/Utility/Constraint.h"
#include "llvm/Support/JSON.h"

#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <tuple>
#include <vector>

namespace lldb_private {

/// How Debugger::CheckConstraint handles a violation, as set by the
/// constraint-enforcement and constraint-enforcement-overrides settings.
enum ConstraintEnforcement {
  /// Defer to the next level: a constraint's override defers to its family's,
  /// which defers to constraint-enforcement, which defers to
  /// LLDB_CONSTRAINT_ENFORCEMENT_DEFAULT.
  eConstraintEnforcementDefault,
  /// Ignore the violation.
  eConstraintEnforcementOff,
  /// Record the violation and let the operation go ahead silently.
  eConstraintEnforcementShadow,
  /// Record the violation, warn about it and let the operation go ahead.
  eConstraintEnforcementWarn,
  /// Record the violation and refuse the operation.
  eConstraintEnforcementError,
};

/// The setting value for \p enforcement, such as "shadow".
llvm::StringRef GetConstraintEnforcementName(ConstraintEnforcement enforcement);

/// Counts the constraint violations a debugger's chokepoints found, so they
/// can be reported in statistics, the constraints log channel and diagnostics.
///
/// Everything is done synchronously in Record, because the operation that
/// follows a violation may hang or crash LLDB.
class ConstraintRecorder {
public:
  /// One distinct violation, keyed by everything but the chokepoint, the SB
  /// method, the owner's file and the owner's method, which are those of the
  /// first time it was seen. The reporting mode is part of the key, so an
  /// attempt that was only recorded and one that was refused are separate
  /// entries.
  struct Entry {
    explicit Entry(Constraint constraint) : constraint(constraint) {}

    Constraint constraint;
    Constraint::Scope scope = Constraint::Scope::Base;
    std::string owner_kind;
    std::string owner_name;
    /// The file the owner came from, when it was known at the time.
    std::string owner_file;
    /// The method of the owner LLDB was calling, or empty when the owner is a
    /// function.
    std::string owner_method;
    /// The LLDB function that checked the constraint. It only means something
    /// to LLDB developers, so ToJSON and the log only include it in debug
    /// builds, where NDEBUG isn't defined.
    std::string chokepoint;
    std::string sb_entry;
    ConstraintEnforcement enforcement = eConstraintEnforcementShadow;
    uint64_t count = 0;

    llvm::json::Value ToJSON() const;
  };

  /// Count \p violation, which \p enforcement says how to handle, log it to
  /// the constraints log channel and add it to the diagnostics log. Returns
  /// whether this is the first time its key was seen.
  bool Record(const Constraint::ViolationSnapshot &violation,
              ConstraintEnforcement enforcement);

  /// The entries recorded so far, in the order they were first seen.
  std::vector<Entry> GetSnapshot() const;

private:
  using Key = std::tuple<Constraint, Constraint::Scope, std::string,
                         std::string, ConstraintEnforcement>;

  mutable std::mutex m_mutex;
  std::vector<Entry> m_entries;
  /// Index of each key's entry in m_entries.
  std::map<Key, size_t> m_index;
};

} // namespace lldb_private

#endif // LLDB_CORE_CONSTRAINTRECORDER_H

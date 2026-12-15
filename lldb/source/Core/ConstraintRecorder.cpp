//===----------------------------------------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "lldb/Core/ConstraintRecorder.h"
#include "lldb/Core/Diagnostics.h"
#include "lldb/Utility/LLDBLog.h"
#include "lldb/Utility/Log.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/Support/ErrorHandling.h"
#include "llvm/Support/raw_ostream.h"

#include <optional>

using namespace lldb_private;

llvm::StringRef
lldb_private::GetConstraintEnforcementName(ConstraintEnforcement enforcement) {
  switch (enforcement) {
  case eConstraintEnforcementDefault:
    return "default";
  case eConstraintEnforcementOff:
    return "off";
  case eConstraintEnforcementShadow:
    return "shadow";
  case eConstraintEnforcementWarn:
    return "warn";
  case eConstraintEnforcementError:
    return "error";
  }
  llvm_unreachable("unhandled constraint enforcement");
}

/// A one-line description of \p violation for the log and the diagnostics
/// log.
static std::string Describe(const Constraint::ViolationSnapshot &violation) {
  std::string description;
  llvm::raw_string_ostream os(description);
  const Constraint::Info &info = violation.constraint.GetInfo();
  os << "constraint " << Constraint::GetFamilyName(info.family) << " > "
     << info.name << " violated";
#ifndef NDEBUG
  os << " at " << violation.site.chokepoint;
#endif
  if (!violation.site.sb_entry.empty())
    os << " under " << violation.site.sb_entry;
  os << ": scope " << Constraint::GetScopeName(violation.scope);
  if (violation.caller.owner) {
    os << ", owner ";
    if (!violation.caller.owner->kind.empty())
      os << violation.caller.owner->kind << " ";
    os << "'" << violation.caller.owner->name << "'";
    if (!violation.caller.method.empty())
      os << " in " << violation.caller.method;
    if (violation.caller.owner->file)
      os << " from " << violation.caller.owner->file.GetPath();
  }
  if (!violation.scope_chain.empty())
    os << ", scopes " << llvm::join(violation.scope_chain, " > ");
  return description;
}

llvm::json::Value ConstraintRecorder::Entry::ToJSON() const {
  const Constraint::Info &info = constraint.GetInfo();
  llvm::json::Object object{
      {"constraint", info.name},
      {"family", Constraint::GetFamilyName(info.family)},
      {"scope", Constraint::GetScopeName(scope)},
      {"owner_kind", owner_kind},
      {"owner_name", owner_name},
      {"sb_entry", sb_entry},
      {"enforcement", GetConstraintEnforcementName(enforcement)},
      {"count", count},
  };
#ifndef NDEBUG
  object.try_emplace("chokepoint", chokepoint);
#endif
  if (!owner_file.empty())
    object.try_emplace("owner_file", owner_file);
  if (!owner_method.empty())
    object.try_emplace("owner_method", owner_method);
  return object;
}

bool ConstraintRecorder::Record(const Constraint::ViolationSnapshot &violation,
                                ConstraintEnforcement enforcement) {
  Key key{violation.constraint, violation.scope,
          violation.caller.owner ? violation.caller.owner->kind : std::string(),
          violation.caller.owner ? violation.caller.owner->name : std::string(),
          enforcement};

  uint64_t count = 0;
  bool inserted = false;
  {
    std::lock_guard<std::mutex> guard(m_mutex);
    auto [it, is_new] = m_index.try_emplace(key, m_entries.size());
    inserted = is_new;
    if (inserted) {
      Entry &new_entry = m_entries.emplace_back(violation.constraint);
      new_entry.scope = violation.scope;
      new_entry.owner_kind = std::get<2>(key);
      new_entry.owner_name = std::get<3>(key);
      if (violation.caller.owner)
        new_entry.owner_file = violation.caller.owner->file.GetPath();
      new_entry.owner_method = violation.caller.method;
      new_entry.chokepoint = violation.site.chokepoint.str();
      new_entry.sb_entry = violation.site.sb_entry;
      new_entry.enforcement = enforcement;
    }
    count = ++m_entries[it->second].count;
  }

  std::string description = Describe(violation);
  LLDB_LOG(GetLog(LLDBLog::Constraints), "{0} ({1}, count {2})", description,
           GetConstraintEnforcementName(enforcement), count);
  if (Diagnostics::Enabled())
    Diagnostics::Instance().Record(description);
  return inserted;
}

std::vector<ConstraintRecorder::Entry> ConstraintRecorder::GetSnapshot() const {
  std::lock_guard<std::mutex> guard(m_mutex);
  return m_entries;
}

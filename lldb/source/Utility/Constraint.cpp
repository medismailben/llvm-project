//===----------------------------------------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "lldb/Utility/Constraint.h"
#include "lldb/Utility/ConstraintError.h"
#include "llvm/ADT/StringSwitch.h"
#include "llvm/Support/ErrorHandling.h"

#include <cassert>
#include <iterator>

using namespace lldb_private;

char ConstraintError::ID;

namespace {
struct FamilyInfo {
  llvm::StringRef name;
  llvm::StringRef rule_of_thumb;
  llvm::StringRef explanation;
};
} // namespace

static const FamilyInfo g_family_infos[] = {
#define LLDB_CONSTRAINT_FAMILY(Enum, Name, RuleOfThumb, Explanation)           \
  {Name, RuleOfThumb, Explanation},
#include "lldb/Utility/Constraints.inc"
};

static const Constraint::Info g_constraint_infos[] = {
#define LLDB_CONSTRAINT(Enum, Name, FamilyEnum, Explanation, Fix, KindEnum,    \
                        Existing)                                              \
  {Name, Constraint::Family::FamilyEnum, Explanation,                          \
   Fix,  Constraint::Kind::KindEnum,     Existing},
#include "lldb/Utility/Constraints.inc"
};

static_assert(std::size(g_family_infos) == Constraint::kNumFamilies);
static_assert(std::size(g_constraint_infos) == Constraint::kNumConstraints);

const Constraint::Info &Constraint::GetInfo() const {
  assert(GetIndex() < std::size(g_constraint_infos) && "invalid constraint");
  return g_constraint_infos[GetIndex()];
}

std::optional<Constraint> Constraint::FromName(llvm::StringRef name) {
  return llvm::StringSwitch<std::optional<Constraint>>(name)
#define LLDB_CONSTRAINT(Enum, Name, Family, Explanation, Fix, Kind, Existing)  \
  .Case(Name, Constraint::Enum)
#include "lldb/Utility/Constraints.inc"
      .Default(std::nullopt);
}

static const FamilyInfo &GetFamilyInfo(Constraint::Family family) {
  size_t index = static_cast<size_t>(family);
  assert(index < std::size(g_family_infos) && "invalid family");
  return g_family_infos[index];
}

llvm::StringRef Constraint::GetFamilyName(Family family) {
  return GetFamilyInfo(family).name;
}

llvm::StringRef Constraint::GetFamilyRuleOfThumb(Family family) {
  return GetFamilyInfo(family).rule_of_thumb;
}

llvm::StringRef Constraint::GetFamilyExplanation(Family family) {
  return GetFamilyInfo(family).explanation;
}

std::optional<Constraint::Family>
Constraint::GetFamilyFromName(llvm::StringRef name) {
  return llvm::StringSwitch<std::optional<Family>>(name)
#define LLDB_CONSTRAINT_FAMILY(Enum, Name, RuleOfThumb, Explanation)           \
  .Case(Name, Family::Enum)
#include "lldb/Utility/Constraints.inc"
      .Default(std::nullopt);
}

Constraint::Set Constraint::GetFamilyMembers(Family family) {
  Set members;
#define LLDB_CONSTRAINT(Enum, Name, FamilyEnum, Explanation, Fix, Kind,        \
                        Existing)                                              \
  if (family == Family::FamilyEnum)                                            \
    members.set(Constraint::Enum.GetIndex());
#include "lldb/Utility/Constraints.inc"
  return members;
}

llvm::StringRef Constraint::GetScopeName(Scope scope) {
  switch (scope) {
#define LLDB_CONSTRAINT_SCOPE(Enum, Name)                                      \
  case Scope::Enum:                                                            \
    return Name;
#include "lldb/Utility/Constraints.inc"
  }
  llvm_unreachable("unhandled Constraint::Scope");
}

Constraint::Set Constraint::GetAppliedBy(Scope scope) {
  Set applied;
#define LLDB_CONSTRAINT_APPLIES(ScopeEnum, ConstraintEnum)                     \
  if (scope == Scope::ScopeEnum)                                               \
    applied.set(Constraint::ConstraintEnum.GetIndex());
#include "lldb/Utility/Constraints.inc"
  return applied;
}

llvm::StringRef Constraint::GetFix(Scope scope) const {
#define LLDB_CONSTRAINT_SCOPE_FIX(ScopeEnum, ConstraintEnum, Fix)              \
  if (scope == Scope::ScopeEnum && *this == Constraint::ConstraintEnum)        \
    return Fix;
#include "lldb/Utility/Constraints.inc"
  return GetInfo().fix;
}

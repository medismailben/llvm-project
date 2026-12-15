//===----------------------------------------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// This tablegen backend emits LLDB's constraint rulebook as the X-macros that
// Constraint.h and Constraint.cpp are built from.
//
//===----------------------------------------------------------------------===//

#include "LLDBTableGenBackends.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/TableGen/Error.h"
#include "llvm/TableGen/Record.h"
#include "llvm/TableGen/TableGenBackend.h"
#include <vector>

using namespace llvm;
using namespace lldb_private;

/// Return the definitions of \p ClassName in the order they appear in the .td
/// file, so the enums follow the rulebook rather than the alphabet.
static std::vector<const Record *>
getDefinitionsInOrder(const RecordKeeper &Records, StringRef ClassName) {
  std::vector<const Record *> Defs =
      Records.getAllDerivedDefinitions(ClassName).vec();
  llvm::sort(Defs, LessRecordByID());
  return Defs;
}

static StringRef getNonEmptyString(const Record *R, StringRef Field) {
  StringRef Value = R->getValueAsString(Field);
  if (Value.empty())
    PrintFatalError(R->getLoc(),
                    "'" + R->getName() + "' has an empty " + Field);
  return Value;
}

/// Names are looked up from settings and shown to users, so they must be
/// unique within their kind of record. Constraints and families share one set
/// of names, because a setting can name either.
static StringRef getUniqueName(const Record *R, StringSet<> &Seen) {
  StringRef Name = getNonEmptyString(R, "Name");
  if (!Seen.insert(Name).second)
    PrintFatalError(R->getLoc(),
                    "'" + R->getName() + "' reuses the name '" + Name + "'");
  return Name;
}

static void emitStringLiteral(StringRef Value, raw_ostream &OS) {
  OS << '"';
  OS.write_escaped(Value);
  OS << '"';
}

static void emitFamilies(ArrayRef<const Record *> Families, StringSet<> &Names,
                         raw_ostream &OS) {
  OS << "#ifdef LLDB_CONSTRAINT_FAMILY\n";
  for (const Record *R : Families) {
    OS << "LLDB_CONSTRAINT_FAMILY(" << R->getName() << ", ";
    emitStringLiteral(getUniqueName(R, Names), OS);
    OS << ", ";
    emitStringLiteral(getNonEmptyString(R, "RuleOfThumb"), OS);
    OS << ", ";
    emitStringLiteral(getNonEmptyString(R, "Explanation"), OS);
    OS << ")\n";
  }
  OS << "#undef LLDB_CONSTRAINT_FAMILY\n";
  OS << "#endif\n\n";
}

static void emitConstraints(ArrayRef<const Record *> Constraints,
                            StringSet<> &Names, raw_ostream &OS) {
  OS << "#ifdef LLDB_CONSTRAINT\n";
  for (const Record *R : Constraints) {
    // Kind is a ConstraintKind record, so TableGen already rejected anything
    // else, and its name is the Constraint::Kind enumerator.
    StringRef Kind = R->getValueAsDef("Kind")->getName();
    OS << "LLDB_CONSTRAINT(" << R->getName() << ", ";
    emitStringLiteral(getUniqueName(R, Names), OS);
    OS << ", " << R->getValueAsDef("Family")->getName() << ", ";
    emitStringLiteral(getNonEmptyString(R, "Explanation"), OS);
    OS << ", ";
    emitStringLiteral(getNonEmptyString(R, "Fix"), OS);
    OS << ", " << Kind << ", "
       << (R->getValueAsBit("Existing") ? "true" : "false") << ")\n";
  }
  OS << "#undef LLDB_CONSTRAINT\n";
  OS << "#endif\n\n";
}

static void emitScopes(ArrayRef<const Record *> Scopes, raw_ostream &OS) {
  StringSet<> Names;
  OS << "#ifdef LLDB_CONSTRAINT_SCOPE\n";
  for (const Record *R : Scopes) {
    OS << "LLDB_CONSTRAINT_SCOPE(" << R->getName() << ", ";
    emitStringLiteral(getUniqueName(R, Names), OS);
    OS << ")\n";
  }
  OS << "#undef LLDB_CONSTRAINT_SCOPE\n";
  OS << "#endif\n\n";
}

/// Whether \p Constraint is checked from the state of the current thread rather
/// than from a scope, so that no scope applies it.
static bool isByThreadState(const Record *Constraint) {
  return Constraint->getValueAsDef("Kind")->getName() == "ByThreadState";
}

/// The constraints \p Scope applies: the ones in its Applies list, then the
/// members of each family in its AppliesFamilies list, in rulebook order.
/// The generated tables only list constraints, so a scope that applies a
/// family applies exactly the family's members.
static std::vector<const Record *>
getAppliedConstraints(const Record *Scope,
                      ArrayRef<const Record *> Constraints) {
  std::vector<const Record *> Applied;
  SmallPtrSet<const Record *, 8> Seen;
  for (const Record *Target : Scope->getValueAsListOfDefs("Applies")) {
    if (isByThreadState(Target))
      PrintFatalError(Scope->getLoc(),
                      "'" + Scope->getName() + "' applies '" +
                          Target->getName() +
                          "', which is checked on every thread, not by scopes");
    if (!Seen.insert(Target).second)
      PrintFatalError(Scope->getLoc(), "'" + Scope->getName() + "' applies '" +
                                           Target->getName() + "' twice");
    Applied.push_back(Target);
  }
  SmallPtrSet<const Record *, 8> SeenFamilies;
  for (const Record *Family : Scope->getValueAsListOfDefs("AppliesFamilies")) {
    if (!SeenFamilies.insert(Family).second)
      PrintFatalError(Scope->getLoc(), "'" + Scope->getName() + "' applies '" +
                                           Family->getName() + "' twice");
    for (const Record *Target : Constraints) {
      // A ByThreadState member is checked on every thread already.
      if (Target->getValueAsDef("Family") != Family || isByThreadState(Target))
        continue;
      if (!Seen.insert(Target).second)
        PrintFatalError(Scope->getLoc(), "'" + Scope->getName() +
                                             "' applies '" + Target->getName() +
                                             "' by itself and through '" +
                                             Family->getName() + "'");
      Applied.push_back(Target);
    }
  }
  return Applied;
}

static void emitApplies(ArrayRef<const Record *> Scopes,
                        ArrayRef<const Record *> Constraints, raw_ostream &OS) {
  OS << "#ifdef LLDB_CONSTRAINT_APPLIES\n";
  for (const Record *Scope : Scopes)
    for (const Record *Target : getAppliedConstraints(Scope, Constraints))
      OS << "LLDB_CONSTRAINT_APPLIES(" << Scope->getName() << ", "
         << Target->getName() << ")\n";
  OS << "#undef LLDB_CONSTRAINT_APPLIES\n";
  OS << "#endif\n\n";
}

static void emitScopeFixes(ArrayRef<const Record *> Scopes,
                           ArrayRef<const Record *> Constraints,
                           raw_ostream &OS) {
  OS << "#ifdef LLDB_CONSTRAINT_SCOPE_FIX\n";
  for (const Record *Scope : Scopes) {
    std::vector<const Record *> Applies =
        getAppliedConstraints(Scope, Constraints);
    SmallPtrSet<const Record *, 8> Seen;
    for (const Record *Fix : Scope->getValueAsListOfDefs("Fixes")) {
      const Record *Target = Fix->getValueAsDef("Target");
      // A fix is only ever shown for a constraint the scope applies itself.
      if (!is_contained(Applies, Target))
        PrintFatalError(Scope->getLoc(),
                        "'" + Scope->getName() + "' has a fix for '" +
                            Target->getName() + "', which it doesn't apply");
      if (!Seen.insert(Target).second)
        PrintFatalError(Scope->getLoc(), "'" + Scope->getName() +
                                             "' has two fixes for '" +
                                             Target->getName() + "'");
      OS << "LLDB_CONSTRAINT_SCOPE_FIX(" << Scope->getName() << ", "
         << Target->getName() << ", ";
      emitStringLiteral(getNonEmptyString(Fix, "Fix"), OS);
      OS << ")\n";
    }
  }
  OS << "#undef LLDB_CONSTRAINT_SCOPE_FIX\n";
  OS << "#endif\n\n";
}

void lldb_private::EmitConstraintDefs(const RecordKeeper &Records,
                                      raw_ostream &OS) {
  emitSourceFileHeader("Constraint definitions for LLDB.", OS, Records);

  std::vector<const Record *> Constraints =
      getDefinitionsInOrder(Records, "Constraint");
  std::vector<const Record *> Scopes = getDefinitionsInOrder(Records, "Scope");
  StringSet<> Names;
  emitFamilies(getDefinitionsInOrder(Records, "ConstraintFamily"), Names, OS);
  emitConstraints(Constraints, Names, OS);
  emitScopes(Scopes, OS);
  emitApplies(Scopes, Constraints, OS);
  emitScopeFixes(Scopes, Constraints, OS);
}

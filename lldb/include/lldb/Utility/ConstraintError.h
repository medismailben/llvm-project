//===----------------------------------------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLDB_UTILITY_CONSTRAINTERROR_H
#define LLDB_UTILITY_CONSTRAINTERROR_H

#include "llvm/ADT/StringRef.h"
#include "llvm/Support/Error.h"

#include <string>

namespace lldb_private {

/// The error Debugger::CheckConstraint returns when LLDB refuses an operation
/// that violates a constraint. Its message is the one the caller should show,
/// and GetDetailedMessage() always returns the full explanation: why the
/// operation isn't permitted, the owner responsible and what to do instead.
class ConstraintError : public llvm::ErrorInfo<ConstraintError> {
public:
  static char ID;

  ConstraintError(std::string message, std::string detailed_message)
      : m_message(std::move(message)),
        m_detailed_message(std::move(detailed_message)) {}

  llvm::StringRef GetDetailedMessage() const { return m_detailed_message; }

  void log(llvm::raw_ostream &OS) const override { OS << m_message; }

  std::error_code convertToErrorCode() const override {
    return llvm::inconvertibleErrorCode();
  }

private:
  std::string m_message;
  std::string m_detailed_message;
};

} // namespace lldb_private

#endif // LLDB_UTILITY_CONSTRAINTERROR_H

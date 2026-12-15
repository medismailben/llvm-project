//===-- Instrumentation.cpp -----------------------------------------------===//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "lldb/Utility/Instrumentation.h"
#include "lldb/Utility/LLDBLog.h"
#include "llvm/Support/Signposts.h"

#include <cstdio>
#include <cstdlib>
#include <limits>
#include <thread>

using namespace lldb_private;
using namespace lldb_private::instrumentation;

// Whether we're currently across the API boundary.
static thread_local bool g_global_boundary = false;

// The innermost SB API method running on this thread.
static thread_local llvm::StringRef g_current_func;

// Instrument SB API calls with signposts when supported.
static llvm::ManagedStatic<llvm::SignpostEmitter> g_api_signposts;

Instrumenter::Instrumenter(llvm::StringRef pretty_func,
                           std::string &&pretty_args)
    : m_pretty_func(pretty_func), m_previous_func(g_current_func) {
  g_current_func = m_pretty_func;
  if (!g_global_boundary) {
    g_global_boundary = true;
    m_local_boundary = true;
    g_api_signposts->startInterval(this, m_pretty_func);
  }
  LLDB_LOG(GetLog(LLDBLog::API), "[{0}] {1} ({2})",
           m_local_boundary ? "external" : "internal", m_pretty_func,
           pretty_args);
}

Instrumenter::~Instrumenter() {
  g_current_func = m_previous_func;
  if (m_local_boundary) {
    g_global_boundary = false;
    g_api_signposts->endInterval(this, m_pretty_func);
  }
}

std::string lldb_private::instrumentation::GetQualifiedFunctionName(
    llvm::StringRef pretty_func) {
  // The name is the last token before the parameter list, except that a
  // conversion operator's name contains a space of its own.
  llvm::StringRef name =
      pretty_func.take_until([](char c) { return c == '('; }).rtrim();
  size_t name_end = name.rfind("::operator ");
  if (name_end == llvm::StringRef::npos)
    name_end = name.size();
  size_t space = name.rfind(' ', name_end);
  if (space != llvm::StringRef::npos)
    name = name.drop_front(space + 1);
  // Pointer and reference return types are glued to the name.
  name = name.ltrim("*&");
  name.consume_front("lldb::");
  return name.str();
}

std::string lldb_private::instrumentation::GetCurrentAPIMethod() {
  if (g_current_func.empty())
    return {};
  return GetQualifiedFunctionName(g_current_func);
}

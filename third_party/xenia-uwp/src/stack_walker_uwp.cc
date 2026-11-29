/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2017 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */
// Tiramisu UWP build: replaces stack_walker_win.cc, which needs dbghelp's
// StackWalk64 / SymFromAddr (desktop partition only). Xenia's Processor
// already runs without a stack walker (it disables --debug), exactly as on
// POSIX. Only the interactive debugger's pause/step paths use one.

#include "xenia/cpu/stack_walker.h"

#include "xenia/base/logging.h"

namespace xe {
namespace cpu {

std::unique_ptr<StackWalker> StackWalker::Create(backend::CodeCache* code_cache) {
  XELOGI("Stack walker not available in the Tiramisu UWP build (debugger off)");
  return nullptr;
}

}  // namespace cpu
}  // namespace xe

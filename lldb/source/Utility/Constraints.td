//===----------------------------------------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// LLDB's constraint rulebook: which operations aren't safe in which kinds of
// context, why, and what to do instead. lldb/include/lldb/Utility/Constraint.h
// defines the terms used here.
//
// The rulebook has four kinds of records:
// - A ConstraintFamily groups the constraints that follow from the same rule
//   of thumb.
// - A Constraint names an operation that isn't permitted, with its family,
//   its explanation, its fix and its kind.
// - A ConstraintKind says how a chokepoint decides that an operation violates
//   a constraint.
// - A Scope names a kind of context LLDB pushes a Policy for, whether for its
//   own work, such as the private state thread, or for user code it calls,
//   and lists the constraints it applies, with its own fixes.
//
// lldb-tblgen -gen-lldb-constraint-defs turns this file into Constraints.inc,
// which Constraint.h and Constraint.cpp include.
//
//===----------------------------------------------------------------------===//

// A group of constraints that follow from the same rule of thumb. A family
// doesn't list its members: each Constraint names its family, and the backend
// works out the members of each family, which Constraint::GetFamilyMembers
// returns. Most families are named for what their constraints catch, such as
// process-state-change or extension-reentry, and target-ownership for what
// LLDB protects.
class ConstraintFamily<string name> {
  string Name = name;
  // The rule of thumb, as a sentence a script author can remember, such as
  // "Leave the process where it is".
  string RuleOfThumb = "";
  // Why the family's constraints exist, in the same form as a constraint's
  // Explanation.
  string Explanation = "";
}

// How a chokepoint decides that an operation violates a constraint:
// - ByContext: a scope on the current thread's PolicyStack applies the
//   constraint, whatever the operation is on. For instance, an OS plugin
//   can't evaluate an expression LLDB has to JIT, in any process.
// - ByObject: a scope applies the constraint to one object, the one its
//   policy was pushed for, and the chokepoint passes the object the operation
//   is on to Debugger::CheckConstraint. A policy pushed for no object applies
//   the constraint to every object. For instance, selecting the target that
//   __lldb_module_added_to_target was given is a violation, while selecting a
//   target it created isn't.
// - ByDepth: the operation nests, and this thread nested it deeper than a
//   limit allows, for instance a module that imports itself from
//   __lldb_init_module. The chokepoint only checks the constraint past its
//   limit, so a scope that applies it bounds the nesting rather than refusing
//   it.
// - ByThreadState: the current thread is in a state that makes the operation
//   unsafe, whatever scopes it is in, for instance it holds a lock the
//   operation needs. No scope applies such a constraint: the chokepoint checks
//   it on every thread, when it finds the thread in that state.
class ConstraintKind;
def ByContext : ConstraintKind;
def ByObject : ConstraintKind;
def ByDepth : ConstraintKind;
def ByThreadState : ConstraintKind;

class Constraint<string name, ConstraintFamily family> {
  string Name = name;
  ConstraintFamily Family = family;
  // Why the operation is unsafe where the constraint applies, as a sentence
  // fragment that follows "not permitted here: ".
  string Explanation = "";
  // What to do instead, used unless the applying scope has its own fix.
  string Fix = "";
  ConstraintKind Kind = ByContext;
  // The refusal predates the rulebook: the code that refuses it stays where
  // it is, and the rulebook only names it so its refusals can be recorded.
  // This is temporary: once that code refuses through the constraint instead,
  // like run-all-threads in Process::RunThreadPlan, this flag goes away.
  bit Existing = 0;
}

// What a violation tells the user to do instead. A fix can come from two
// places, from most to least specific, and LLDB shows the first one there is:
// - The applying scope's ScopeFix for that constraint. The same operation can
//   need different advice depending on where it runs: a stop hook that wants
//   the process to keep running returns False from handle_stop, while a
//   scripted process reports state changes from resume().
// - Otherwise, the constraint's own Fix, which holds wherever the constraint
//   applies.
class ScopeFix<Constraint target, string fix> {
  Constraint Target = target;
  string Fix = fix;
}

// A kind of context LLDB pushes a Policy for, and the constraints it applies.
// Policies nest without shadowing the ones below them, so a Policy tagged
// with a scope applies the constraints its scope lists, and every constraint
// the policies below it apply.
class Scope<string name> {
  string Name = name;
  // What the scope is for, as a script author would name it, such as "a
  // scripted stop hook's handle_stop". The scopes LLDB pushes for its own work
  // have none.
  string Summary = "";
  list<Constraint> Applies = [];
  // Applying a family applies exactly its members, as if Applies listed them,
  // except its ByThreadState members, which no scope applies.
  list<ConstraintFamily> AppliesFamilies = [];
  list<ScopeFix> Fixes = [];
}

//===----------------------------------------------------------------------===//
// Families
//===----------------------------------------------------------------------===//

def ProcessStateChange : ConstraintFamily<"process-state-change"> {
  let RuleOfThumb = "Leave the process where it is";
  let Explanation = "the code LLDB called runs in the middle of work that "
                    "needs the process to stay where it is, and running, "
                    "stopping or tearing down the process from there changes "
                    "the state LLDB asked the code about";
}

def ExtensionReentry : ConstraintFamily<"extension-reentry"> {
  let RuleOfThumb = "Don't call back into yourself";
  let Explanation = "asking LLDB for what the code is producing, or running "
                    "the same command or module again, calls the code again "
                    "from inside itself";
}

def ExtensionAlteration : ConstraintFamily<"extension-alteration"> {
  let RuleOfThumb = "Don't alter what LLDB is using";
  let Explanation = "LLDB is accessing or using an object while it runs the "
                    "code, and changing or freeing that object from there "
                    "pulls it out from under LLDB";
}

def BoundaryCrossing : ConstraintFamily<"boundary-crossing"> {
  let RuleOfThumb = "Use what you were given";
  let Explanation = "the target, process and objects LLDB hands the code are "
                    "the ones it works for, and other targets and the current "
                    "selection belong to the user, an IDE or another script";
}

def TargetOwnership : ConstraintFamily<"target-ownership"> {
  let RuleOfThumb = "Register things where they belong";
  let Explanation = "the code wasn't given a target, so it can't know which "
                    "target the entities it registers, such as stop hooks or "
                    "frame providers, belong to";
}

def UserInteraction : ConstraintFamily<"user-interaction"> {
  let RuleOfThumb = "Don't ask the user";
  let Explanation = "nobody may be there to answer, and a confirmation prompt "
                    "can take the user's next command as its answer";
}

//===----------------------------------------------------------------------===//
// Constraints
//===----------------------------------------------------------------------===//

def ControlProcess : Constraint<"control-process", ProcessStateChange> {
  let Explanation = "the code LLDB called is in the middle of something that "
                    "needs the process to stay where it is, and resuming or "
                    "tearing it down from there can hang LLDB or change the "
                    "state it was asked to describe";
  let Fix = "return, and let the user or a command resume the process";
}

def RunAllThreads : Constraint<"run-all-threads", ProcessStateChange> {
  let Explanation = "running the other threads changes the state LLDB asked "
                    "the code to work with, and the expression can deadlock "
                    "waiting on one of them";
  let Fix = "keep the expression on the current thread, and set a timeout if "
            "it might block";
  let Existing = 1;
}

def TryAllThreads : Constraint<"try-all-threads", ProcessStateChange> {
  let Explanation = "retrying on all threads changes the state LLDB asked the "
                    "code to work with";
  let Fix = "keep the expression on the current thread, and set a timeout if "
            "it might block";
  let Existing = 1;
}

def JITExpressions : Constraint<"jit-expressions", ProcessStateChange> {
  let Explanation = "an expression LLDB has to JIT runs code in the process, "
                    "which resumes it even when only one thread runs, while "
                    "LLDB is still building the threads or frames the code "
                    "was asked to describe";
  let Fix = "read the values from memory instead, for example with "
            "SBTarget::CreateValueFromAddress";
}

// The chokepoint checks it on every thread, for scripts, LLDB's own code and
// SB API clients alike, when the thread already holds the run lock that the
// operation needs.
def RunLockHeld : Constraint<"run-lock-held", ProcessStateChange> {
  let Explanation = "an SB call further up this thread's stack holds the "
                    "process's run lock while it reads the process's state, "
                    "and resuming needs the same lock, so the thread would "
                    "wait for itself";
  let Fix = "resume after that SB call returns, from a command or from another "
            "thread";
  let Kind = ByThreadState;
}

def ExceedNestingLimit : Constraint<"exceed-nesting-limit", ExtensionReentry> {
  let Explanation = "module imports nested this deep on one thread are most "
                    "likely a module importing itself, which runs its "
                    "__lldb_init_module again without end";
  let Fix = "import other modules only, never the one being imported";
  let Kind = ByDepth;
}

def DestroyOwner : Constraint<"destroy-owner", ExtensionAlteration> {
  let Explanation = "LLDB is still using the target, debugger or command that "
                    "runs the code, and deleting it frees memory LLDB is about "
                    "to use";
  let Fix = "delete it from a command, after the code returns";
  let Kind = ByObject;
}

def AccessTarget : Constraint<"access-target", BoundaryCrossing> {
  let Explanation = "the code works for the target LLDB handed it, if any, and "
                    "the debugger's other targets, the selected one included, "
                    "belong to the user, an IDE or another script";
  let Fix = "work with the target you were given and the targets you create, "
            "and keep the SBTarget objects you need in your own variables";
}

def ChangeSelection : Constraint<"change-selection", BoundaryCrossing> {
  let Explanation = "the user or an IDE decides which target, thread and frame "
                    "are selected, and LLDB may still be deciding which thread "
                    "and frame are current, so changing the selection sends "
                    "the user's next command somewhere they didn't pick";
  let Fix = "leave the selection to the user";
  let Kind = ByObject;
}

def AddToTarget : Constraint<"add-to-target", TargetOwnership> {
  let Explanation = "stop hooks, module hooks, frame providers and scripted "
                    "processes each belong to one target, so without one they "
                    "land on whichever target is selected, or on the dummy "
                    "target, which copies stop hooks into every target created "
                    "after that";
  let Fix = "add it from __lldb_module_added_to_target, which is handed the "
            "target it is for";
}

def PromptUser : Constraint<"prompt-user", UserInteraction> {
  let Explanation = "nobody may be there to answer, and a confirmation prompt "
                    "can take the user's next command as its answer";
  let Fix = "pass -f to commands that ask for confirmation, and give commands "
            "their input as arguments, such as breakpoint command add -o, so "
            "they don't open an editor";
}

//===----------------------------------------------------------------------===//
// Scopes
//===----------------------------------------------------------------------===//

def Base : Scope<"base">;

def PrivateState : Scope<"private-state"> {
  let Applies = [ControlProcess];
  let Fixes = [ScopeFix<ControlProcess,
                        "the private state thread is the one that would have "
                        "to acknowledge the request; do it from a command "
                        "after the stop">];
}

def PrivateStateRunningExpression : Scope<"private-state-running-expression">;

def PublicStateRunningExpression : Scope<"public-state-running-expression">;

// The scopes of the policies LLDB pushes when it calls a scripted extension's
// methods. A script runs while LLDB is in the middle of something, such as
// handling a stop or building a thread list, so it can't control the process,
// and the expressions it runs can't run every thread. Each scope that derives
// from it is for an extension whose advice differs, and adds its own ScopeFix.
class ScriptedExtensionScope<string name> : Scope<name> {
  let Applies = [ControlProcess, RunAllThreads, TryAllThreads];
}

// Any scripted extension's methods, unless a scope below is more specific.
def ScriptedExtensionCall : ScriptedExtensionScope<"scripted-extension-call"> {
  let Summary = "the methods of other scripted extensions, such as a frame "
                "provider, a breakpoint resolver or a scripted thread plan";
}

// The handle_stop method of a scripted stop hook, one added with target
// stop-hook add -P or target hook add -P. It only exists for its fix: a stop
// hook that wants the process to keep running doesn't resume it, it returns
// False from handle_stop, and LLDB resumes the process once every stop hook
// has run. The hook's other methods, such as handle_module_loaded, run in
// scripted-extension-call.
def ScriptedHookCall : ScriptedExtensionScope<"scripted-hook-call"> {
  let Summary = "a scripted stop hook's handle_stop";
  let Fixes = [ScopeFix<ControlProcess,
                        "to keep the process running after a stop, return "
                        "False from handle_stop, or add the stop hook with "
                        "--auto-continue">];
}

// A scripted process's methods run while LLDB is resuming, stopping or
// describing that process. Whoever launched the process continues it, for
// example a user who launched it with eLaunchFlagStopAtEntry, a command, or
// the scripted platform that launched it. resume() reports the new state with
// ForceScriptedState instead of resuming a process itself.
def ScriptedProcessCall : ScriptedExtensionScope<"scripted-process-call"> {
  let Summary = "a scripted process's methods";
  let Fixes = [ScopeFix<ControlProcess,
                        "report state changes with ForceScriptedState from "
                        "resume(), and let whoever launched the process "
                        "continue it">];
}

// OS plugins and scripted frames describe threads and frames to LLDB while it
// builds the thread list or a backtrace, often while it handles a stop. Running
// code, even on one thread, resumes the process in the middle of that, so they
// apply all of process-state-change, jit-expressions included.
def OSPluginCall : Scope<"os-plugin-call"> {
  let Summary = "an OS plugin's methods";
  let AppliesFamilies = [ProcessStateChange];
}

// A scripted thread's methods run while LLDB builds its scripted process's
// thread list or works out why that process stopped, so, like the scripted
// process, it leaves resuming to whoever launched the process. It doesn't
// apply jit-expressions: LLDB can't allocate memory in a scripted process, so
// it never runs code there, and the check could only catch a process the
// script wraps, which it may run.
def ScriptedThreadCall : ScriptedExtensionScope<"scripted-thread-call"> {
  let Summary = "a scripted thread's methods";
  let Fixes = [ScopeFix<ControlProcess,
                        "return your answer, and let whoever launched the "
                        "process continue it">];
}

def ScriptedFrameCall : Scope<"scripted-frame-call"> {
  let Summary = "a scripted frame's methods";
  let AppliesFamilies = [ProcessStateChange];
}

// Classic Python breakpoint and watchpoint callback functions, which don't go
// through ScriptedPythonInterface. Both say whether the process keeps running
// through their return value.
def BreakpointCallback : Scope<"breakpoint-callback"> {
  let Summary = "a breakpoint or watchpoint callback function";
  let Applies = [ControlProcess];
  let Fixes = [ScopeFix<ControlProcess,
                        "return False from the callback to keep the process "
                        "running">];
}

// Classic Python formatting callbacks, which don't go through
// ScriptedPythonInterface: summary functions, ${script.*} format keywords and
// formatter recognizer functions. Nothing they return keeps the process
// running, so they get the constraint's own fix.
def FormatterCallback : Scope<"formatter-callback"> {
  let Summary = "a summary function, a ${script.*} format keyword or a "
                "formatter recognizer function";
  let Applies = [ControlProcess];
}

// The thread running a stop's actions and stop hooks. Breakpoint command lists
// may still end with continue, so this scope applies nothing by itself; the
// policies pushed inside it for scripts do.
def HandlingStop : Scope<"handling-stop">;

// A module's __lldb_init_module, which LLDB calls every time the module is
// imported: by command script import, from .lldbinit, when it loads a dSYM's
// script into a target, and when it creates an OS plugin. It is handed the
// debugger and nothing else, so it can't know which target the module is for:
// what belongs to a target goes in __lldb_module_added_to_target, and the
// debugger's targets, their selection and their processes are off limits.
// Importing other modules from here runs their __lldb_init_module inside this
// one, so exceed-nesting-limit bounds how deep that goes.
def ModuleInitCall : Scope<"module-init-call"> {
  let Summary = "a module's __lldb_init_module";
  let Applies = [ControlProcess, AddToTarget, AccessTarget, ChangeSelection,
                 PromptUser, ExceedNestingLimit];
  let Fixes = [ScopeFix<ControlProcess,
                        "resume, stop or kill the process from a command or "
                        "from your own thread">,
               ScopeFix<AccessTarget,
                        "do target specific work in "
                        "__lldb_module_added_to_target, which is handed the "
                        "target it is for">,
               ScopeFix<ChangeSelection,
                        "leave the selection to the user; "
                        "__lldb_module_added_to_target may select the targets "
                        "it creates">,
               ScopeFix<PromptUser,
                        "modules are often imported at startup, before anyone "
                        "can answer; pass -f to commands that ask for "
                        "confirmation, and give commands their input as "
                        "arguments">];
}

// A dSYM script's __lldb_module_added_to_target, which LLDB calls once for each
// target that loads the module: while target create loads the executable,
// before there is a process; while LLDB attaches to a process or loads a core
// file; and while it handles a library the process loads, on the thread that
// delivers process events. The target it is handed is the one it works for,
// along with the targets it creates. LLDB is still loading the module into
// that target, so its policy is pushed for it: the target can't be selected or
// deleted from here, nor a thread or frame of its process, while the targets
// the script creates can. Work on the process goes in a stop hook.
def ModuleAddedToTargetCall : Scope<"module-added-to-target-call"> {
  let Summary = "a dSYM script's __lldb_module_added_to_target";
  let Applies = [ControlProcess, AccessTarget, ChangeSelection, DestroyOwner,
                 PromptUser];
  let Fixes = [ScopeFix<ControlProcess,
                        "add a stop hook to the target you were given, and do "
                        "the process work from its handle_stop">,
               ScopeFix<ChangeSelection,
                        "work with the target you were given, and leave the "
                        "selection of it and of its process to the user">,
               ScopeFix<DestroyOwner, "delete the target from a command, after "
                                      "__lldb_module_added_to_target returns">];
}

// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "script/Value.h"

#include <memory>
#include <string>
#include <vector>

namespace ocim::script {

class Interpreter;

/// The engine's basic functions, the ones every script may use: text, lists,
/// maths, conversions, files (names as GSystem.dll lists them).
void installLibrary(Interpreter& in);

/// Methods every object has: className, hasMember, getMember, listMembers,
/// and for scripts getVariable, setVariable, listVariables, mergeVariables,
/// getFunction, exportVariables, exportVariablesTo. False when `name` is none.
bool commonMethod(Interpreter& in, const std::shared_ptr<Object>& object, const std::string& name, const std::vector<Value>& args,
                  Value& result);

/// A value as script text, so that loading the text gives it back.
std::string toSource(const Value& value);

} // namespace ocim::script

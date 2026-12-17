// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "script/Ast.h"

#include <stdexcept>
#include <string>
#include <string_view>

namespace ocim::script {

struct ParseError : std::runtime_error {
    int line;
    ParseError(const std::string& path, int l, const std::string& what)
        : std::runtime_error(path + ":" + std::to_string(l) + ": " + what), line(l) {}
};

/// Reads a .script file of the game into its tree. Throws ParseError.
Program parse(std::string_view source, std::string path = "");

} // namespace ocim::script

/*
 Copyright (C) 2025 Kristian Duske

 This file is part of TrenchBroom.

 TrenchBroom is free software: you can redistribute it and/or modify
 it under the terms of the GNU General Public License as published by
 the Free Software Foundation, either version 3 of the License, or
 (at your option) any later version.

 TrenchBroom is distributed in the hope that it will be useful,
 but WITHOUT ANY WARRANTY; without even the implied warranty of
 MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 GNU General Public License for more details.

 You should have received a copy of the GNU General Public License
 along with TrenchBroom. If not, see <http://www.gnu.org/licenses/>.
 */

#pragma once

#include "kd/overload.h"

#include <fmt/format.h>

#include <stdexcept>
#include <string>
#include <utility>
#include <variant>

namespace tb::mcp
{

/**
 * Thrown by command implementations to report a failure to the client. The message is
 * passed through verbatim, so it should read like an explanation an agent can act on.
 */
class McpError : public std::runtime_error
{
public:
  explicit McpError(const std::string& message);
};

template <typename... Args>
[[noreturn]] void throwMcpError(fmt::format_string<Args...> format, Args&&... args)
{
  throw McpError{fmt::format(format, std::forward<Args>(args)...)};
}

/**
 * Turns a failed `tb::Result` into an McpError carrying the underlying message, so a
 * client sees why TrenchBroom refused the operation rather than a bare "failed".
 */
template <typename ResultType>
void requireSuccess(const ResultType& result, const std::string& context)
{
  if (result.is_error())
  {
    std::visit(
      [&](const auto& e) { throwMcpError("{}: {}", context, e.msg); }, result.error());
  }
}

template <typename ResultType>
auto requireValue(ResultType result, const std::string& context)
{
  requireSuccess(result, context);
  return std::move(result).value();
}

} // namespace tb::mcp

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

#include "mcp/McpCommands.h"

#include "mcp/McpArgs.h"
#include "mcp/McpError.h"

#include "kd/string_compare.h"
#include "kd/string_utils.h"

#include <algorithm>
#include <optional>
#include <utility>

namespace tb::mcp
{
namespace
{

/**
 * The parameter names a command declares, or nullopt when its hint is prose - a few
 * commands document that they also take another command's whole filter, so their
 * parameter set is open and cannot be checked.
 */
std::optional<std::vector<std::string>> declaredParameters(const std::string& hint)
{
  const auto trimmed = [](std::string_view value) {
    const auto first = value.find_first_not_of(" \t");
    if (first == std::string_view::npos)
    {
      return std::string{};
    }
    const auto last = value.find_last_not_of(" \t?");
    return last == std::string_view::npos || last < first
             ? std::string{}
             : std::string{value.substr(first, last - first + 1)};
  };

  auto names = std::vector<std::string>{};
  for (const auto& part : kdl::str_split(hint, ",|"))
  {
    auto name = trimmed(part);
    if (name.empty())
    {
      continue;
    }
    // A hint like "plus any query.nodes filter" says the parameter set is open.
    if (name.find(' ') != std::string::npos)
    {
      return std::nullopt;
    }
    names.push_back(std::move(name));
  }
  return names;
}

/**
 * Rejects parameters a command does not take. Silently ignoring them means a call with a
 * mistyped key still runs, just not the way the caller asked - which is far harder to
 * spot than an error.
 */
void checkParameters(const McpCommandInfo& info, const McpArgs& args)
{
  const auto declared = declaredParameters(info.parameters);
  if (!declared)
  {
    return;
  }

  auto unknown = std::vector<std::string>{};
  for (const auto& key : args.keys())
  {
    if (std::ranges::find(*declared, key) == declared->end())
    {
      unknown.push_back(key);
    }
  }

  if (!unknown.empty())
  {
    throwMcpError(
      "{}: unknown parameter{} [{}] - this command takes [{}]",
      info.name,
      unknown.size() == 1u ? "" : "s",
      kdl::str_join(unknown, ", "),
      declared->empty() ? std::string{"no parameters"} : kdl::str_join(*declared, ", "));
  }
}

/** Suggests the closest known command name so a typo is easy to fix. */
std::vector<std::string> similarNames(
  const std::vector<McpCommandInfo>& infos, const std::string& name)
{
  auto result = std::vector<std::string>{};
  for (const auto& info : infos)
  {
    const auto dot = name.find('.');
    const auto prefix = dot != std::string::npos ? name.substr(0, dot + 1) : name;
    if (
      kdl::cs::str_contains(info.name, name) || kdl::cs::str_contains(name, info.name)
      || (!prefix.empty() && kdl::cs::str_is_prefix(info.name, prefix)))
    {
      result.push_back(info.name);
    }
  }
  return result;
}

} // namespace

void McpCommandRegistry::add(McpCommandInfo info, McpCommandFn command)
{
  m_infos.push_back(std::move(info));
  m_commands.push_back(std::move(command));
}

bool McpCommandRegistry::contains(const std::string& name) const
{
  return std::any_of(
    m_infos.begin(), m_infos.end(), [&](const auto& info) { return info.name == name; });
}

const std::vector<McpCommandInfo>& McpCommandRegistry::commands() const
{
  return m_infos;
}

QJsonValue McpCommandRegistry::execute(
  McpContext& context, const std::string& name, const McpArgs& args) const
{
  for (size_t i = 0u; i < m_infos.size(); ++i)
  {
    if (m_infos[i].name == name)
    {
      checkParameters(m_infos[i], args);
      return m_commands[i](context, args);
    }
  }

  const auto similar = similarNames(m_infos, name);
  if (!similar.empty())
  {
    throwMcpError(
      "unknown command \"{}\" - did you mean one of [{}]? Call mcp.describe for the "
      "full list",
      name,
      kdl::str_join(similar, ", "));
  }
  throwMcpError(
    "unknown command \"{}\" - call mcp.describe for the full list of commands", name);
}

McpCommandRegistry createCommandRegistry()
{
  auto registry = McpCommandRegistry{};
  registerMetaCommands(registry);
  registerMapCommands(registry);
  registerQueryCommands(registry);
  registerSelectionCommands(registry);
  registerEntityCommands(registry);
  registerBrushCommands(registry);
  registerGeometryCommands(registry);
  registerPickingCommands(registry);
  registerViewCommands(registry);
  registerBuildCommands(registry);
  registerPrefabCommands(registry);
  registerArchitectureCommands(registry);
  registerTexturingCommands(registry);
  registerNavCommands(registry);
  registerDesignCommands(registry);
  return registry;
}

} // namespace tb::mcp

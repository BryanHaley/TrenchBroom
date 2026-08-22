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
#include <utility>

namespace tb::mcp
{
namespace
{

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
  return registry;
}

} // namespace tb::mcp

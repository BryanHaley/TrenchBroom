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

#include <QJsonValue>

#include <functional>
#include <string>
#include <vector>

namespace tb::mcp
{
class McpArgs;
class McpContext;

struct McpCommandInfo
{
  std::string name;
  /** One line describing what the command does, shown by `mcp.describe`. */
  std::string summary;
  /** Comma separated parameter hint, for example "bounds, material?, layer?". */
  std::string parameters;
};

using McpCommandFn = std::function<QJsonValue(McpContext&, const McpArgs&)>;

/**
 * The set of commands the server can dispatch. Command names are the vocabulary shared by
 * the socket protocol, `mcp.batch` and the MCP bridge, so they are kept identical
 * everywhere.
 */
class McpCommandRegistry
{
private:
  std::vector<McpCommandInfo> m_infos;
  std::vector<McpCommandFn> m_commands;

public:
  void add(McpCommandInfo info, McpCommandFn command);
  bool contains(const std::string& name) const;
  const std::vector<McpCommandInfo>& commands() const;

  QJsonValue execute(
    McpContext& context, const std::string& name, const McpArgs& args) const;
};

McpCommandRegistry createCommandRegistry();

void registerMetaCommands(McpCommandRegistry& registry);
void registerMapCommands(McpCommandRegistry& registry);
void registerQueryCommands(McpCommandRegistry& registry);
void registerSelectionCommands(McpCommandRegistry& registry);
void registerEntityCommands(McpCommandRegistry& registry);
void registerBrushCommands(McpCommandRegistry& registry);
void registerGeometryCommands(McpCommandRegistry& registry);
void registerPickingCommands(McpCommandRegistry& registry);
void registerViewCommands(McpCommandRegistry& registry);
void registerBuildCommands(McpCommandRegistry& registry);
void registerPrefabCommands(McpCommandRegistry& registry);
void registerArchitectureCommands(McpCommandRegistry& registry);
void registerTexturingCommands(McpCommandRegistry& registry);
void registerNavCommands(McpCommandRegistry& registry);
void registerDesignCommands(McpCommandRegistry& registry);

} // namespace tb::mcp

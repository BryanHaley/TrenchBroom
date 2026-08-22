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

#include <cstdint>
#include <memory>
#include <vector>

namespace tb::mdl
{
class Map;
class Node;
} // namespace tb::mdl

namespace tb::ui
{
class AppController;
class MapDocument;
class MapViewBase;
class MapWindow;
} // namespace tb::ui

namespace tb::mcp
{
namespace nav
{
class NavCache;
}
class McpCommandRegistry;
class McpNodeRegistry;

/**
 * Everything a command needs to reach the running editor. Commands run on the GUI thread,
 * so they may touch the map and the views directly.
 *
 * The `require*` accessors throw McpError when the editor is not in a state where the
 * command can run, which turns "no document is open" into a useful message rather than a
 * crash.
 */
class McpContext
{
private:
  ui::AppController& m_appController;
  const McpCommandRegistry* m_registry = nullptr;
  std::unique_ptr<McpNodeRegistry> m_nodeRegistry;
  std::unique_ptr<nav::NavCache> m_navCache;

public:
  explicit McpContext(ui::AppController& appController);
  ~McpContext();

  ui::AppController& appController();

  ui::MapWindow* mapWindow();
  ui::MapWindow& requireMapWindow();
  ui::MapDocument& requireDocument();
  mdl::Map& requireMap();

  /** The map view the user last worked in; needed for screenshots and camera control. */
  ui::MapViewBase& requireMapView();

  McpNodeRegistry& nodeRegistry();

  /** The cached walkable height field for the open map, built on first use. */
  nav::NavCache& navCache();

  uint64_t idFor(const mdl::Node& node);
  mdl::Node& requireNode(uint64_t id);
  std::vector<mdl::Node*> requireNodes(const std::vector<uint64_t>& ids);

  /** The registry is needed by `mcp.batch`, which dispatches nested commands. */
  void setCommandRegistry(const McpCommandRegistry* registry);
  const McpCommandRegistry& commandRegistry() const;
};

} // namespace tb::mcp

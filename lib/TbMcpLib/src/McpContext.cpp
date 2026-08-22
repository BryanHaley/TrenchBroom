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

#include "mcp/McpContext.h"

#include "mcp/McpError.h"
#include "mcp/McpNavigation.h"
#include "mcp/McpNodeRegistry.h"
#include "mdl/Map.h"
#include "ui/AppController.h"
#include "ui/MapDocument.h"
#include "ui/MapViewBase.h"
#include "ui/MapWindow.h"
#include "ui/MapWindowManager.h"

namespace tb::mcp
{

McpContext::McpContext(ui::AppController& appController)
  : m_appController{appController}
{
}

McpContext::~McpContext() = default;

ui::AppController& McpContext::appController()
{
  return m_appController;
}

ui::MapWindow* McpContext::mapWindow()
{
  return m_appController.mapWindowManager().topMapWindow();
}

ui::MapWindow& McpContext::requireMapWindow()
{
  if (auto* window = mapWindow())
  {
    return *window;
  }
  throw McpError{
    "no map is open in TrenchBroom - open or create a map first (the welcome window is "
    "showing)"};
}

ui::MapDocument& McpContext::requireDocument()
{
  return requireMapWindow().document();
}

mdl::Map& McpContext::requireMap()
{
  return requireDocument().map();
}

ui::MapViewBase& McpContext::requireMapView()
{
  if (auto* mapView = requireMapWindow().currentMapViewBase())
  {
    return *mapView;
  }
  throw McpError{"the map window has no active map view"};
}

McpNodeRegistry& McpContext::nodeRegistry()
{
  auto& map = requireMap();

  // The document owns the map and replaces it on reload, so the registry is rebuilt
  // whenever it no longer belongs to the map we are being asked about.
  if (!m_nodeRegistry || &m_nodeRegistry->map() != &map)
  {
    m_nodeRegistry = std::make_unique<McpNodeRegistry>(map);
  }
  return *m_nodeRegistry;
}

nav::NavCache& McpContext::navCache()
{
  auto& map = requireMap();

  // Same rule as the node registry: a height field only describes the map it was sampled
  // from, so reloading the document starts a fresh one.
  if (!m_navCache || &m_navCache->map() != &map)
  {
    m_navCache = std::make_unique<nav::NavCache>(map);
  }
  return *m_navCache;
}

uint64_t McpContext::idFor(const mdl::Node& node)
{
  return nodeRegistry().idFor(node);
}

mdl::Node& McpContext::requireNode(const uint64_t id)
{
  return nodeRegistry().require(id);
}

std::vector<mdl::Node*> McpContext::requireNodes(const std::vector<uint64_t>& ids)
{
  return nodeRegistry().require(ids);
}

void McpContext::setCommandRegistry(const McpCommandRegistry* registry)
{
  m_registry = registry;
}

const McpCommandRegistry& McpContext::commandRegistry() const
{
  if (!m_registry)
  {
    throw McpError{"no command registry is available"};
  }
  return *m_registry;
}

} // namespace tb::mcp

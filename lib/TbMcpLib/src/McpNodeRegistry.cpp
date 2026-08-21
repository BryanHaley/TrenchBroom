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

#include "mcp/McpNodeRegistry.h"

#include "mcp/McpError.h"
#include "mdl/Map.h"
#include "mdl/Node.h"

namespace tb::mcp
{

McpNodeRegistry::McpNodeRegistry(mdl::Map& map)
  : m_map{map}
{
  connectObservers();
}

const mdl::Map& McpNodeRegistry::map() const
{
  return m_map;
}

uint64_t McpNodeRegistry::idFor(const mdl::Node& node)
{
  if (const auto it = m_idsByNode.find(&node); it != m_idsByNode.end())
  {
    return it->second;
  }

  const auto id = m_nextId++;
  m_idsByNode.emplace(&node, id);
  m_nodesById.emplace(id, &node);
  return id;
}

mdl::Node* McpNodeRegistry::find(const uint64_t id) const
{
  const auto it = m_nodesById.find(id);
  // Nodes are only ever const on the way in, to keep the lookup tables simple; every
  // node the registry knows about is a live, mutable part of the map.
  return it != m_nodesById.end() ? const_cast<mdl::Node*>(it->second) : nullptr;
}

mdl::Node& McpNodeRegistry::require(const uint64_t id) const
{
  if (auto* node = find(id))
  {
    return *node;
  }
  throwMcpError(
    "no node with id {} - it was either never returned by a query, or it has been "
    "deleted or replaced since (CSG operations and undo both retire ids); re-run the "
    "query to get current ids",
    id);
}

std::vector<mdl::Node*> McpNodeRegistry::require(const std::vector<uint64_t>& ids) const
{
  auto result = std::vector<mdl::Node*>{};
  result.reserve(ids.size());
  for (const auto id : ids)
  {
    result.push_back(&require(id));
  }
  return result;
}

void McpNodeRegistry::connectObservers()
{
  m_notifierConnection +=
    m_map.nodesWereRemovedNotifier.connect(this, &McpNodeRegistry::nodesWereRemoved);
}

void McpNodeRegistry::nodesWereRemoved(const std::vector<mdl::Node*>& nodes)
{
  for (const auto* node : nodes)
  {
    forget(*node);
  }
}

void McpNodeRegistry::forget(const mdl::Node& node)
{
  if (const auto it = m_idsByNode.find(&node); it != m_idsByNode.end())
  {
    m_nodesById.erase(it->second);
    m_idsByNode.erase(it);
  }

  for (const auto* child : node.children())
  {
    forget(*child);
  }
}

} // namespace tb::mcp

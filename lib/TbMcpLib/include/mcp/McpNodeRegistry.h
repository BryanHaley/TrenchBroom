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

#include "base/NotifierConnection.h"

#include <cstdint>
#include <unordered_map>
#include <vector>

namespace tb::mdl
{
class Map;
class Node;
} // namespace tb::mdl

namespace tb::mcp
{

/**
 * Hands out small integer ids for nodes so that a client can refer to them across
 * requests. TrenchBroom nodes have no user visible identity of their own, and node
 * addresses are not safe to expose: a node that is removed is owned by the command that
 * removed it and is destroyed once that command falls off the undo stack.
 *
 * Ids are therefore only valid while the node is part of the map. Removing a node (which
 * includes undoing its creation) retires its id, and re-adding the node assigns a fresh
 * one. Ids are also scoped to a single map: opening or reloading a document starts over.
 */
class McpNodeRegistry
{
private:
  mdl::Map& m_map;
  uint64_t m_nextId = 1u;
  std::unordered_map<const mdl::Node*, uint64_t> m_idsByNode;
  std::unordered_map<uint64_t, const mdl::Node*> m_nodesById;
  NotifierConnection m_notifierConnection;

public:
  explicit McpNodeRegistry(mdl::Map& map);

  const mdl::Map& map() const;

  /** Returns the id of the given node, assigning one if it does not have one yet. */
  uint64_t idFor(const mdl::Node& node);

  /** Returns the node with the given id, or null if the id is unknown or retired. */
  mdl::Node* find(uint64_t id) const;

  /** Returns the node with the given id, or throws McpError explaining why it is gone. */
  mdl::Node& require(uint64_t id) const;

  std::vector<mdl::Node*> require(const std::vector<uint64_t>& ids) const;

private:
  void connectObservers();
  void nodesWereRemoved(const std::vector<mdl::Node*>& nodes);
  void forget(const mdl::Node& node);
};

} // namespace tb::mcp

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

#include <QJsonArray>
#include <QJsonObject>

#include <string>
#include <vector>

namespace tb::mdl
{
class BrushFace;
class BrushNode;
class Hit;
class LayerNode;
class Map;
class Node;
struct EntityDefinition;
} // namespace tb::mdl

namespace tb::mcp
{
class McpContext;

/** How much of a node to include in a response. */
enum class Detail
{
  /** id, type, name, bounds and state - enough to decide what to look at next. */
  Summary,
  /** Adds entity properties and per-face materials and planes. */
  Standard,
  /** Adds every vertex of every face. Only worth asking for on a handful of nodes. */
  Full,
};

Detail detailFromString(const std::string& name);

std::string nodeTypeName(const mdl::Node& node);

QJsonObject toJson(McpContext& context, mdl::Node& node, Detail detail);
QJsonArray toJson(
  McpContext& context, const std::vector<mdl::Node*>& nodes, Detail detail);

QJsonObject faceToJson(const mdl::BrushFace& face, size_t faceIndex, Detail detail);
QJsonObject faceHandleToJson(
  McpContext& context, mdl::BrushNode& brushNode, size_t faceIndex, Detail detail);

QJsonObject hitToJson(McpContext& context, const mdl::Hit& hit);

QJsonObject layerToJson(McpContext& context, mdl::LayerNode& layerNode);

QJsonObject entityDefinitionToJson(const mdl::EntityDefinition& definition, bool full);

QJsonObject selectionToJson(McpContext& context, mdl::Map& map, Detail detail);

} // namespace tb::mcp

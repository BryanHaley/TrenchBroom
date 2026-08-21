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

#include <QJsonArray>
#include <QJsonObject>

#include "gl/Camera.h"
#include "mcp/McpArgs.h"
#include "mcp/McpCommands.h"
#include "mcp/McpContext.h"
#include "mcp/McpError.h"
#include "mcp/McpJson.h"
#include "mcp/McpSerialize.h"
#include "mdl/Brush.h"
#include "mdl/BrushFace.h"
#include "mdl/BrushFaceHandle.h"
#include "mdl/BrushNode.h"
#include "mdl/EntityNode.h"
#include "mdl/Hit.h"
#include "mdl/HitAdapter.h"
#include "mdl/HitFilter.h"
#include "mdl/Map.h"
#include "mdl/Map_Picking.h"
#include "mdl/Node.h"
#include "mdl/PatchNode.h"
#include "mdl/PickResult.h"
#include "ui/MapViewBase.h"

#include "vm/ray.h"
#include "vm/scalar.h"
#include "vm/vec.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace tb::mcp
{
namespace
{

/**
 * Textures that are solid to a ray but never drawn in game. Rays legitimately hit them,
 * but in an ascii view of a room they read as walls that are not there, so the legend
 * says what they are.
 */
bool isToolTexture(const std::string& name)
{
  static const auto toolTextures = std::set<std::string>{
    "CLIP",
    "AAATRIGGER",
    "ORIGIN",
    "SKIP",
    "HINT",
    "NULL",
    "BEVEL",
    "BOUNDINGBOX",
    "CONTENTWATER",
    "TRIGGER"};
  auto upper = name;
  std::transform(upper.begin(), upper.end(), upper.begin(), [](const unsigned char c) {
    return static_cast<char>(std::toupper(c));
  });
  return toolTextures.count(upper) > 0;
}

/** Object hits only; the tool handle hit types are meaningless without an active tool. */
mdl::HitType::Type objectHitTypes()
{
  return mdl::BrushNode::BrushHitType | mdl::EntityNode::EntityHitType
         | mdl::PatchNode::PatchHitType;
}

vm::vec3d rayDirection(const McpArgs& args, const vm::vec3d& origin)
{
  if (const auto target = args.optionalVec3("to"))
  {
    const auto delta = *target - origin;
    if (vm::is_zero(delta, vm::Cd::almost_zero()))
    {
      throw McpError{"to: the target is the same point as the origin"};
    }
    return vm::normalize(delta);
  }

  const auto direction = args.requireVec3("direction");
  if (vm::is_zero(direction, vm::Cd::almost_zero()))
  {
    throw McpError{"direction: expected a non-zero direction"};
  }
  return vm::normalize(direction);
}

/** Casts one ray and returns the object hits, nearest first. */
std::vector<mdl::Hit> castRay(
  mdl::Map& map, const vm::ray3d& ray, const double maxDistance)
{
  auto pickResult = mdl::PickResult::byDistance();
  mdl::pick(map, ray, pickResult);

  auto hits = pickResult.all(mdl::HitFilters::type(objectHitTypes()));
  if (maxDistance > 0.0)
  {
    hits.erase(
      std::remove_if(
        hits.begin(),
        hits.end(),
        [&](const auto& hit) { return hit.distance() > maxDistance; }),
      hits.end());
  }
  return hits;
}

QJsonValue pickRay(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();

  const auto origin = args.requireVec3("origin");
  const auto direction = rayDirection(args, origin);
  const auto maxDistance = args.number("max_distance", 0.0);
  const auto limit = args.count("limit", 8u);

  const auto ray = vm::ray3d{origin, direction};
  const auto hits = castRay(map, ray, maxDistance);

  auto result = QJsonArray{};
  for (size_t i = 0u; i < hits.size() && (limit == 0u || i < limit); ++i)
  {
    result.append(hitToJson(context, hits[i]));
  }

  return QJsonObject{
    {"origin", toJson(origin)},
    {"direction", toJson(direction)},
    {"hit_count", static_cast<int>(hits.size())},
    {"hits", result},
  };
}

QJsonValue pickPoint(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();

  const auto point = args.requireVec3("point");
  const auto nodes = mdl::findNodesContaining(map, point);

  return QJsonObject{
    {"point", toJson(point)},
    {"inside", !nodes.empty()},
    {"nodes", toJson(context, nodes, Detail::Summary)},
  };
}

QJsonValue pickGrid(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();

  const auto eye = args.requireVec3("from");
  const auto forward = rayDirection(args, eye);
  const auto fov = args.number("fov", 90.0);
  const auto cols = args.count("cols", 32u);
  const auto rows = args.count("rows", 16u);
  const auto maxDistance = args.number("max_distance", 4096.0);

  if (cols < 2u || rows < 2u || cols > 128u || rows > 128u)
  {
    throw McpError{"cols/rows: expected a grid between 2x2 and 128x128"};
  }
  if (fov <= 0.0 || fov >= 180.0)
  {
    throw McpError{"fov: expected a horizontal field of view between 0 and 180 degrees"};
  }

  // A world-up reference keeps the grid upright; if the ray looks straight up or down,
  // fall back to +Y so the basis stays well defined.
  const auto worldUp =
    std::abs(forward.z()) > 0.99 ? vm::vec3d{0, 1, 0} : vm::vec3d{0, 0, 1};
  const auto right = vm::normalize(vm::cross(forward, worldUp));
  const auto up = vm::normalize(vm::cross(right, forward));

  const auto halfWidth = std::tan(vm::to_radians(fov) / 2.0);
  const auto aspect = static_cast<double>(rows) / static_cast<double>(cols);
  const auto halfHeight = halfWidth * aspect;

  auto legend = std::vector<std::string>{"(nothing)"};
  auto legendIndices = std::map<std::string, int>{};

  auto materialRows = QJsonArray{};
  auto distanceRows = QJsonArray{};
  auto nodeRows = QJsonArray{};
  auto asciiRows = QJsonArray{};

  static constexpr auto Symbols = "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOP";

  for (size_t row = 0u; row < rows; ++row)
  {
    // Rows run top to bottom so the ascii grid reads like a picture.
    const auto v =
      1.0 - 2.0 * (static_cast<double>(row) + 0.5) / static_cast<double>(rows);

    auto materialRow = QJsonArray{};
    auto distanceRow = QJsonArray{};
    auto nodeRow = QJsonArray{};
    auto asciiRow = std::string{};

    for (size_t col = 0u; col < cols; ++col)
    {
      const auto u =
        2.0 * (static_cast<double>(col) + 0.5) / static_cast<double>(cols) - 1.0;

      const auto direction =
        vm::normalize(forward + right * (u * halfWidth) + up * (v * halfHeight));
      const auto hits = castRay(map, vm::ray3d{eye, direction}, maxDistance);

      if (hits.empty())
      {
        materialRow.append(0);
        distanceRow.append(-1);
        nodeRow.append(0);
        asciiRow.push_back('.');
        continue;
      }

      const auto& hit = hits.front();
      auto materialName = std::string{"(no material)"};
      if (const auto faceHandle = mdl::hitToFaceHandle(hit))
      {
        materialName = faceHandle->face().materialName();
      }
      else if (auto* node = mdl::hitToNode(hit))
      {
        materialName = node->name();
      }

      auto index = 0;
      if (const auto it = legendIndices.find(materialName); it != legendIndices.end())
      {
        index = it->second;
      }
      else
      {
        index = static_cast<int>(legend.size());
        legend.push_back(materialName);
        legendIndices.emplace(materialName, index);
      }

      materialRow.append(index);
      distanceRow.append(roundCoordinate(hit.distance()));
      nodeRow.append(
        mdl::hitToNode(hit)
          ? QJsonValue{static_cast<double>(context.idFor(*mdl::hitToNode(hit)))}
          : QJsonValue{0});
      asciiRow.push_back(
        static_cast<size_t>(index) < std::strlen(Symbols) ? Symbols[index] : '?');
    }

    materialRows.append(materialRow);
    distanceRows.append(distanceRow);
    nodeRows.append(nodeRow);
    asciiRows.append(toQString(asciiRow));
  }

  auto legendJson = QJsonArray{};
  for (size_t i = 0u; i < legend.size(); ++i)
  {
    auto entry = QJsonObject{
      {"symbol", QString{QChar::fromLatin1(i == 0u ? '.' : Symbols[i])}},
      {"name", toQString(legend[i])},
    };
    if (i > 0u && isToolTexture(legend[i]))
    {
      entry["tool_texture"] = true;
      entry["note"] = "solid, but not drawn in game";
    }
    legendJson.append(entry);
  }

  return QJsonObject{
    {"from", toJson(eye)},
    {"direction", toJson(forward)},
    {"fov", fov},
    {"cols", static_cast<int>(cols)},
    {"rows", static_cast<int>(rows)},
    {"legend", legendJson},
    {"ascii", asciiRows},
    {"materials", materialRows},
    {"distances", distanceRows},
    {"nodes", nodeRows},
  };
}

QJsonValue pickScreen(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();
  auto& mapView = context.requireMapView();
  const auto& camera = mapView.camera();

  const auto x = static_cast<float>(args.requireNumber("x"));
  const auto y = static_cast<float>(args.requireNumber("y"));

  const auto viewport = camera.viewport();
  if (
    x < 0.0f || y < 0.0f || x > static_cast<float>(viewport.width)
    || y > static_cast<float>(viewport.height))
  {
    throwMcpError(
      "x/y: the view is {}x{} pixels, so ({}, {}) is outside it",
      viewport.width,
      viewport.height,
      x,
      y);
  }

  const auto ray = vm::ray3d{camera.pickRay(x, y)};
  const auto hits = castRay(map, ray, args.number("max_distance", 0.0));
  const auto limit = args.count("limit", 4u);

  auto result = QJsonArray{};
  for (size_t i = 0u; i < hits.size() && (limit == 0u || i < limit); ++i)
  {
    result.append(hitToJson(context, hits[i]));
  }

  return QJsonObject{
    {"origin", toJson(ray.origin)},
    {"direction", toJson(ray.direction)},
    {"hit_count", static_cast<int>(hits.size())},
    {"hits", result},
  };
}

} // namespace

void registerPickingCommands(McpCommandRegistry& registry)
{
  registry.add(
    {"pick.ray",
     "Cast a ray through the map and report what it hits, nearest first - the cheap way "
     "to check clearance, alignment or what is behind a wall",
     "origin, direction | to, max_distance?, limit?"},
    pickRay);

  registry.add(
    {"pick.point",
     "Report which brushes or entities contain a point - use it to check whether a spot "
     "is inside solid geometry",
     "point"},
    pickPoint);

  registry.add(
    {"pick.grid",
     "Cast a grid of rays from a viewpoint and return an ascii material map plus "
     "per-cell "
     "distances - a cheap text substitute for a screenshot",
     "from, direction | to, fov?, cols?, rows?, max_distance?"},
    pickGrid);

  registry.add(
    {"pick.screen",
     "Pick through the actual 3D view at pixel (x, y), matching what view.screenshot "
     "shows",
     "x, y, max_distance?, limit?"},
    pickScreen);
}

} // namespace tb::mcp

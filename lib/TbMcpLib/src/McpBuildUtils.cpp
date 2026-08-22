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

#include "mcp/McpBuildUtils.h"

#include "mcp/McpError.h"
#include "mcp/McpJson.h"
#include "mdl/Brush.h"
#include "mdl/BrushNode.h"
#include "mdl/GameConfig.h"
#include "mdl/GameInfo.h"
#include "mdl/Grid.h"
#include "mdl/Map.h"
#include "mdl/Map_Nodes.h"
#include "mdl/Map_Selection.h"
#include "mdl/Node.h"
#include "mdl/WorldNode.h"

#include <fmt/format.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace tb::mcp
{

std::vector<WallPiece> splitWall(
  const double hMin,
  const double hMax,
  const double zMin,
  const double zMax,
  const std::vector<Opening>& openings)
{
  auto cuts = std::vector<double>{hMin, hMax};
  for (const auto& opening : openings)
  {
    if (opening.h0 > hMin && opening.h0 < hMax)
    {
      cuts.push_back(opening.h0);
    }
    if (opening.h1 > hMin && opening.h1 < hMax)
    {
      cuts.push_back(opening.h1);
    }
  }
  std::sort(cuts.begin(), cuts.end());
  cuts.erase(std::unique(cuts.begin(), cuts.end()), cuts.end());

  auto result = std::vector<WallPiece>{};

  for (size_t i = 0u; i + 1u < cuts.size(); ++i)
  {
    const auto a = cuts[i];
    const auto b = cuts[i + 1u];
    if (b - a <= 0.0)
    {
      continue;
    }

    // The z ranges blocked by every opening that spans this whole slab.
    auto blocked = std::vector<std::pair<double, double>>{};
    for (const auto& opening : openings)
    {
      if (opening.h0 <= a && opening.h1 >= b)
      {
        blocked.emplace_back(std::max(opening.z0, zMin), std::min(opening.z1, zMax));
      }
    }
    std::sort(blocked.begin(), blocked.end());

    auto z = zMin;
    for (const auto& [blockedFrom, blockedTo] : blocked)
    {
      if (blockedTo <= z)
      {
        continue;
      }
      if (blockedFrom > z)
      {
        result.push_back({a, b, z, blockedFrom});
      }
      z = std::max(z, blockedTo);
    }
    if (z < zMax)
    {
      result.push_back({a, b, z, zMax});
    }
  }

  return result;
}

namespace
{
/** Enough for a detailed dome; far short of anything that would wedge the editor. */
constexpr auto MaxBrushesPerCall = 600u;
} // namespace

int resolveFlagNames(
  const mdl::FlagsConfig& config,
  const std::vector<std::string>& names,
  const std::string& parameterName)
{
  auto mask = 0;
  for (const auto& name : names)
  {
    const auto value = config.flagValue(name);
    if (value == 0)
    {
      throwMcpError(
        "{}: this game defines no flag called \"{}\" - call query.surface_flags to see "
        "the ones it does define",
        parameterName,
        name);
    }
    mask |= value;
  }
  return mask;
}

std::vector<mdl::Brush> buildBrushes(
  const mdl::BrushBuilder& builder,
  const shapes::BrushSet& brushSets,
  const std::string& material,
  const std::string& what)
{
  if (brushSets.empty())
  {
    throwMcpError("{} produced no geometry - check the sizes you passed", what);
  }
  if (brushSets.size() > MaxBrushesPerCall)
  {
    throwMcpError(
      "{} would need {} brushes, which is past the {} brush limit for one call - reduce "
      "the segment, ring or bay count",
      what,
      brushSets.size(),
      MaxBrushesPerCall);
  }

  auto result = std::vector<mdl::Brush>{};
  result.reserve(brushSets.size());
  for (size_t i = 0u; i < brushSets.size(); ++i)
  {
    result.push_back(requireValue(
      builder.createBrush(brushSets[i], material),
      fmt::format(
        "could not build piece {} of {} of {}", i + 1u, brushSets.size(), what)));
  }
  return result;
}

mdl::BrushBuilder makeBrushBuilder(const mdl::Map& map)
{
  return mdl::BrushBuilder{
    map.worldNode().mapFormat(),
    map.worldBounds(),
    map.gameInfo().gameConfig.faceAttribsConfig.defaultUvAttributes,
    map.gameInfo().gameConfig.faceAttribsConfig.defaultSurfaceAttributes};
}

vm::bbox3d snapBounds(const mdl::Map& map, const vm::bbox3d& bounds)
{
  const auto& grid = map.grid();
  return vm::bbox3d{grid.snap(bounds.min), grid.snap(bounds.max)};
}

void requireNonDegenerate(const vm::bbox3d& bounds, const std::string& parameterName)
{
  const auto size = bounds.size();
  if (size.x() <= 0.0 || size.y() <= 0.0 || size.z() <= 0.0)
  {
    throwMcpError(
      "{}: the box {} to {} has zero extent on at least one axis, so no brush can be "
      "built from it",
      parameterName,
      toString(bounds.min),
      toString(bounds.max));
  }
}

std::vector<mdl::BrushNode*> addBrushes(
  mdl::Map& map, std::vector<mdl::Brush> brushes, const bool select)
{
  auto brushNodes = std::vector<mdl::BrushNode*>{};
  auto nodes = std::vector<mdl::Node*>{};
  brushNodes.reserve(brushes.size());
  nodes.reserve(brushes.size());

  for (auto& brush : brushes)
  {
    auto* brushNode = new mdl::BrushNode{std::move(brush)};
    brushNodes.push_back(brushNode);
    nodes.push_back(brushNode);
  }

  if (mdl::addNodes(map, {{&mdl::parentForNodes(map), nodes}}).empty())
  {
    return {};
  }

  if (select)
  {
    mdl::deselectAll(map);
    mdl::selectNodes(map, nodes);
  }

  return brushNodes;
}

std::vector<mdl::Node*> toNodeVector(const std::vector<mdl::BrushNode*>& brushNodes)
{
  return {brushNodes.begin(), brushNodes.end()};
}

} // namespace tb::mcp

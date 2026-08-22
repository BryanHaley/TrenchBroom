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

#include "mcp/McpArgs.h"
#include "mcp/McpCommands.h"
#include "mcp/McpContext.h"
#include "mcp/McpError.h"
#include "mcp/McpJson.h"
#include "mcp/McpNavigation.h"
#include "mcp/McpQuery.h"
#include "mdl/BrushNode.h"
#include "mdl/EntityNode.h"
#include "mdl/GroupNode.h"
#include "mdl/LayerNode.h"
#include "mdl/Map.h"
#include "mdl/Node.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace tb::mcp
{
namespace
{

nav::NavParams navParams(const McpArgs& args)
{
  auto params = nav::NavParams{};
  params.cellSize = args.number("cell_size", params.cellSize);
  params.agentHeight = args.number("agent_height", params.agentHeight);
  params.agentRadius = args.number("agent_radius", params.agentRadius);
  params.stepHeight = args.number("step_height", params.stepHeight);
  params.maxDrop = args.number("max_drop", params.maxDrop);
  params.diagonal = args.boolean("diagonal", params.diagonal);

  if (params.cellSize < 1.0)
  {
    throw McpError{"cell_size: must be at least 1 unit"};
  }
  if (params.agentHeight <= 0.0 || params.agentRadius < 0.0)
  {
    throw McpError{"agent_height must be positive and agent_radius must not be negative"};
  }
  return params;
}

vm::bbox3d navRegion(const McpArgs& args, mdl::Map& map)
{
  if (const auto region = args.optionalBounds("region"))
  {
    return *region;
  }
  return nav::defaultNavRegion(map);
}

/**
 * Guards against a request that would sample an unreasonable number of cells - a small
 * cell size over a large map is easy to ask for by accident and would take minutes.
 */
void checkGridSize(const nav::NavParams& params, const vm::bbox3d& region)
{
  const auto size = region.size();
  const auto nx = std::ceil(size.x() / params.cellSize);
  const auto ny = std::ceil(size.y() / params.cellSize);
  constexpr auto MaxCells = 4'000'000.0;
  if (nx * ny > MaxCells)
  {
    throwMcpError(
      "cell_size {} over a region of {} x {} units would need {:.0f} cells, more than the "
      "{:.0f} allowed - raise cell_size or pass a smaller \"region\"",
      params.cellSize,
      size.x(),
      size.y(),
      nx * ny,
      MaxCells);
  }
}

QJsonObject gridSummary(const nav::NavGrid& grid, const bool rebuilt)
{
  return QJsonObject{
    {"cell_size", grid.params.cellSize},
    {"columns", static_cast<double>(grid.nx) * static_cast<double>(grid.ny)},
    {"nx", grid.nx},
    {"ny", grid.ny},
    {"standable_spans", static_cast<int>(grid.clearSpanCount)},
    {"total_spans", static_cast<int>(grid.spanCount)},
    {"brushes_sampled", static_cast<int>(grid.brushCount)},
    {"region", toJson(grid.bounds)},
    {"rebuilt", rebuilt},
  };
}

const nav::NavGrid& gridFor(McpContext& context, const McpArgs& args, bool& rebuilt)
{
  auto& map = context.requireMap();
  const auto params = navParams(args);
  const auto region = navRegion(args, map);
  checkGridSize(params, region);
  return context.navCache().grid(params, region, &rebuilt);
}

/**
 * Thins a path down to its turns. A grid route has a point per cell, which is far too
 * much detail to read; the corners are what actually describe the route.
 */
QJsonArray pathToJson(const std::vector<vm::vec3d>& points, const size_t maxPoints)
{
  auto corners = std::vector<vm::vec3d>{};
  for (auto i = size_t{0}; i < points.size(); ++i)
  {
    if (i == 0u || i + 1u == points.size())
    {
      corners.push_back(points[i]);
      continue;
    }
    const auto before = vm::normalize(points[i] - points[i - 1u]);
    const auto after = vm::normalize(points[i + 1u] - points[i]);
    if (vm::dot(before, after) < 0.999)
    {
      corners.push_back(points[i]);
    }
  }

  // Still too many after simplifying (a long curved route), so sample evenly.
  if (maxPoints > 0u && corners.size() > maxPoints)
  {
    auto sampled = std::vector<vm::vec3d>{};
    const auto stride = static_cast<double>(corners.size() - 1u)
                        / static_cast<double>(maxPoints - 1u);
    for (auto i = size_t{0}; i < maxPoints; ++i)
    {
      sampled.push_back(corners[static_cast<size_t>(std::round(static_cast<double>(i) * stride))]);
    }
    corners = std::move(sampled);
  }

  return toJson(corners);
}

QJsonValue navBuild(McpContext& context, const McpArgs& args)
{
  if (args.boolean("force", false))
  {
    context.navCache().invalidate();
  }

  auto rebuilt = false;
  const auto& grid = gridFor(context, args, rebuilt);

  auto json = gridSummary(grid, rebuilt);
  json["generation"] = static_cast<double>(context.navCache().generation());
  if (grid.empty())
  {
    json["warning"] =
      "no standable surface was found - the map may have no floors yet, or the agent may "
      "not fit anywhere in it";
  }
  return json;
}

QJsonValue navPath(McpContext& context, const McpArgs& args)
{
  const auto from = args.requireVec3("from");
  const auto to = args.requireVec3("to");

  auto rebuilt = false;
  const auto& grid = gridFor(context, args, rebuilt);
  const auto result = nav::findPath(grid, from, to);

  auto json = QJsonObject{
    {"walkable", result.found},
    {"grid", gridSummary(grid, rebuilt)},
  };

  if (result.found)
  {
    json["length"] = roundCoordinate(result.length);
    json["max_step_up"] = roundCoordinate(result.maxStepUp);
    json["max_drop"] = roundCoordinate(result.maxDropDown);
    json["cells"] = static_cast<int>(result.points.size());
    json["expanded"] = static_cast<int>(result.expanded);
    json["path"] = pathToJson(result.points, args.count("max_points", 24u));
    // A route that only exists because the agent survives a long fall is not a route the
    // player can use in both directions, which is worth saying out loud.
    if (result.maxDropDown > grid.params.stepHeight)
    {
      json["note"] = toQString(fmt::format(
        "the route includes a drop of {:.0f} units, so it is one way unless there is a "
        "way back up",
        result.maxDropDown));
    }
  }
  else
  {
    json["reason"] = toQString(nav::describe(result.failure));
    if (result.closestApproach)
    {
      json["closest_approach"] = toJson(*result.closestApproach);
      json["closest_distance"] = roundCoordinate(result.closestDistance);
    }
  }
  return json;
}

/** The name a group or layer would be reported under. */
std::string containerName(const mdl::Node& node)
{
  if (const auto* group = dynamic_cast<const mdl::GroupNode*>(&node))
  {
    return group->name();
  }
  if (const auto* layer = dynamic_cast<const mdl::LayerNode*>(&node))
  {
    return layer->name();
  }
  return node.name();
}

QJsonValue navReachable(McpContext& context, const McpArgs& args)
{
  const auto from = args.requireVec3("from");

  auto rebuilt = false;
  const auto& grid = gridFor(context, args, rebuilt);
  const auto reach = nav::reachableFrom(grid, from);

  auto json = QJsonObject{
    {"grid", gridSummary(grid, rebuilt)},
    {"start_walkable", reach.startWalkable},
    {"reached_spans", static_cast<int>(reach.reachedSpans)},
    {"standable_spans", static_cast<int>(grid.clearSpanCount)},
  };

  if (!reach.startWalkable)
  {
    json["reason"] = toQString(nav::describe(nav::PathFailure::StartNotWalkable));
    return json;
  }

  json["floor_area"] = roundCoordinate(reach.floorArea);
  // Reported as min/max rather than as a box: a reachable floor is flat in z, and a box
  // with a zero-height axis renders as empty even though it covers half the map.
  json["reached_extent"] =
    QJsonObject{{"min", toJson(reach.bounds.min)}, {"max", toJson(reach.bounds.max)}};
  const auto coverage = grid.clearSpanCount > 0u
                          ? static_cast<double>(reach.reachedSpans)
                              / static_cast<double>(grid.clearSpanCount)
                          : 0.0;
  json["coverage"] = roundCoordinate(coverage * 100.0);

  // Which named parts of the map the player can and cannot get to. This is the question
  // behind "did I actually connect that room", so it is answered directly rather than
  // leaving the caller to probe point by point.
  auto containers = std::vector<mdl::Node*>{};
  auto filter = NodeFilter{};
  filter.types = {args.string("group_by", "group")};
  containers = findNodes(context.requireMap(), filter);

  auto reachedNames = QJsonArray{};
  auto strandedNames = QJsonArray{};
  for (const auto* container : containers)
  {
    const auto bounds = container->logicalBounds();
    if (bounds.is_empty())
    {
      continue;
    }

    auto standable = 0;
    auto reached = 0;
    auto ix0 = 0, iy0 = 0, ix1 = 0, iy1 = 0;
    if (!grid.cellAt(bounds.min, ix0, iy0) && !grid.cellAt(bounds.max, ix1, iy1))
    {
      continue;
    }
    grid.cellAt(bounds.min, ix0, iy0);
    grid.cellAt(bounds.max, ix1, iy1);
    ix0 = std::max(0, ix0);
    iy0 = std::max(0, iy0);
    ix1 = std::min(grid.nx - 1, ix1);
    iy1 = std::min(grid.ny - 1, iy1);

    for (auto iy = iy0; iy <= iy1; ++iy)
    {
      for (auto ix = ix0; ix <= ix1; ++ix)
      {
        const auto column = grid.columnIndex(ix, iy);
        for (auto span = size_t{0}; span < grid.columns[column].size(); ++span)
        {
          const auto& candidate = grid.columns[column][span];
          if (!candidate.clear)
          {
            continue;
          }
          const auto floorZ = static_cast<double>(candidate.floorZ);
          if (floorZ < bounds.min.z() - grid.params.agentHeight || floorZ > bounds.max.z())
          {
            continue;
          }
          ++standable;
          if (reach.visited[grid.nodeIndex(column, span)])
          {
            ++reached;
          }
        }
      }
    }

    if (standable == 0)
    {
      continue;
    }
    auto entry = QJsonObject{
      {"name", toQString(containerName(*container))},
      {"id", static_cast<double>(context.idFor(*container))},
      {"standable_cells", standable},
      {"reached_cells", reached},
    };
    if (reached == 0)
    {
      strandedNames.append(entry);
    }
    else
    {
      if (reached < standable)
      {
        entry["partial"] = true;
      }
      reachedNames.append(entry);
    }
  }

  json["reached"] = reachedNames;
  json["unreachable"] = strandedNames;
  if (!strandedNames.isEmpty())
  {
    json["warning"] = toQString(fmt::format(
      "{} named area(s) have standing room the player cannot get to from here - they are "
      "sealed off, or the opening that should join them was never cut",
      strandedNames.size()));
  }
  return json;
}

} // namespace

void registerNavCommands(McpCommandRegistry& registry)
{
  static const auto agentParams = std::string{
    "cell_size?, agent_height?, agent_radius?, step_height?, max_drop?, diagonal?, "
    "region?"};

  registry.add(
    {"nav.build",
     "Sample the map into a cached walkable height field, the thing nav.path and "
     "nav.reachable both run on. Call it to see how much of the map an agent can stand "
     "in, or after big edits to pay the rebuild cost up front",
     "force?, cell_size?, agent_height?, agent_radius?, step_height?, max_drop?, "
     "diagonal?, region?"},
    navBuild);

  registry.add(
    {"nav.path",
     "Find a walking route between two points, and say why there is none when there is "
     "not. The cheapest way to check that a room, door or catwalk is actually connected "
     "to the rest of the level",
     "from, to, max_points?, cell_size?, agent_height?, agent_radius?, step_height?, "
     "max_drop?, diagonal?, region?"},
    navPath);

  registry.add(
    {"nav.reachable",
     "Everything reachable on foot from one point, and - by name - which groups or "
     "layers the player cannot get to. Run it from the player start to find rooms that "
     "were built but never connected",
     "from, group_by?, cell_size?, agent_height?, agent_radius?, step_height?, "
     "max_drop?, diagonal?, region?"},
    navReachable);
}

} // namespace tb::mcp

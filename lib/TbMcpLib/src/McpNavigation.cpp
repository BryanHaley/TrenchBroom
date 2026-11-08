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

#include "mcp/McpNavigation.h"

#include "mdl/Brush.h"
#include "mdl/BrushFace.h"
#include "mdl/BrushNode.h"
#include "mdl/EntityNode.h"
#include "mdl/EntityNodeBase.h"
#include "mdl/GroupNode.h"
#include "mdl/LayerNode.h"
#include "mdl/Map.h"
#include "mdl/Node.h"
#include "mdl/WorldNode.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <array>
#include <string_view>
#include <deque>
#include <numbers>
#include <queue>
#include <unordered_map>

namespace tb::mcp::nav
{
namespace
{

constexpr auto Epsilon = 1e-6;
constexpr auto Infinity = std::numeric_limits<double>::infinity();

/** A z interval that solid geometry occupies in one column. */
using Interval = std::pair<double, double>;

/**
 * Where a vertical line at (x, y) enters and leaves a convex brush, found by clipping the
 * line against every face plane. A brush is the intersection of its half spaces, so the
 * line meets it in a single interval - or not at all, when a side plane rules the column
 * out entirely.
 */
std::optional<Interval> verticalExtentAt(
  const mdl::Brush& brush, const double x, const double y)
{
  auto low = -Infinity;
  auto high = Infinity;

  for (const auto& face : brush.faces())
  {
    const auto& plane = face.boundary();
    const auto& normal = plane.normal;
    // Inside the brush is where dot(normal, p) <= distance, so the face constrains
    // normal.z * z <= remainder.
    const auto remainder = plane.distance - normal.x() * x - normal.y() * y;

    if (std::abs(normal.z()) < Epsilon)
    {
      if (remainder < -Epsilon)
      {
        return std::nullopt;
      }
    }
    else if (normal.z() > 0.0)
    {
      high = std::min(high, remainder / normal.z());
    }
    else
    {
      low = std::max(low, remainder / normal.z());
    }
  }

  return low < high - Epsilon ? std::optional{Interval{low, high}} : std::nullopt;
}

/** True for geometry an agent cannot walk through. */
bool blocksMovement(const mdl::Node& node)
{
  const auto* parent = node.parent();
  while (parent != nullptr)
  {
    if (const auto* entity = dynamic_cast<const mdl::EntityNodeBase*>(parent))
    {
      const auto classname = entity->entity().classname();
      // Worldspawn is solid; so is anything else with a brush unless it is explicitly a
      // decoration, a trigger, or a door.
      //
      // Doors have to count as openings rather than as walls. In a Half-Life-style level a
      // door in a doorway is the normal way two rooms connect, so treating one as solid
      // reports every room behind it as unreachable - which turns a working level into a
      // page of false failures and sends you looking for a hole that was never there. A
      // door standing closed in the editor is still a route; the question reachability
      // answers is whether the player can get there at all.
      //
      // Moving platforms are deliberately NOT in this list. A func_plat or a func_train at
      // rest is usually the floor the player stands on, so ignoring it would delete real
      // standing room and produce the opposite false report.
      static const auto passable = std::array<std::string_view, 9>{
        "func_illusionary",
        "func_detail_illusionary",
        "trigger_multiple",
        "trigger_once",
        "trigger_hurt",
        "func_ladder",
        "func_door",
        "func_door_rotating",
        "func_wall_toggle"};
      return std::ranges::find(passable, classname) == passable.end();
    }
    parent = parent->parent();
  }
  return true;
}

void collectBrushes(mdl::Node& node, std::vector<const mdl::BrushNode*>& result)
{
  if (const auto* brushNode = dynamic_cast<const mdl::BrushNode*>(&node))
  {
    if (blocksMovement(node))
    {
      result.push_back(brushNode);
    }
    return;
  }
  for (auto* child : node.children())
  {
    collectBrushes(*child, result);
  }
}

/** Merges overlapping and touching intervals so the gaps between them are true air. */
void mergeIntervals(std::vector<Interval>& intervals)
{
  if (intervals.empty())
  {
    return;
  }

  std::ranges::sort(intervals, [](const auto& lhs, const auto& rhs) {
    return lhs.first < rhs.first;
  });

  auto out = size_t{0};
  for (auto i = size_t{1}; i < intervals.size(); ++i)
  {
    if (intervals[i].first <= intervals[out].second + Epsilon)
    {
      intervals[out].second = std::max(intervals[out].second, intervals[i].second);
    }
    else
    {
      intervals[++out] = intervals[i];
    }
  }
  intervals.resize(out + 1u);
}

/** True when solid fills any part of [z0, z1] in this column. */
bool solidBetween(
  const std::vector<Interval>& intervals, const double z0, const double z1)
{
  return std::ranges::any_of(intervals, [&](const auto& interval) {
    return interval.first < z1 - Epsilon && interval.second > z0 + Epsilon;
  });
}

struct QueueEntry
{
  double estimate;
  size_t node;
  bool operator>(const QueueEntry& other) const { return estimate > other.estimate; }
};

} // namespace

bool NavGrid::empty() const
{
  return spanCount == 0u;
}

size_t NavGrid::columnIndex(const int ix, const int iy) const
{
  return static_cast<size_t>(iy) * static_cast<size_t>(nx) + static_cast<size_t>(ix);
}

vm::vec2d NavGrid::columnCenter(const int ix, const int iy) const
{
  return {
    bounds.min.x() + (static_cast<double>(ix) + 0.5) * params.cellSize,
    bounds.min.y() + (static_cast<double>(iy) + 0.5) * params.cellSize};
}

size_t NavGrid::nodeIndex(const size_t column, const size_t span) const
{
  return spanOffset[column] + span;
}

bool NavGrid::cellAt(const vm::vec3d& point, int& ix, int& iy) const
{
  const auto fx = (point.x() - bounds.min.x()) / params.cellSize;
  const auto fy = (point.y() - bounds.min.y()) / params.cellSize;
  ix = static_cast<int>(std::floor(fx));
  iy = static_cast<int>(std::floor(fy));
  return ix >= 0 && iy >= 0 && ix < nx && iy < ny;
}

std::optional<std::pair<size_t, size_t>> NavGrid::locate(
  const vm::vec3d& point, const double tolerance) const
{
  auto ix = 0;
  auto iy = 0;
  if (!cellAt(point, ix, iy))
  {
    return std::nullopt;
  }

  // Search the cell itself first, then widen by a ring at a time. A caller's position is
  // usually an entity origin or a hand-picked point, which can easily land just inside a
  // wall or over the lip of a step, and refusing those would be unhelpful.
  const auto maxRing = std::max(1, static_cast<int>(std::ceil(tolerance / params.cellSize)));
  for (auto ring = 0; ring <= maxRing; ++ring)
  {
    auto best = std::optional<std::pair<size_t, size_t>>{};
    auto bestDistance = Infinity;

    for (auto dy = -ring; dy <= ring; ++dy)
    {
      for (auto dx = -ring; dx <= ring; ++dx)
      {
        if (ring > 0 && std::abs(dx) != ring && std::abs(dy) != ring)
        {
          continue;
        }
        const auto cx = ix + dx;
        const auto cy = iy + dy;
        if (cx < 0 || cy < 0 || cx >= nx || cy >= ny)
        {
          continue;
        }

        const auto column = columnIndex(cx, cy);
        for (auto span = size_t{0}; span < columns[column].size(); ++span)
        {
          const auto& candidate = columns[column][span];
          if (!candidate.clear)
          {
            continue;
          }
          // Prefer a floor at or just below the point: that is the surface something at
          // this position would be standing on. Snapping upwards is held to a single step,
          // because a floor a whole body-height above the point is a different storey -
          // the roof over the room, not the room itself.
          const auto delta = point.z() - static_cast<double>(candidate.floorZ);
          if (delta < -params.stepHeight || delta > tolerance)
          {
            continue;
          }
          const auto distance = std::abs(delta);
          if (distance < bestDistance)
          {
            bestDistance = distance;
            best = std::pair{column, span};
          }
        }
      }
    }

    if (best)
    {
      return best;
    }
  }

  return std::nullopt;
}

vm::vec3d NavGrid::position(const size_t column, const size_t span) const
{
  const auto ix = static_cast<int>(column % static_cast<size_t>(nx));
  const auto iy = static_cast<int>(column / static_cast<size_t>(nx));
  const auto center = columnCenter(ix, iy);
  return {center.x(), center.y(), static_cast<double>(columns[column][span].floorZ)};
}

NavGrid buildNavGrid(mdl::Map& map, const NavParams& params, const vm::bbox3d& region)
{
  auto grid = NavGrid{};
  grid.params = params;
  grid.bounds = region;

  const auto size = region.size();
  grid.nx = std::max(1, static_cast<int>(std::ceil(size.x() / params.cellSize)));
  grid.ny = std::max(1, static_cast<int>(std::ceil(size.y() / params.cellSize)));

  const auto columnCount = static_cast<size_t>(grid.nx) * static_cast<size_t>(grid.ny);
  auto solid = std::vector<std::vector<Interval>>(columnCount);

  auto brushes = std::vector<const mdl::BrushNode*>{};
  collectBrushes(map.worldNode(), brushes);
  grid.brushCount = brushes.size();

  // Walk the brushes rather than the cells: each brush only touches the columns under its
  // own footprint, which keeps the cost proportional to the geometry instead of to the
  // area of the map.
  for (const auto* brushNode : brushes)
  {
    const auto& brush = brushNode->brush();
    const auto& brushBounds = brush.bounds();
    if (brushBounds.max.z() < region.min.z() || brushBounds.min.z() > region.max.z())
    {
      continue;
    }

    const auto ix0 = std::max(
      0,
      static_cast<int>(
        std::floor((brushBounds.min.x() - region.min.x()) / params.cellSize)));
    const auto ix1 = std::min(
      grid.nx - 1,
      static_cast<int>(
        std::floor((brushBounds.max.x() - region.min.x()) / params.cellSize)));
    const auto iy0 = std::max(
      0,
      static_cast<int>(
        std::floor((brushBounds.min.y() - region.min.y()) / params.cellSize)));
    const auto iy1 = std::min(
      grid.ny - 1,
      static_cast<int>(
        std::floor((brushBounds.max.y() - region.min.y()) / params.cellSize)));

    for (auto iy = iy0; iy <= iy1; ++iy)
    {
      for (auto ix = ix0; ix <= ix1; ++ix)
      {
        const auto center = grid.columnCenter(ix, iy);
        if (const auto extent = verticalExtentAt(brush, center.x(), center.y()))
        {
          solid[grid.columnIndex(ix, iy)].push_back(*extent);
        }
      }
    }
  }

  // Turn the solid intervals into standable surfaces: the air above each solid, when
  // there is enough of it for the agent to stand up in.
  grid.columns.resize(columnCount);
  for (auto column = size_t{0}; column < columnCount; ++column)
  {
    auto& intervals = solid[column];
    mergeIntervals(intervals);

    for (auto i = size_t{0}; i < intervals.size(); ++i)
    {
      const auto floorZ = intervals[i].second;
      const auto ceilingZ =
        i + 1u < intervals.size() ? intervals[i + 1u].first : region.max.z();
      if (floorZ > region.max.z() || ceilingZ - floorZ < params.agentHeight)
      {
        continue;
      }
      grid.columns[column].push_back(
        NavSpan{static_cast<float>(floorZ), static_cast<float>(ceilingZ), false});
    }
  }

  // Mark the spans the agent's body actually fits on. Standing is blocked by walls, not
  // by drops: the edge of a catwalk is somewhere you can stand, a spot half inside a wall
  // is not. Falling is handled separately, when the route is searched.
  const auto radiusCells =
    std::max(0, static_cast<int>(std::ceil(params.agentRadius / params.cellSize - 0.5)));
  for (auto iy = 0; iy < grid.ny; ++iy)
  {
    for (auto ix = 0; ix < grid.nx; ++ix)
    {
      const auto column = grid.columnIndex(ix, iy);
      for (auto& span : grid.columns[column])
      {
        // Clearance is measured from a stride above the floor, not from the floor
        // itself: anything lower than the agent can step onto is a step, not a wall, and
        // treating it as one would wall off every staircase and kerb in the map.
        const auto low = static_cast<double>(span.floorZ) + params.stepHeight;
        const auto high = static_cast<double>(span.floorZ) + params.agentHeight;
        auto clear = true;

        for (auto dy = -radiusCells; dy <= radiusCells && clear; ++dy)
        {
          for (auto dx = -radiusCells; dx <= radiusCells && clear; ++dx)
          {
            const auto cx = ix + dx;
            const auto cy = iy + dy;
            if (cx < 0 || cy < 0 || cx >= grid.nx || cy >= grid.ny)
            {
              continue;
            }
            if (solidBetween(solid[grid.columnIndex(cx, cy)], low, high))
            {
              clear = false;
            }
          }
        }
        span.clear = clear;
      }
    }
  }

  grid.spanOffset.resize(columnCount + 1u);
  for (auto column = size_t{0}; column < columnCount; ++column)
  {
    grid.spanOffset[column] = grid.spanCount;
    grid.spanCount += grid.columns[column].size();
    grid.clearSpanCount += static_cast<size_t>(
      std::ranges::count_if(grid.columns[column], [](const auto& s) { return s.clear; }));
  }
  grid.spanOffset[columnCount] = grid.spanCount;

  return grid;
}

namespace
{

/** The neighbouring spans an agent could move to, with the cost of getting there. */
void forEachNeighbour(
  const NavGrid& grid,
  const size_t column,
  const size_t span,
  const auto& visit)
{
  static constexpr int Dx[] = {1, -1, 0, 0, 1, 1, -1, -1};
  static constexpr int Dy[] = {0, 0, 1, -1, 1, -1, 1, -1};

  const auto ix = static_cast<int>(column % static_cast<size_t>(grid.nx));
  const auto iy = static_cast<int>(column / static_cast<size_t>(grid.nx));
  const auto floorZ = static_cast<double>(grid.columns[column][span].floorZ);
  const auto directions = grid.params.diagonal ? 8 : 4;

  const auto passable = [&](const int cx, const int cy) {
    if (cx < 0 || cy < 0 || cx >= grid.nx || cy >= grid.ny)
    {
      return false;
    }
    const auto other = grid.columnIndex(cx, cy);
    return std::ranges::any_of(grid.columns[other], [&](const auto& candidate) {
      if (!candidate.clear)
      {
        return false;
      }
      const auto delta = static_cast<double>(candidate.floorZ) - floorZ;
      return delta <= grid.params.stepHeight && -delta <= grid.params.maxDrop;
    });
  };

  for (auto direction = 0; direction < directions; ++direction)
  {
    const auto cx = ix + Dx[direction];
    const auto cy = iy + Dy[direction];
    if (cx < 0 || cy < 0 || cx >= grid.nx || cy >= grid.ny)
    {
      continue;
    }
    // Never squeeze through the corner between two walls; a body has width even when the
    // grid says the diagonal cell is open.
    if (
      direction >= 4
      && (!passable(ix + Dx[direction], iy) || !passable(ix, iy + Dy[direction])))
    {
      continue;
    }

    const auto other = grid.columnIndex(cx, cy);
    const auto step = direction < 4 ? grid.params.cellSize
                                    : grid.params.cellSize * std::numbers::sqrt2;

    for (auto otherSpan = size_t{0}; otherSpan < grid.columns[other].size(); ++otherSpan)
    {
      const auto& candidate = grid.columns[other][otherSpan];
      if (!candidate.clear)
      {
        continue;
      }
      const auto delta = static_cast<double>(candidate.floorZ) - floorZ;
      if (delta > grid.params.stepHeight || -delta > grid.params.maxDrop)
      {
        continue;
      }
      // Climbing costs more than walking, and a long drop costs more still, so the search
      // prefers the route a player would actually take.
      const auto cost = step + std::max(0.0, delta) * 2.0 + std::max(0.0, -delta) * 0.25;
      visit(other, otherSpan, cost, delta);
    }
  }
}

} // namespace

PathResult findPath(const NavGrid& grid, const vm::vec3d& from, const vm::vec3d& to)
{
  auto result = PathResult{};
  if (grid.empty())
  {
    result.failure = PathFailure::EmptyGrid;
    return result;
  }

  const auto start = grid.locate(from);
  if (!start)
  {
    result.failure = PathFailure::StartNotWalkable;
    return result;
  }
  const auto goal = grid.locate(to);
  if (!goal)
  {
    result.failure = PathFailure::GoalNotWalkable;
    return result;
  }

  const auto startIndex = grid.nodeIndex(start->first, start->second);
  const auto goalIndex = grid.nodeIndex(goal->first, goal->second);
  const auto goalPosition = grid.position(goal->first, goal->second);

  const auto heuristic = [&](const size_t column, const size_t span) {
    const auto point = grid.position(column, span);
    const auto dx = point.x() - goalPosition.x();
    const auto dy = point.y() - goalPosition.y();
    return std::sqrt(dx * dx + dy * dy);
  };

  auto cost = std::unordered_map<size_t, double>{};
  auto cameFrom = std::unordered_map<size_t, size_t>{};
  auto node = std::unordered_map<size_t, std::pair<size_t, size_t>>{};
  auto open =
    std::priority_queue<QueueEntry, std::vector<QueueEntry>, std::greater<QueueEntry>>{};

  cost[startIndex] = 0.0;
  node[startIndex] = *start;
  open.push({heuristic(start->first, start->second), startIndex});

  auto closestIndex = startIndex;
  auto closestDistance = heuristic(start->first, start->second);
  auto found = false;

  while (!open.empty())
  {
    const auto current = open.top();
    open.pop();

    const auto currentCost = cost.find(current.node);
    if (currentCost == cost.end())
    {
      continue;
    }
    // A stale queue entry for a node we have already improved on.
    if (current.estimate > currentCost->second + heuristic(node[current.node].first, node[current.node].second) + Epsilon)
    {
      continue;
    }

    ++result.expanded;
    if (current.node == goalIndex)
    {
      found = true;
      break;
    }

    const auto [column, span] = node[current.node];
    if (const auto distance = heuristic(column, span); distance < closestDistance)
    {
      closestDistance = distance;
      closestIndex = current.node;
    }

    forEachNeighbour(
      grid,
      column,
      span,
      [&](const size_t other, const size_t otherSpan, const double stepCost, double) {
        const auto otherIndex = grid.nodeIndex(other, otherSpan);
        const auto tentative = currentCost->second + stepCost;
        const auto existing = cost.find(otherIndex);
        if (existing == cost.end() || tentative < existing->second - Epsilon)
        {
          cost[otherIndex] = tentative;
          cameFrom[otherIndex] = current.node;
          node[otherIndex] = {other, otherSpan};
          open.push({tentative + heuristic(other, otherSpan), otherIndex});
        }
      });
  }

  if (!found)
  {
    result.failure = PathFailure::Disconnected;
    const auto& closest = node[closestIndex];
    result.closestApproach = grid.position(closest.first, closest.second);
    result.closestDistance = closestDistance;
    return result;
  }

  auto reversed = std::vector<size_t>{};
  for (auto index = goalIndex;; index = cameFrom[index])
  {
    reversed.push_back(index);
    if (index == startIndex)
    {
      break;
    }
  }
  std::ranges::reverse(reversed);

  result.found = true;
  result.points.reserve(reversed.size());
  for (const auto index : reversed)
  {
    const auto& [column, span] = node[index];
    result.points.push_back(grid.position(column, span));
  }
  for (auto i = size_t{1}; i < result.points.size(); ++i)
  {
    const auto delta = result.points[i] - result.points[i - 1u];
    result.length += vm::length(delta);
    result.maxStepUp = std::max(result.maxStepUp, delta.z());
    result.maxDropDown = std::max(result.maxDropDown, -delta.z());
  }
  return result;
}

ReachResult reachableFrom(const NavGrid& grid, const vm::vec3d& from)
{
  auto result = ReachResult{};
  result.visited.assign(grid.spanCount, 0u);
  if (grid.empty())
  {
    return result;
  }

  const auto start = grid.locate(from);
  if (!start)
  {
    return result;
  }
  result.startWalkable = true;

  const auto cellArea = grid.params.cellSize * grid.params.cellSize;
  auto stack = std::vector<std::pair<size_t, size_t>>{*start};
  result.visited[grid.nodeIndex(start->first, start->second)] = 1u;
  result.bounds = vm::bbox3d{grid.position(start->first, start->second)};

  while (!stack.empty())
  {
    const auto [column, span] = stack.back();
    stack.pop_back();

    ++result.reachedSpans;
    result.floorArea += cellArea;
    result.bounds = vm::merge(result.bounds, grid.position(column, span));

    forEachNeighbour(
      grid, column, span, [&](const size_t other, const size_t otherSpan, double, double) {
        const auto index = grid.nodeIndex(other, otherSpan);
        if (!result.visited[index])
        {
          result.visited[index] = 1u;
          stack.emplace_back(other, otherSpan);
        }
      });
  }

  return result;
}

NavCache::NavCache(mdl::Map& map)
  : m_map{map}
{
  m_notifierConnection +=
    m_map.nodesWereAddedNotifier.connect(this, &NavCache::invalidateForNodes);
  m_notifierConnection +=
    m_map.nodesWereRemovedNotifier.connect(this, &NavCache::invalidateForNodes);
  m_notifierConnection +=
    m_map.nodesDidChangeNotifier.connect(this, &NavCache::invalidateForNodes);
}

NavCache::~NavCache() = default;

const mdl::Map& NavCache::map() const
{
  return m_map;
}

void NavCache::invalidateForNodes(const std::vector<mdl::Node*>&)
{
  m_dirty = true;
}

void NavCache::invalidate()
{
  m_dirty = true;
}

bool NavCache::isStale(const NavParams& params, const vm::bbox3d& region) const
{
  return m_dirty || !m_grid || !(m_params == params) || m_region != region;
}

uint64_t NavCache::generation() const
{
  return m_generation;
}

const NavGrid& NavCache::grid(
  const NavParams& params, const vm::bbox3d& region, bool* rebuilt)
{
  if (isStale(params, region))
  {
    m_grid = std::make_unique<NavGrid>(buildNavGrid(m_map, params, region));
    m_params = params;
    m_region = region;
    m_dirty = false;
    ++m_generation;
    if (rebuilt != nullptr)
    {
      *rebuilt = true;
    }
  }
  else if (rebuilt != nullptr)
  {
    *rebuilt = false;
  }
  return *m_grid;
}

LeakResult findLeaks(
  mdl::Map& map,
  const NavParams& params,
  const vm::bbox3d& region,
  const std::optional<vm::vec3d>& traceFrom)
{
  // Sample the whole volume, not just the standable surfaces: a leak is about the empty
  // space being continuous from outside to inside, which is a three-dimensional question.
  const auto grid = buildNavGrid(map, params, region);
  if (grid.empty())
  {
    return {};
  }

  auto brushes = std::vector<const mdl::BrushNode*>{};
  collectBrushes(map.worldNode(), brushes);

  const auto nx = grid.nx;
  const auto ny = grid.ny;
  const auto nz =
    std::max(1, static_cast<int>(std::ceil(region.size().z() / params.cellSize)));
  const auto columnCount = static_cast<size_t>(nx) * static_cast<size_t>(ny);

  const auto voxel = [&](const int ix, const int iy, const int iz) {
    return (static_cast<size_t>(iz) * static_cast<size_t>(ny) + static_cast<size_t>(iy))
             * static_cast<size_t>(nx)
           + static_cast<size_t>(ix);
  };

  auto blocked = std::vector<uint8_t>(columnCount * static_cast<size_t>(nz), 0u);

  // Mark occupancy by testing each cell against the brush itself, not by sampling a point
  // at the cell's centre. Point sampling silently misses any wall thinner than the cell -
  // and every wall here is 16 units thick - which turns a sealed map into a map full of
  // imaginary leaks. This way the answer does not depend on the cell size.
  for (const auto* brushNode : brushes)
  {
    const auto& brush = brushNode->brush();
    const auto& bounds = brush.bounds();

    const auto lo = [&](const double value, const double origin) {
      return static_cast<int>(std::floor((value - origin) / params.cellSize));
    };
    const auto ix0 = std::max(0, lo(bounds.min.x(), region.min.x()));
    const auto ix1 = std::min(nx - 1, lo(bounds.max.x(), region.min.x()));
    const auto iy0 = std::max(0, lo(bounds.min.y(), region.min.y()));
    const auto iy1 = std::min(ny - 1, lo(bounds.max.y(), region.min.y()));
    const auto iz0 = std::max(0, lo(bounds.min.z(), region.min.z()));
    const auto iz1 = std::min(nz - 1, lo(bounds.max.z(), region.min.z()));

    for (auto iz = iz0; iz <= iz1; ++iz)
    {
      for (auto iy = iy0; iy <= iy1; ++iy)
      {
        for (auto ix = ix0; ix <= ix1; ++ix)
        {
          const auto index = voxel(ix, iy, iz);
          if (blocked[index])
          {
            continue;
          }
          const auto cell = vm::bbox3d{
            vm::vec3d{
              region.min.x() + static_cast<double>(ix) * params.cellSize,
              region.min.y() + static_cast<double>(iy) * params.cellSize,
              region.min.z() + static_cast<double>(iz) * params.cellSize},
            vm::vec3d{
              region.min.x() + static_cast<double>(ix + 1) * params.cellSize,
              region.min.y() + static_cast<double>(iy + 1) * params.cellSize,
              region.min.z() + static_cast<double>(iz + 1) * params.cellSize}};
          if (brush.intersects(cell))
          {
            blocked[index] = 1u;
          }
        }
      }
    }
  }

  // Flood the empty space inward from the edge of the sampled region, which is by
  // construction outside anything the map encloses.
  auto outside = std::vector<uint8_t>(blocked.size(), 0u);
  auto stack = std::vector<std::array<int, 3>>{};
  const auto push = [&](const int ix, const int iy, const int iz) {
    if (ix < 0 || iy < 0 || iz < 0 || ix >= nx || iy >= ny || iz >= nz)
    {
      return;
    }
    const auto index = voxel(ix, iy, iz);
    if (!blocked[index] && !outside[index])
    {
      outside[index] = 1u;
      stack.push_back({ix, iy, iz});
    }
  };

  for (auto iz = 0; iz < nz; ++iz)
  {
    for (auto iy = 0; iy < ny; ++iy)
    {
      push(0, iy, iz);
      push(nx - 1, iy, iz);
    }
    for (auto ix = 0; ix < nx; ++ix)
    {
      push(ix, 0, iz);
      push(ix, ny - 1, iz);
    }
  }
  for (auto iy = 0; iy < ny; ++iy)
  {
    for (auto ix = 0; ix < nx; ++ix)
    {
      push(ix, iy, 0);
      push(ix, iy, nz - 1);
    }
  }

  while (!stack.empty())
  {
    const auto [ix, iy, iz] = stack.back();
    stack.pop_back();
    push(ix + 1, iy, iz);
    push(ix - 1, iy, iz);
    push(ix, iy + 1, iz);
    push(ix, iy - 1, iz);
    push(ix, iy, iz + 1);
    push(ix, iy, iz - 1);
  }

  auto result = LeakResult{};

  // Trace the way out. Knowing that a map leaks is nearly useless on its own - the flood
  // fills the whole interior, so every interior cell looks like a leak. Walking a route
  // from inside to open air and reporting it is what actually points at the hole: the
  // place the path crosses what should have been a wall.
  if (traceFrom)
  {
    auto ix = 0;
    auto iy = 0;
    auto iz = 0;
    const auto inRange = [&](const int x, const int y, const int z) {
      return x >= 0 && y >= 0 && z >= 0 && x < nx && y < ny && z < nz;
    };
    ix = static_cast<int>(std::floor((traceFrom->x() - region.min.x()) / params.cellSize));
    iy = static_cast<int>(std::floor((traceFrom->y() - region.min.y()) / params.cellSize));
    iz = static_cast<int>(std::floor((traceFrom->z() - region.min.z()) / params.cellSize));

    // A caller naturally passes a standing position - the player start, or one of the leak
    // points this very function reports, both of which are at the agent's feet. That cell
    // straddles the floor and so is solid, and tracing from a solid cell finds nothing.
    // Rather than silently returning no route, look for open air nearby: straight up first,
    // because a floor is the usual reason the cell is solid, then out to the sides.
    if (inRange(ix, iy, iz) && blocked[voxel(ix, iy, iz)])
    {
      const auto lift = static_cast<int>(std::ceil(params.agentHeight / params.cellSize));
      auto found = false;
      for (auto dz = 1; dz <= lift && !found; ++dz)
      {
        if (inRange(ix, iy, iz + dz) && !blocked[voxel(ix, iy, iz + dz)])
        {
          iz += dz;
          found = true;
        }
      }
      for (auto radius = 1; radius <= 2 && !found; ++radius)
      {
        for (auto dz = 0; dz <= lift && !found; ++dz)
        {
          for (auto dy = -radius; dy <= radius && !found; ++dy)
          {
            for (auto dx = -radius; dx <= radius && !found; ++dx)
            {
              if (
                inRange(ix + dx, iy + dy, iz + dz)
                && !blocked[voxel(ix + dx, iy + dy, iz + dz)])
              {
                ix += dx;
                iy += dy;
                iz += dz;
                found = true;
              }
            }
          }
        }
      }
    }

    if (inRange(ix, iy, iz) && !blocked[voxel(ix, iy, iz)])
    {
      auto cameFrom = std::unordered_map<size_t, size_t>{};
      auto seen = std::vector<uint8_t>(blocked.size(), 0u);
      auto queue = std::deque<std::array<int, 3>>{{ix, iy, iz}};
      seen[voxel(ix, iy, iz)] = 1u;
      auto exit = std::optional<std::array<int, 3>>{};

      while (!queue.empty() && !exit)
      {
        const auto [cx, cy, cz] = queue.front();
        queue.pop_front();
        if (cx == 0 || cy == 0 || cz == 0 || cx == nx - 1 || cy == ny - 1 || cz == nz - 1)
        {
          exit = std::array<int, 3>{cx, cy, cz};
          break;
        }
        static constexpr int Dx[] = {1, -1, 0, 0, 0, 0};
        static constexpr int Dy[] = {0, 0, 1, -1, 0, 0};
        static constexpr int Dz[] = {0, 0, 0, 0, 1, -1};
        for (auto d = 0; d < 6; ++d)
        {
          const auto tx = cx + Dx[d];
          const auto ty = cy + Dy[d];
          const auto tz = cz + Dz[d];
          if (!inRange(tx, ty, tz))
          {
            continue;
          }
          const auto index = voxel(tx, ty, tz);
          if (blocked[index] || seen[index])
          {
            continue;
          }
          seen[index] = 1u;
          cameFrom[index] = voxel(cx, cy, cz);
          queue.push_back({tx, ty, tz});
        }
      }

      if (exit)
      {
        auto trail = std::vector<size_t>{};
        for (auto index = voxel((*exit)[0], (*exit)[1], (*exit)[2]);;)
        {
          trail.push_back(index);
          const auto it = cameFrom.find(index);
          if (it == cameFrom.end())
          {
            break;
          }
          index = it->second;
        }
        std::ranges::reverse(trail);

        // Thin the trail to its turns so the report is readable.
        auto previous = vm::vec3d{};
        for (auto i = size_t{0}; i < trail.size(); ++i)
        {
          const auto index = trail[i];
          const auto cz = static_cast<int>(index / (columnCount));
          const auto rest = index % columnCount;
          const auto cy = static_cast<int>(rest / static_cast<size_t>(nx));
          const auto cx = static_cast<int>(rest % static_cast<size_t>(nx));
          const auto point = vm::vec3d{
            region.min.x() + (static_cast<double>(cx) + 0.5) * params.cellSize,
            region.min.y() + (static_cast<double>(cy) + 0.5) * params.cellSize,
            region.min.z() + (static_cast<double>(cz) + 0.5) * params.cellSize};
          if (i == 0u || i + 1u == trail.size() || vm::length(point - previous) > 96.0)
          {
            result.escapePath.push_back(point);
            previous = point;
          }
        }
      }
    }
  }

  // Anywhere the player can stand that the outside reached is a hole in the shell.
  for (auto iy = 0; iy < ny; ++iy)
  {
    for (auto ix = 0; ix < nx; ++ix)
    {
      const auto column = grid.columnIndex(ix, iy);
      for (const auto& span : grid.columns[column])
      {
        if (!span.clear)
        {
          continue;
        }
        // Only roofed space counts. The outside reaching an outdoor surface - the top of
        // a sealed building, say - is not a leak, it is the outside doing its job; a
        // sealed interior is one with something over it.
        if (static_cast<double>(span.ceilingZ) >= region.max.z() - params.cellSize)
        {
          continue;
        }
        const auto probeZ = static_cast<double>(span.floorZ) + params.cellSize;
        const auto iz =
          static_cast<int>(std::floor((probeZ - region.min.z()) / params.cellSize));
        if (iz < 0 || iz >= nz || !outside[voxel(ix, iy, iz)])
        {
          continue;
        }
        ++result.leakingSpans;
        result.sealed = false;
        // Report a manageable sample rather than every cell of a large breach.
        if (result.leakPoints.size() < 24u)
        {
          const auto center = grid.columnCenter(ix, iy);
          result.leakPoints.push_back(
            vm::vec3d{center.x(), center.y(), static_cast<double>(span.floorZ)});
        }
      }
    }
  }
  return result;
}

std::vector<std::pair<double, double>> solidColumn(
  mdl::Map& map, const double x, const double y)
{
  auto brushes = std::vector<const mdl::BrushNode*>{};
  collectBrushes(map.worldNode(), brushes);

  auto intervals = std::vector<Interval>{};
  for (const auto* brushNode : brushes)
  {
    const auto& brush = brushNode->brush();
    const auto& bounds = brush.bounds();
    if (x < bounds.min.x() || x > bounds.max.x() || y < bounds.min.y() || y > bounds.max.y())
    {
      continue;
    }
    if (const auto extent = verticalExtentAt(brush, x, y))
    {
      intervals.push_back(*extent);
    }
  }
  mergeIntervals(intervals);
  return intervals;
}

bool isSolidAt(mdl::Map& map, const vm::vec3d& point)
{
  const auto intervals = solidColumn(map, point.x(), point.y());
  return std::ranges::any_of(intervals, [&](const auto& interval) {
    return point.z() >= interval.first - Epsilon && point.z() <= interval.second + Epsilon;
  });
}

std::optional<double> floorBelow(mdl::Map& map, const vm::vec3d& point)
{
  const auto intervals = solidColumn(map, point.x(), point.y());
  auto best = std::optional<double>{};
  for (const auto& interval : intervals)
  {
    if (interval.second <= point.z() + Epsilon && (!best || interval.second > *best))
    {
      best = interval.second;
    }
  }
  return best;
}

vm::bbox3d defaultNavRegion(mdl::Map& map)
{
  auto brushes = std::vector<const mdl::BrushNode*>{};
  collectBrushes(map.worldNode(), brushes);

  auto bounds = std::optional<vm::bbox3d>{};
  for (const auto* brushNode : brushes)
  {
    bounds = bounds ? vm::merge(*bounds, brushNode->brush().bounds())
                    : brushNode->brush().bounds();
  }
  if (!bounds)
  {
    return vm::bbox3d{vm::vec3d{-64, -64, -64}, vm::vec3d{64, 64, 64}};
  }

  // A little air above the top surface, so a rooftop still has headroom to stand in.
  return vm::bbox3d{
    bounds->min - vm::vec3d{16, 16, 16}, bounds->max + vm::vec3d{16, 16, 128}};
}

std::string describe(const PathFailure failure)
{
  switch (failure)
  {
  case PathFailure::None:
    return "";
  case PathFailure::EmptyGrid:
    return "the map has no walkable surface at all - check that it has floors, and that "
           "the region covers them";
  case PathFailure::StartNotWalkable:
    return "there is nowhere to stand at the start: it is inside solid geometry, over a "
           "hole, or in a space too low for the agent to stand up in";
  case PathFailure::GoalNotWalkable:
    return "there is nowhere to stand at the goal: it is inside solid geometry, over a "
           "hole, or in a space too low for the agent to stand up in";
  case PathFailure::Disconnected:
    return "both ends are standable but nothing joins them - the gap is at the closest "
           "approach reported here, which is usually a doorway that was never cut, a "
           "corridor that stops short of the wall it should meet, or a drop too big to "
           "survive";
  }
  return "";
}

} // namespace tb::mcp::nav

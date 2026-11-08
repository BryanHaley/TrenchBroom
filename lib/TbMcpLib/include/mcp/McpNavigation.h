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

#include "vm/bbox.h"
#include "vm/vec.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace tb::mdl
{
class Map;
class Node;
} // namespace tb::mdl

namespace tb::mcp::nav
{

/**
 * The body the map is being tested for. The defaults describe a Quake/Half-Life player:
 * 32 units across, 72 tall, able to step 18 units up without jumping.
 */
struct NavParams
{
  double cellSize = 16.0;
  double agentHeight = 72.0;
  double agentRadius = 16.0;
  double stepHeight = 18.0;
  /** How far the agent may drop to a lower surface and keep going. */
  double maxDrop = 384.0;
  /** Lets the agent cross diagonally, but never through the corner between two walls. */
  bool diagonal = true;

  bool operator==(const NavParams& other) const = default;
};

/** One standable surface in a column: a floor with enough clear air above it. */
struct NavSpan
{
  float floorZ = 0.0f;
  float ceilingZ = 0.0f;
  /** False when the agent's body would intersect a wall while standing here. */
  bool clear = false;
};

/**
 * A walkable height field over the map, in the shape Recast-style navigation uses: the
 * map is sampled on a grid in x and y, and each column keeps every surface that an agent
 * could stand on, so stacked geometry - a catwalk over a floor, a tunnel under a room -
 * is represented properly rather than being flattened to a single height.
 *
 * Spans are numbered from the bottom of each column. A (column, span) pair identifies one
 * standable place in the map and is what the search works on.
 */
struct NavGrid
{
  NavParams params;
  vm::bbox3d bounds;
  int nx = 0;
  int ny = 0;
  /** nx * ny columns, in x-major order; each holds its spans from the ground up. */
  std::vector<std::vector<NavSpan>> columns;
  /** Prefix sum over column span counts, so a (column, span) pair has a dense index. */
  std::vector<size_t> spanOffset;
  size_t spanCount = 0;
  size_t clearSpanCount = 0;
  /** How many brushes went into the field, for reporting. */
  size_t brushCount = 0;

  bool empty() const;
  size_t columnIndex(int ix, int iy) const;
  vm::vec2d columnCenter(int ix, int iy) const;
  /** The dense index of one span, for marking it in a flat array. */
  size_t nodeIndex(size_t column, size_t span) const;

  /** Which cell a world position falls in; false when it is outside the sampled area. */
  bool cellAt(const vm::vec3d& point, int& ix, int& iy) const;

  /**
   * The standable surface at or just below `point`, within `tolerance`. This is how a
   * caller's "walk from here" position becomes a node: it is forgiving about height, so
   * an entity origin that sits a little above the floor still resolves.
   */
  std::optional<std::pair<size_t, size_t>> locate(
    const vm::vec3d& point, double tolerance = 96.0) const;

  /** The world position an agent standing on this span occupies, at its feet. */
  vm::vec3d position(size_t column, size_t span) const;
};

enum class PathFailure
{
  None,
  /** The map has no walkable surface at all in the sampled region. */
  EmptyGrid,
  /** There is nowhere to stand at the start, so the agent could never begin. */
  StartNotWalkable,
  /** There is nowhere to stand at the goal. */
  GoalNotWalkable,
  /** Both ends are standable, but no route joins them. */
  Disconnected,
};

struct PathResult
{
  bool found = false;
  PathFailure failure = PathFailure::None;
  /** The route, at the agent's feet, from start to goal. */
  std::vector<vm::vec3d> points;
  double length = 0.0;
  /** The largest single step up and drop down along the route. */
  double maxStepUp = 0.0;
  double maxDropDown = 0.0;
  size_t expanded = 0;
  /**
   * When the route fails because the ends are disconnected, the reachable point that came
   * closest to the goal - which is where the missing connection belongs.
   */
  std::optional<vm::vec3d> closestApproach;
  double closestDistance = 0.0;
};

/** Everything reachable on foot from one starting place. */
struct ReachResult
{
  /** One entry per span, indexed by NavGrid::nodeIndex. */
  std::vector<uint8_t> visited;
  size_t reachedSpans = 0;
  double floorArea = 0.0;
  vm::bbox3d bounds;
  bool startWalkable = false;
};

/**
 * Samples the map into a walkable height field. Only world geometry and solid brush
 * entities block movement; `func_illusionary` and point entities do not.
 */
NavGrid buildNavGrid(mdl::Map& map, const NavParams& params, const vm::bbox3d& region);

/** A* over the height field, 4- or 8-connected depending on `params.diagonal`. */
PathResult findPath(const NavGrid& grid, const vm::vec3d& from, const vm::vec3d& to);

/** Flood fill from one place, which is how unreachable parts of a map are found. */
ReachResult reachableFrom(const NavGrid& grid, const vm::vec3d& from);

/**
 * Holds the height field between calls and rebuilds it when the map changes. Sampling a
 * whole map is far too slow to redo for every query, and the field is only valid for the
 * geometry it was built from, so the cache listens for edits and drops itself.
 */
class NavCache
{
private:
  mdl::Map& m_map;
  std::unique_ptr<NavGrid> m_grid;
  NavParams m_params;
  vm::bbox3d m_region;
  bool m_dirty = true;
  uint64_t m_generation = 0;
  NotifierConnection m_notifierConnection;

  void invalidateForNodes(const std::vector<mdl::Node*>& nodes);

public:
  explicit NavCache(mdl::Map& map);
  ~NavCache();

  const mdl::Map& map() const;

  /**
   * The height field for these parameters, building it if the map has changed since or
   * the parameters differ. `rebuilt` reports whether this call did the work.
   */
  const NavGrid& grid(
    const NavParams& params, const vm::bbox3d& region, bool* rebuilt = nullptr);

  /** True when the next `grid` call would have to rebuild. */
  bool isStale(const NavParams& params, const vm::bbox3d& region) const;
  /** Bumped every rebuild, so a caller can tell one field from another. */
  uint64_t generation() const;
  void invalidate();
};

/** Where the sealed interior of the map opens onto the void outside it. */
struct LeakResult
{
  bool sealed = true;
  /** Interior standing positions that the outside can reach. */
  std::vector<vm::vec3d> leakPoints;
  size_t leakingSpans = 0;
  /**
   * The route the void takes to get in, from an interior point out to open air. Where it
   * crosses the shell is the hole - which is the only part of a leak report anyone can
   * act on.
   */
  std::vector<vm::vec3d> escapePath;
};

/**
 * Finds holes in the shell by flooding the empty space from outside the map and seeing
 * whether it gets in.
 *
 * A Quake-style map has to be watertight: the interior must not connect to the void, or
 * the compiler cannot decide what is inside and the level leaks light and geometry. The
 * gaps that cause it are rarely visible from inside - they are usually a wall that stops
 * short, or a carve that went one brush too far - so they need to be searched for rather
 * than looked for.
 */
LeakResult findLeaks(
  mdl::Map& map,
  const NavParams& params,
  const vm::bbox3d& region,
  const std::optional<vm::vec3d>& traceFrom = std::nullopt);

/**
 * Probes of the solid geometry in one vertical column. The builders use these to ask what
 * is actually next to the thing they are about to build - whether a deck edge has a wall
 * beside it or a drop, whether a post would land on anything - so generated geometry can
 * respond to the map instead of being placed blind.
 */
std::vector<std::pair<double, double>> solidColumn(mdl::Map& map, double x, double y);

/** True when solid geometry occupies `point`. */
bool isSolidAt(mdl::Map& map, const vm::vec3d& point);

/** The top of the nearest solid surface at or below `point`, if there is one. */
std::optional<double> floorBelow(mdl::Map& map, const vm::vec3d& point);

/** The whole map's bounds, padded, which is what the nav commands sample by default. */
vm::bbox3d defaultNavRegion(mdl::Map& map);

std::string describe(PathFailure failure);

} // namespace tb::mcp::nav

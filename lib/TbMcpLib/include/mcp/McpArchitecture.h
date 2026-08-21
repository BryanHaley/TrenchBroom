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

#include "mcp/McpBuildUtils.h"
#include "mcp/McpShapes.h"

#include "vm/vec.h"

#include <string>
#include <vector>

namespace tb::mcp
{
class McpArgs;

/**
 * Reads a room outline. Accepts explicit `points`, or a named `shape` with its own
 * parameters - circle, ellipse, polygon, l, t, u, cross, trapezoid or rect - so a caller
 * can ask for an octagonal or L-shaped room without working out the corners.
 */
std::vector<vm::vec2d> parseFootprint(const McpArgs& args, const std::string& key);

/** Reads a wall path: either an explicit `path` of points, or an `arc` description. */
std::vector<vm::vec3d> parseWallPath(const McpArgs& args);

/** The openings declared for one edge or segment of a wall, in segment-local coordinates.
 */
std::vector<Opening> openingsForEdge(
  const McpArgs& args,
  size_t edge,
  const vm::vec3d& from,
  const vm::vec3d& to,
  double baseZ);

/**
 * One run of wall from `from` to `to`, split around its openings. `extend` stretches the
 * run at each end so that neighbouring walls overlap at corners instead of leaving a gap.
 */
shapes::BrushSet wallSegmentWithOpenings(
  const vm::vec3d& from,
  const vm::vec3d& to,
  double height,
  double thickness,
  const std::vector<Opening>& openings,
  double extend,
  double offset);

shapes::ArchStyle archStyleFromString(const std::string& name);

} // namespace tb::mcp

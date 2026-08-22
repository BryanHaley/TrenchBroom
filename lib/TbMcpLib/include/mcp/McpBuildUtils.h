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

#include "mcp/McpShapes.h"
#include "mdl/BrushBuilder.h"

#include "vm/bbox.h"

#include <string>
#include <vector>

namespace tb::mdl
{
struct FlagsConfig;
class Brush;
class BrushNode;
class Map;
class Node;
} // namespace tb::mdl

namespace tb::mcp
{

/** A door or window, in wall-local coordinates: h runs along the wall, z is up. */
struct Opening
{
  double h0 = 0.0;
  double h1 = 0.0;
  double z0 = 0.0;
  double z1 = 0.0;
};

/** One solid piece of a wall, as {h0, h1, z0, z1}. */
using WallPiece = std::array<double, 4>;

/**
 * Splits a wall rectangle into the solid pieces left over once the openings are removed.
 * Working this out analytically rather than with CSG keeps a wall down to a handful of
 * clean axis-aligned brushes, and avoids carving whatever else happens to touch it.
 */
std::vector<WallPiece> splitWall(
  double hMin,
  double hMax,
  double zMin,
  double zMax,
  const std::vector<Opening>& openings);

/**
 * Resolves a list of flag names from the game config into a bit mask, so callers can say
 * "sky" and "light" rather than looking up the numbers a particular game happens to use.
 */
int resolveFlagNames(
  const mdl::FlagsConfig& config,
  const std::vector<std::string>& names,
  const std::string& parameterName);

/**
 * Turns generated point sets into brushes. Each point set becomes one brush via its
 * convex hull, and the count is capped so a mis-typed segment count cannot flood the map.
 */
std::vector<mdl::Brush> buildBrushes(
  const mdl::BrushBuilder& builder,
  const shapes::BrushSet& brushSets,
  const std::string& material,
  const std::string& what);

/** A BrushBuilder configured with the map's format, bounds and default face attributes.
 */
mdl::BrushBuilder makeBrushBuilder(const mdl::Map& map);

vm::bbox3d snapBounds(const mdl::Map& map, const vm::bbox3d& bounds);

/** Rejects boxes with zero extent, which would otherwise produce an invalid brush. */
void requireNonDegenerate(const vm::bbox3d& bounds, const std::string& parameterName);

/**
 * Adds brushes to the current layer or open group. Must be called inside a transaction;
 * returns an empty vector if the map refused them.
 */
std::vector<mdl::BrushNode*> addBrushes(
  mdl::Map& map, std::vector<mdl::Brush> brushes, bool select);

std::vector<mdl::Node*> toNodeVector(const std::vector<mdl::BrushNode*>& brushNodes);

} // namespace tb::mcp

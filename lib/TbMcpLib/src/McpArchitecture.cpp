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

#include "mcp/McpArchitecture.h"

#include "mcp/McpArgs.h"
#include "mcp/McpError.h"

#include "vm/scalar.h"

#include <algorithm>
#include <cmath>

namespace tb::mcp
{

std::vector<vm::vec2d> parseFootprint(const McpArgs& args, const std::string& key)
{
  const auto footprint = args.requireObject(key);

  if (footprint.has("points"))
  {
    auto result = std::vector<vm::vec2d>{};
    for (const auto& p : footprint.vec3Array("points"))
    {
      // 2d points are accepted as [x, y]; vec3Array tolerates the third component.
      result.push_back(vm::vec2d{p.x(), p.y()});
    }
    if (result.size() < 3u)
    {
      throwMcpError("{}.points: an outline needs at least 3 corners", key);
    }
    return result;
  }

  const auto shape = footprint.requireEnum(
    "shape",
    {"rect", "circle", "ellipse", "polygon", "l", "t", "u", "cross", "trapezoid"});

  const auto planBounds = [&] {
    const auto bounds = footprint.requireBounds("bounds");
    return std::pair{
      vm::vec2d{bounds.min.x(), bounds.min.y()},
      vm::vec2d{bounds.max.x(), bounds.max.y()}};
  };

  if (shape == "rect")
  {
    const auto [min, max] = planBounds();
    return {
      {min.x(), min.y()}, {max.x(), max.y()}, {max.x(), max.y()}, {min.x(), max.y()}};
  }
  if (shape == "circle")
  {
    return shapes::regularPolygon(
      footprint.requireVec2d("center"),
      footprint.requireNumber("radius"),
      footprint.count("sides", 24u),
      footprint.number("rotation", 0.0));
  }
  if (shape == "polygon")
  {
    return shapes::regularPolygon(
      footprint.requireVec2d("center"),
      footprint.requireNumber("radius"),
      footprint.count("sides", 8u),
      footprint.number("rotation", 0.0));
  }
  if (shape == "ellipse")
  {
    return shapes::ellipseOutline(
      footprint.requireVec2d("center"),
      footprint.requireVec2d("radii"),
      footprint.count("sides", 24u),
      footprint.number("rotation", 0.0));
  }

  const auto [min, max] = planBounds();
  if (shape == "l")
  {
    return shapes::lShape(
      min, max, footprint.requireVec2d("notch"), footprint.count("corner", 0u));
  }
  if (shape == "t")
  {
    return shapes::tShape(
      min,
      max,
      footprint.requireNumber("bar_depth"),
      footprint.requireNumber("stem_width"));
  }
  if (shape == "u")
  {
    return shapes::uShape(
      min,
      max,
      footprint.requireNumber("notch_width"),
      footprint.requireNumber("notch_depth"));
  }
  if (shape == "cross")
  {
    return shapes::crossShape(
      min,
      max,
      footprint.requireNumber("arm_width_x"),
      footprint.requireNumber("arm_width_y"));
  }
  return shapes::trapezoid(min, max, footprint.requireNumber("top_width"));
}

std::vector<vm::vec3d> parseWallPath(const McpArgs& args)
{
  if (const auto arc = args.optionalObject("arc"))
  {
    const auto radii = arc->has("radii") ? arc->requireVec2d("radii")
                                         : vm::vec2d::fill(arc->requireNumber("radius"));
    const auto z = arc->number("z", 0.0);

    auto result = std::vector<vm::vec3d>{};
    for (const auto& p : shapes::arcOutline(
           arc->requireVec2d("center"),
           radii,
           arc->number("start_angle", 0.0),
           arc->number("end_angle", 180.0),
           arc->count("segments", 12u)))
    {
      result.push_back(vm::vec3d{p.x(), p.y(), z});
    }
    return result;
  }

  const auto path = args.vec3Array("path");
  if (path.size() < 2u)
  {
    throw McpError{"path: a wall needs at least two points, or give an \"arc\" instead"};
  }
  return path;
}

std::vector<Opening> openingsForEdge(
  const McpArgs& args,
  const size_t edge,
  const vm::vec3d& from,
  const vm::vec3d& to,
  const double baseZ)
{
  const auto span = vm::length(vm::vec3d{to.x() - from.x(), to.y() - from.y(), 0});

  auto result = std::vector<Opening>{};
  for (const auto& openingArgs : args.objectArray("openings"))
  {
    if (openingArgs.count("edge", 0u) != edge)
    {
      continue;
    }

    const auto width = openingArgs.number("width", 64.0);
    const auto height = openingArgs.number("height", 96.0);
    const auto sill = openingArgs.number("sill", 0.0);
    if (width <= 0.0 || height <= 0.0)
    {
      throw McpError{"openings.width/height: expected positive sizes"};
    }

    // Position along the run: measured from its start with "at", or from its middle with
    // "offset", which is easier when you just want it centred.
    const auto center = openingArgs.has("at")
                          ? openingArgs.requireNumber("at")
                          : span / 2.0 + openingArgs.number("offset", 0.0);

    if (center - width / 2.0 < -0.001 || center + width / 2.0 > span + 0.001)
    {
      throwMcpError(
        "openings: a {} unit opening centred {} units along edge {} does not fit in its "
        "{} "
        "unit run - an opening has to sit inside a single run, so use a narrower "
        "opening, "
        "or fewer segments so each run is longer",
        width,
        center,
        edge,
        span);
    }

    result.push_back(Opening{
      center - width / 2.0, center + width / 2.0, baseZ + sill, baseZ + sill + height});
  }
  return result;
}

shapes::BrushSet wallSegmentWithOpenings(
  const vm::vec3d& from,
  const vm::vec3d& to,
  const double height,
  const double thickness,
  const std::vector<Opening>& openings,
  const double extend,
  const double offset)
{
  const auto horizontal = vm::vec3d{to.x() - from.x(), to.y() - from.y(), 0};
  if (vm::is_zero(horizontal, vm::Cd::almost_zero()))
  {
    throw McpError{"path: two consecutive wall points are in the same place"};
  }

  const auto direction = vm::normalize(horizontal);
  const auto span = vm::length(horizontal);
  const auto across = vm::cross(direction, vm::vec3d{0, 0, 1}) * offset;
  const auto baseZ = from.z();

  auto result = shapes::BrushSet{};
  for (const auto& [h0, h1, z0, z1] :
       splitWall(0.0, span, baseZ, baseZ + height, openings))
  {
    // Only the true ends of the run are stretched; interior cuts around an opening must
    // stay where they are or the opening closes up again.
    const auto a = h0 <= 0.001 ? -extend : h0;
    const auto b = h1 >= span - 0.001 ? span + extend : h1;

    const auto start = from + direction * a + across + vm::vec3d{0, 0, z0 - baseZ};
    const auto end = from + direction * b + across + vm::vec3d{0, 0, z0 - baseZ};
    result.push_back(shapes::orientedBox(start, end, thickness, z1 - z0));
  }
  return result;
}

shapes::ArchStyle archStyleFromString(const std::string& name)
{
  if (name == "segmental")
  {
    return shapes::ArchStyle::Segmental;
  }
  if (name == "pointed")
  {
    return shapes::ArchStyle::Pointed;
  }
  if (name == "horseshoe")
  {
    return shapes::ArchStyle::Horseshoe;
  }
  if (name == "elliptical")
  {
    return shapes::ArchStyle::Elliptical;
  }
  if (name == "flat")
  {
    return shapes::ArchStyle::Flat;
  }
  return shapes::ArchStyle::Round;
}

} // namespace tb::mcp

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

#include "mcp/McpProps.h"

#include "mcp/McpError.h"

#include "vm/mat.h"
#include "vm/mat_ext.h"
#include "vm/vec.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace tb::mcp::props
{
namespace
{

using shapes::BrushPoints;
using shapes::BrushSet;

vm::bbox3d box(
  const double x0,
  const double y0,
  const double z0,
  const double x1,
  const double y1,
  const double z1)
{
  return vm::bbox3d{
    vm::vec3d{std::min(x0, x1), std::min(y0, y1), std::min(z0, z1)},
    vm::vec3d{std::max(x0, x1), std::max(y0, y1), std::max(z0, z1)}};
}

/**
 * Adds a box, skipping any that has collapsed or inverted so callers can be careless.
 *
 * Deliberately compares the corners rather than asking for the size: a box whose min has
 * been pushed past its max is not valid, and vm::bbox asserts rather than returning a
 * negative size for it.
 */
void add(BrushSet& out, const vm::bbox3d& bounds)
{
  if (
    bounds.min.x() + 0.5 < bounds.max.x() && bounds.min.y() + 0.5 < bounds.max.y()
    && bounds.min.z() + 0.5 < bounds.max.z())
  {
    out.push_back(shapes::boxPoints(bounds));
  }
}

/** A convex prism over a regular polygon - one brush, not a triangulated fan. */
void addPrism(
  BrushSet& out,
  const vm::vec2d& center,
  const double radiusX,
  const double radiusY,
  const double z0,
  const double z1,
  const size_t sides)
{
  if (z1 - z0 < 0.5 || radiusX < 0.5 || radiusY < 0.5)
  {
    return;
  }
  auto points = BrushPoints{};
  for (auto i = size_t{0}; i < sides; ++i)
  {
    const auto angle =
      2.0 * std::numbers::pi * static_cast<double>(i) / static_cast<double>(sides);
    const auto x = center.x() + std::cos(angle) * radiusX;
    const auto y = center.y() + std::sin(angle) * radiusY;
    points.push_back(vm::vec3d{x, y, z0});
    points.push_back(vm::vec3d{x, y, z1});
  }
  out.push_back(std::move(points));
}

/** Four legs at the corners of `bounds`, inset and running between two heights. */
void addLegs(
  BrushSet& out,
  const vm::bbox3d& bounds,
  const double inset,
  const double size,
  const double z0,
  const double z1)
{
  const auto xs = {bounds.min.x() + inset, bounds.max.x() - inset - size};
  const auto ys = {bounds.min.y() + inset, bounds.max.y() - inset - size};
  for (const auto x : xs)
  {
    for (const auto y : ys)
    {
      add(out, box(x, y, z0, x + size, y + size, z1));
    }
  }
}

BrushSet table(const vm::bbox3d& b, const bool withShelf)
{
  auto out = BrushSet{};
  const auto size = b.size();
  const auto topThickness = std::clamp(size.z() * 0.12, 4.0, 8.0);
  const auto legSize = std::clamp(std::min(size.x(), size.y()) * 0.09, 4.0, 8.0);
  const auto topZ = b.max.z();

  add(out, box(b.min.x(), b.min.y(), topZ - topThickness, b.max.x(), b.max.y(), topZ));
  addLegs(out, b, legSize * 0.5, legSize, b.min.z(), topZ - topThickness);

  if (withShelf)
  {
    // A lower shelf turns a table into somewhere things are kept, which reads as a room
    // in use rather than a room that has been furnished.
    const auto shelfZ = b.min.z() + size.z() * 0.3;
    add(
      out,
      box(
        b.min.x() + legSize,
        b.min.y() + legSize,
        shelfZ,
        b.max.x() - legSize,
        b.max.y() - legSize,
        shelfZ + 4.0));
  }
  return out;
}

BrushSet block(const vm::bbox3d& b)
{
  auto out = BrushSet{};
  const auto size = b.size();
  const auto topThickness = std::clamp(size.z() * 0.3, 10.0, 24.0);
  const auto inset = std::clamp(std::min(size.x(), size.y()) * 0.12, 4.0, 12.0);

  add(out, box(b.min.x(), b.min.y(), b.max.z() - topThickness, b.max.x(), b.max.y(), b.max.z()));
  add(
    out,
    box(
      b.min.x() + inset,
      b.min.y() + inset,
      b.min.z(),
      b.max.x() - inset,
      b.max.y() - inset,
      b.max.z() - topThickness));
  return out;
}

BrushSet shelf(const vm::bbox3d& b, const size_t levels)
{
  auto out = BrushSet{};
  const auto size = b.size();
  const auto upright = std::clamp(std::min(size.x(), size.y()) * 0.1, 4.0, 8.0);

  addLegs(out, b, 0.0, upright, b.min.z(), b.max.z());

  const auto count = std::max(size_t{2}, levels);
  for (auto i = size_t{0}; i < count; ++i)
  {
    // Shelves sit from the floor up to just under the top, so the rack reads as full
    // height rather than as a table with extra legs.
    const auto t = static_cast<double>(i) / static_cast<double>(count - 1u);
    const auto z = b.min.z() + (size.z() - 6.0) * t;
    add(out, box(b.min.x(), b.min.y(), z, b.max.x(), b.max.y(), z + 4.0));
  }
  return out;
}

BrushSet drum(const vm::bbox3d& b, const size_t sides)
{
  auto out = BrushSet{};
  const auto center = vm::vec2d{b.center().x(), b.center().y()};
  const auto rx = b.size().x() / 2.0;
  const auto ry = b.size().y() / 2.0;

  addPrism(out, center, rx * 0.94, ry * 0.94, b.min.z(), b.max.z(), sides);
  for (const auto t : {0.22, 0.72})
  {
    const auto z = b.min.z() + b.size().z() * t;
    addPrism(out, center, rx, ry, z, z + 5.0, sides);
  }
  return out;
}

BrushSet tank(const vm::bbox3d& b, const size_t sides)
{
  auto out = BrushSet{};
  const auto center = vm::vec2d{b.center().x(), b.center().y()};
  const auto rx = b.size().x() / 2.0;
  const auto ry = b.size().y() / 2.0;
  const auto legHeight = std::clamp(b.size().z() * 0.12, 8.0, 24.0);

  addLegs(out, b, rx * 0.35, std::clamp(rx * 0.16, 4.0, 10.0), b.min.z(), b.min.z() + legHeight);
  addPrism(out, center, rx * 0.92, ry * 0.92, b.min.z() + legHeight, b.max.z() - 8.0, sides);
  addPrism(out, center, rx, ry, b.max.z() - 8.0, b.max.z(), sides);
  return out;
}

BrushSet cabinet(const vm::bbox3d& b, const PropFacing facing)
{
  auto out = BrushSet{};
  const auto depth = 4.0;

  // The carcass stops short of the front so the door can sit proud of it; that shadow line
  // is the whole reason a cabinet reads as a cabinet and not as a box.
  auto carcass = b;
  auto door = b;
  switch (facing)
  {
  case PropFacing::NegY:
    carcass.min[1] += depth;
    door.max[1] = b.min.y() + depth;
    break;
  case PropFacing::PosY:
    carcass.max[1] -= depth;
    door.min[1] = b.max.y() - depth;
    break;
  case PropFacing::NegX:
    carcass.min[0] += depth;
    door.max[0] = b.min.x() + depth;
    break;
  case PropFacing::PosX:
    carcass.max[0] -= depth;
    door.min[0] = b.max.x() - depth;
    break;
  }

  add(out, carcass);

  // Inset the door plate only on the axes that have room for it; a shallow cabinet has
  // almost no depth to give away on the facing axis.
  const auto alongX = facing == PropFacing::NegX || facing == PropFacing::PosX;
  auto face = door;
  const auto insetFor = [](const double extent) {
    return std::clamp(3.0, 0.0, std::max(0.0, extent / 2.0 - 1.0));
  };
  if (!alongX)
  {
    const auto ix = insetFor(face.max.x() - face.min.x());
    face.min[0] += ix;
    face.max[0] -= ix;
  }
  else
  {
    const auto iy = insetFor(face.max.y() - face.min.y());
    face.min[1] += iy;
    face.max[1] -= iy;
  }
  const auto iz = insetFor(face.max.z() - face.min.z());
  face.min[2] += iz;
  face.max[2] -= iz;
  add(out, face);

  // Handle, centred on the door, on the opening side.
  const auto c = face.center();
  const auto handleZ = c.z();
  add(out, box(c.x() - 2.0, c.y() - 2.0, handleZ - 8.0, c.x() + 2.0, c.y() + 2.0, handleZ + 8.0));
  return out;
}

BrushSet bin(const vm::bbox3d& b)
{
  auto out = BrushSet{};
  const auto size = b.size();
  const auto castor = std::clamp(size.z() * 0.08, 3.0, 6.0);
  const auto bodyZ0 = b.min.z() + castor;
  const auto taper = std::min(size.x(), size.y()) * 0.12;

  // A tapered body as one hull: the bottom ring pulled in, the top ring at full size.
  auto body = BrushPoints{};
  for (const auto x : {b.min.x(), b.max.x()})
  {
    for (const auto y : {b.min.y(), b.max.y()})
    {
      const auto ix = x < b.center().x() ? x + taper : x - taper;
      const auto iy = y < b.center().y() ? y + taper : y - taper;
      body.push_back(vm::vec3d{ix, iy, bodyZ0});
      body.push_back(vm::vec3d{x, y, b.max.z() - 5.0});
    }
  }
  out.push_back(std::move(body));

  add(out, box(b.min.x(), b.min.y(), b.max.z() - 5.0, b.max.x(), b.max.y(), b.max.z()));
  addLegs(out, b, taper, castor, b.min.z(), bodyZ0);
  return out;
}

BrushSet panel(const vm::bbox3d& b, const PropFacing facing)
{
  auto out = BrushSet{};
  add(out, b);

  const auto proud = 2.0;
  const auto alongX = facing == PropFacing::NegX || facing == PropFacing::PosX;

  // The screen sits proud on the facing axis and is inset on the other two. Shrinking the
  // facing axis as well would invert the box on a thin panel, which is how this crashed.
  auto screen = b;
  switch (facing)
  {
  case PropFacing::NegY:
    screen.min[1] = b.min.y() - proud;
    screen.max[1] = b.min.y() + 1.0;
    break;
  case PropFacing::PosY:
    screen.min[1] = b.max.y() - 1.0;
    screen.max[1] = b.max.y() + proud;
    break;
  case PropFacing::NegX:
    screen.min[0] = b.min.x() - proud;
    screen.max[0] = b.min.x() + 1.0;
    break;
  case PropFacing::PosX:
    screen.min[0] = b.max.x() - 1.0;
    screen.max[0] = b.max.x() + proud;
    break;
  }

  const auto lateral = alongX ? b.size().y() : b.size().x();
  const auto inset = std::clamp(lateral * 0.18, 2.0, lateral / 2.0 - 2.0);
  const auto insetZ = std::clamp(b.size().z() * 0.2, 2.0, b.size().z() / 2.0 - 2.0);

  if (alongX)
  {
    screen.min[1] += inset;
    screen.max[1] -= inset;
  }
  else
  {
    screen.min[0] += inset;
    screen.max[0] -= inset;
  }
  screen.min[2] += insetZ * 1.5;
  screen.max[2] -= insetZ * 0.5;
  add(out, screen);
  return out;
}

BrushSet saw(const vm::bbox3d& b, const size_t sides)
{
  auto out = BrushSet{};
  const auto size = b.size();
  const auto tableZ = b.min.z() + size.z() * 0.42;

  // Table on a plinth.
  add(out, box(b.min.x(), b.min.y(), tableZ - 6.0, b.max.x(), b.max.y(), tableZ));
  add(
    out,
    box(
      b.min.x() + size.x() * 0.15,
      b.min.y() + size.y() * 0.15,
      b.min.z(),
      b.max.x() - size.x() * 0.15,
      b.max.y() - size.y() * 0.15,
      tableZ - 6.0));

  // Upright column at the back, and the wheel housing that makes it read as a band saw.
  const auto columnX0 = b.max.x() - size.x() * 0.28;
  add(out, box(columnX0, b.min.y() + size.y() * 0.3, tableZ, b.max.x(), b.max.y() - size.y() * 0.3, b.max.z()));

  const auto housing = vm::vec2d{(columnX0 + b.max.x()) / 2.0, b.center().y()};
  addPrism(
    out,
    housing,
    size.x() * 0.16,
    size.y() * 0.22,
    b.max.z() - size.z() * 0.22,
    b.max.z(),
    sides);

  // The blade: a thin plate from the housing down through the table.
  add(
    out,
    box(
      housing.x() - 1.5,
      b.center().y() - 1.5,
      tableZ - 4.0,
      housing.x() + 1.5,
      b.center().y() + 1.5,
      b.max.z() - size.z() * 0.22));
  return out;
}

BrushSet hook(const vm::bbox3d& b)
{
  auto out = BrushSet{};
  const auto c = b.center();
  const auto chainBottom = b.min.z() + b.size().z() * 0.45;

  add(out, box(c.x() - 2.0, c.y() - 2.0, chainBottom, c.x() + 2.0, c.y() + 2.0, b.max.z()));
  // Shank and the curl at the bottom, as two offset bars.
  add(out, box(c.x() - 3.0, c.y() - 3.0, b.min.z() + 10.0, c.x() + 3.0, c.y() + 3.0, chainBottom));
  add(out, box(c.x() - 3.0, c.y() - 3.0, b.min.z(), c.x() + 11.0, c.y() + 3.0, b.min.z() + 6.0));
  return out;
}

BrushSet trolley(const vm::bbox3d& b)
{
  auto out = BrushSet{};
  const auto size = b.size();
  // Two uprights, a toe plate and two wheels - leaning, so it reads as abandoned.
  add(out, box(b.min.x(), b.min.y(), b.min.z() + 6.0, b.min.x() + 5.0, b.min.y() + 5.0, b.max.z()));
  add(out, box(b.max.x() - 5.0, b.min.y(), b.min.z() + 6.0, b.max.x(), b.min.y() + 5.0, b.max.z()));
  add(out, box(b.min.x(), b.min.y(), b.min.z() + 6.0, b.max.x(), b.min.y() + size.y() * 0.6, b.min.z() + 12.0));
  for (const auto x : {b.min.x(), b.max.x() - 8.0})
  {
    add(out, box(x, b.min.y() + 1.0, b.min.z(), x + 8.0, b.min.y() + 5.0, b.min.z() + 10.0));
  }
  return out;
}

} // namespace

PropKind propKindFromName(const std::string& name)
{
  if (name == "table") return PropKind::Table;
  if (name == "bench") return PropKind::Bench;
  if (name == "block") return PropKind::Block;
  if (name == "shelf") return PropKind::Shelf;
  if (name == "drum") return PropKind::Drum;
  if (name == "tank") return PropKind::Tank;
  if (name == "cabinet") return PropKind::Cabinet;
  if (name == "bin") return PropKind::Bin;
  if (name == "panel") return PropKind::Panel;
  if (name == "saw") return PropKind::Saw;
  if (name == "hook") return PropKind::Hook;
  if (name == "trolley") return PropKind::Trolley;
  throwMcpError("kind: \"{}\" is not a prop this builds", name);
}

std::vector<std::string> propKindNames()
{
  return {
    "table",
    "bench",
    "block",
    "shelf",
    "drum",
    "tank",
    "cabinet",
    "bin",
    "panel",
    "saw",
    "hook",
    "trolley"};
}

shapes::BrushSet buildProp(
  const PropKind kind, const vm::bbox3d& bounds, const PropOptions& options)
{
  const auto size = bounds.size();
  if (size.x() < 4.0 || size.y() < 4.0 || size.z() < 4.0)
  {
    throw McpError{"bounds: a prop needs a box at least 4 units on every side"};
  }

  auto result = BrushSet{};
  switch (kind)
  {
  case PropKind::Table:
    result = table(bounds, false);
    break;
  case PropKind::Bench:
    result = table(bounds, true);
    break;
  case PropKind::Block:
    result = block(bounds);
    break;
  case PropKind::Shelf:
    result = shelf(bounds, options.levels);
    break;
  case PropKind::Drum:
    result = drum(bounds, options.sides);
    break;
  case PropKind::Tank:
    result = tank(bounds, options.sides);
    break;
  case PropKind::Cabinet:
    result = cabinet(bounds, options.facing);
    break;
  case PropKind::Bin:
    result = bin(bounds);
    break;
  case PropKind::Panel:
    result = panel(bounds, options.facing);
    break;
  case PropKind::Saw:
    result = saw(bounds, options.sides);
    break;
  case PropKind::Hook:
    result = hook(bounds);
    break;
  case PropKind::Trolley:
    result = trolley(bounds);
    break;
  }

  if (std::abs(options.angle) > 1e-6)
  {
    const auto center = bounds.center();
    const auto rotation = vm::translation_matrix(center)
                          * vm::rotation_matrix(
                            vm::vec3d{0, 0, 1}, vm::to_radians(options.angle))
                          * vm::translation_matrix(-center);
    for (auto& brush : result)
    {
      for (auto& point : brush)
      {
        point = rotation * point;
      }
    }
  }

  return result;
}

} // namespace tb::mcp::props

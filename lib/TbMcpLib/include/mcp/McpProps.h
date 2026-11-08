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

#include "vm/bbox.h"

#include <string>
#include <vector>

namespace tb::mcp::props
{

/**
 * The furniture a working building is full of, as low-resolution brushwork.
 *
 * Architecture makes a room; props make it a *place*. A blocked-out hall with pipes and a
 * dado is still a generic industrial hall - it is the work surfaces, the racks, the bins
 * and the machine that say what happens here and let the player name the room. Naming is
 * navigation: "the room with the saw" is a landmark, "another grey room" is not.
 *
 * Everything here is built to be read at Quake distances and at Quake texture resolution:
 * a handful of boxes and prisms per prop, with the silhouette doing the work. Detail below
 * about 4 units is wasted - it costs brushes and never resolves on screen.
 *
 * Each generator fills the box it is given, so a caller sizes a prop by saying where it
 * goes rather than by tuning parameters.
 */
enum class PropKind
{
  /** Work table: top slab on four legs. The default surface of any working room. */
  Table,
  /** Work bench: a table with a lower shelf, so it reads as storage as well as surface. */
  Bench,
  /** Butcher's block: a thick top on a solid plinth. Chunky, heavy, obviously for cutting. */
  Block,
  /** Open shelving rack: corner uprights with shelves between them. */
  Shelf,
  /** Barrel or drum: a prism with two rim bands. */
  Drum,
  /** Vat or process tank: a tall prism on short legs with a rim at the top. */
  Tank,
  /** Cabinet or locker: a carcass with a recessed door face and a handle. */
  Cabinet,
  /** Wheeled bin or tote: a tapered body with a rim and castors. */
  Bin,
  /** Wall control panel: a backplate with an inset screen and switch boxes. */
  Panel,
  /** Band saw: table, upright, wheel housing and blade. The signature machine of a cutting room. */
  Saw,
  /** Hanging hook on a chain, for a carcass rail. */
  Hook,
  /** Hand trolley / sack truck leaning against something. */
  Trolley,
};

/** Which face of the box a wall-mounted prop presents; ignored by free-standing kinds. */
enum class PropFacing
{
  NegX,
  PosX,
  NegY,
  PosY,
};

struct PropOptions
{
  PropFacing facing = PropFacing::NegY;
  /** Rotation about the box centre, in degrees, applied after generation. */
  double angle = 0.0;
  /** Sides for the prisms in round props. */
  size_t sides = 12;
  /** Shelf levels for Shelf, rim count for Drum. */
  size_t levels = 4;
};

/** Parses the name a command takes into a kind, throwing McpError on an unknown one. */
PropKind propKindFromName(const std::string& name);

/** Every kind's name, for error messages and documentation. */
std::vector<std::string> propKindNames();

/**
 * Builds one prop filling `bounds`.
 *
 * Returns one point set per brush; the caller hulls them the same way as any other
 * generator, so props are ordinary world brushes and can be grouped, textured and moved
 * like anything else.
 */
shapes::BrushSet buildProp(
  PropKind kind, const vm::bbox3d& bounds, const PropOptions& options = {});

} // namespace tb::mcp::props

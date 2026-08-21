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

#include <QDir>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QStandardPaths>

#include "gl/Camera.h"
#include "gl/PerspectiveCamera.h"
#include "mcp/McpArgs.h"
#include "mcp/McpCommands.h"
#include "mcp/McpContext.h"
#include "mcp/McpError.h"
#include "mcp/McpJson.h"
#include "mcp/McpSerialize.h"
#include "mdl/Map.h"
#include "mdl/Selection.h"
#include "ui/MapViewBase.h"

#include "vm/bbox.h"
#include "vm/scalar.h"
#include "vm/vec.h"

#include <cmath>
#include <string>

namespace tb::mcp
{
namespace
{

vm::vec3f toVec3f(const vm::vec3d& v)
{
  return vm::vec3f{
    static_cast<float>(v.x()), static_cast<float>(v.y()), static_cast<float>(v.z())};
}

QJsonObject cameraToJson(const gl::Camera& camera)
{
  auto json = QJsonObject{
    {"position", toJson(camera.position())},
    {"direction", toJson(camera.direction())},
    {"up", toJson(camera.up())},
    {"right", toJson(camera.right())},
    {"zoom", roundCoordinate(static_cast<double>(camera.zoom()))},
    {"projection", camera.perspectiveProjection() ? "perspective" : "orthographic"},
    {"viewport",
     QJsonObject{
       {"width", camera.viewport().width},
       {"height", camera.viewport().height},
     }},
  };

  if (const auto* perspective = dynamic_cast<const gl::PerspectiveCamera*>(&camera))
  {
    json["fov"] = roundCoordinate(static_cast<double>(perspective->fov()));
    json["pitch"] =
      roundCoordinate(static_cast<double>(vm::to_degrees(perspective->pitch())));
    json["yaw"] =
      roundCoordinate(static_cast<double>(vm::to_degrees(perspective->yaw())));
  }

  return json;
}

/**
 * Places the camera so that the given box fills the view, looking along `direction`.
 * Useful before a screenshot of one room rather than the whole map.
 */
void frameBounds(
  gl::Camera& camera,
  const vm::bbox3d& bounds,
  const vm::vec3d& direction,
  const double scale)
{
  const auto center = bounds.center();
  const auto radius = vm::length(bounds.size()) / 2.0;

  auto fovRadians = vm::to_radians(45.0);
  if (const auto* perspective = dynamic_cast<const gl::PerspectiveCamera*>(&camera))
  {
    fovRadians = vm::to_radians(static_cast<double>(perspective->fov())) / 2.0;
  }

  const auto distance =
    std::max(radius / std::max(std::sin(fovRadians), 0.05), 32.0) * scale;
  const auto normalized = vm::normalize(direction);

  camera.moveTo(toVec3f(center - normalized * distance));
  camera.setDirection(
    toVec3f(normalized),
    std::abs(normalized.z()) > 0.99 ? vm::vec3f{0, 1, 0} : vm::vec3f{0, 0, 1});
}

QJsonValue camera(McpContext& context, const McpArgs& args)
{
  auto& mapView = context.requireMapView();
  auto& mapCamera = mapView.camera();

  if (const auto frame = args.optionalObject("frame"))
  {
    const auto bounds = frame->has("bounds") ? frame->requireBounds("bounds") : [&]() {
      auto& map = context.requireMap();
      if (const auto& selectionBounds = map.selectionBounds())
      {
        return *selectionBounds;
      }
      throw McpError{"frame: pass \"bounds\", or select something to frame"};
    }();

    frameBounds(
      mapCamera,
      bounds,
      frame->vec3("direction", vm::vec3d{0.6, 0.6, -0.5}),
      frame->number("distance_scale", 1.1));
  }

  if (const auto position = args.optionalVec3("position"))
  {
    mapCamera.moveTo(toVec3f(*position));
  }

  if (const auto lookAt = args.optionalVec3("look_at"))
  {
    mapCamera.lookAt(toVec3f(*lookAt), vm::vec3f{0, 0, 1});
  }
  else if (const auto direction = args.optionalVec3("direction"))
  {
    if (vm::is_zero(*direction, vm::Cd::almost_zero()))
    {
      throw McpError{"direction: expected a non-zero direction"};
    }
    const auto normalized = vm::normalize(*direction);
    mapCamera.setDirection(
      toVec3f(normalized),
      toVec3f(args.vec3(
        "up",
        std::abs(normalized.z()) > 0.99 ? vm::vec3d{0, 1, 0} : vm::vec3d{0, 0, 1})));
  }

  if (const auto fov = args.optionalNumber("fov"))
  {
    if (auto* perspective = dynamic_cast<gl::PerspectiveCamera*>(&mapCamera))
    {
      perspective->setFov(static_cast<float>(*fov));
    }
    else
    {
      throw McpError{"fov: the current view is orthographic and has no field of view"};
    }
  }

  if (args.boolean("focus_selection", false))
  {
    mapView.focusCameraOnSelection(false);
  }

  return cameraToJson(mapCamera);
}

QJsonValue screenshot(McpContext& context, const McpArgs& args)
{
  auto& mapView = context.requireMapView();

  auto image = mapView.grabFramebuffer();
  if (image.isNull())
  {
    throw McpError{
      "the 3D view could not be captured - the window may be minimized or the OpenGL "
      "context may not be ready"};
  }

  if (const auto maxWidth = args.optionalInt("max_width"))
  {
    if (*maxWidth > 0 && image.width() > *maxWidth)
    {
      image = image.scaledToWidth(*maxWidth, Qt::SmoothTransformation);
    }
  }

  const auto path = args.optionalString("path").value_or(
    (QDir{QStandardPaths::writableLocation(QStandardPaths::TempLocation)}.filePath(
       "trenchbroom-mcp-view.png"))
      .toStdString());

  const auto qPath = toQString(path);
  QDir{}.mkpath(QFileInfo{qPath}.absolutePath());

  if (!image.save(qPath))
  {
    throwMcpError("the screenshot could not be written to \"{}\"", path);
  }

  return QJsonObject{
    {"path", toQString(QFileInfo{qPath}.absoluteFilePath().toStdString())},
    {"width", image.width()},
    {"height", image.height()},
    {"camera", cameraToJson(mapView.camera())},
  };
}

} // namespace

void registerViewCommands(McpCommandRegistry& registry)
{
  registry.add(
    {"view.camera",
     "Read or move the 3D view camera; \"frame\" positions it to show a box or the "
     "selection",
     "position?, direction? | look_at?, up?, fov?, frame?, focus_selection?"},
    camera);

  registry.add(
    {"view.screenshot",
     "Render the 3D view to a PNG and return its path - use pick.grid or query.nodes "
     "first when you only need to know what is there",
     "path?, max_width?"},
    screenshot);
}

} // namespace tb::mcp

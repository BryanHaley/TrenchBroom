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

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include "vm/bbox.h"
#include "vm/plane.h"
#include "vm/vec.h"

#include <string>
#include <vector>

namespace tb::mcp
{

QString toQString(const std::string& str);
std::string toStdString(const QString& str);

/**
 * Coordinates are rounded to 4 decimals before they are serialized. TrenchBroom works in
 * doubles, but the last few digits are noise for a client and they make responses much
 * harder to read.
 */
double roundCoordinate(double value);

QJsonArray toJson(const vm::vec2f& v);
QJsonArray toJson(const vm::vec3f& v);
QJsonArray toJson(const vm::vec3d& v);
QJsonObject toJson(const vm::bbox3d& bounds);
QJsonObject toJson(const vm::plane3d& plane);

QJsonArray toJson(const std::vector<vm::vec3d>& vertices);
QJsonArray toJson(const std::vector<std::string>& strings);

/** Renders a point as "(x y z)" for use in error messages. */
std::string toString(const vm::vec3d& v);

vm::vec3d vec3FromJson(const QJsonValue& value, const std::string& context);
vm::vec2f vec2FromJson(const QJsonValue& value, const std::string& context);
vm::vec2d vec2dFromJson(const QJsonValue& value, const std::string& context);

/**
 * Accepts `{"min": [...], "max": [...]}`, `{"origin": [...], "size": [...]}` and
 * `{"center": [...], "size": [...]}`. The min/max variant is normalized, so callers do
 * not have to worry about the order of the corners.
 */
vm::bbox3d boundsFromJson(const QJsonValue& value, const std::string& context);

} // namespace tb::mcp

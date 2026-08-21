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

#include "mcp/McpJson.h"

#include "mcp/McpError.h"

#include <fmt/format.h>

#include <cmath>

namespace tb::mcp
{
namespace
{

double numberFromJson(const QJsonValue& value, const std::string& context)
{
  if (!value.isDouble())
  {
    throwMcpError(
      "{}: expected a number, got {}", context, toStdString(value.toString()));
  }
  return value.toDouble();
}

QJsonArray componentsToJson(const double* values, const size_t count)
{
  auto result = QJsonArray{};
  for (size_t i = 0u; i < count; ++i)
  {
    result.append(roundCoordinate(values[i]));
  }
  return result;
}

} // namespace

QString toQString(const std::string& str)
{
  return QString::fromStdString(str);
}

std::string toStdString(const QString& str)
{
  return str.toStdString();
}

double roundCoordinate(const double value)
{
  if (!std::isfinite(value))
  {
    return value;
  }
  return std::round(value * 10000.0) / 10000.0;
}

QJsonArray toJson(const vm::vec2f& v)
{
  const auto values = std::array{static_cast<double>(v.x()), static_cast<double>(v.y())};
  return componentsToJson(values.data(), values.size());
}

QJsonArray toJson(const vm::vec3f& v)
{
  const auto values = std::array{
    static_cast<double>(v.x()), static_cast<double>(v.y()), static_cast<double>(v.z())};
  return componentsToJson(values.data(), values.size());
}

QJsonArray toJson(const vm::vec3d& v)
{
  const auto values = std::array{v.x(), v.y(), v.z()};
  return componentsToJson(values.data(), values.size());
}

QJsonObject toJson(const vm::bbox3d& bounds)
{
  if (bounds.is_empty())
  {
    return QJsonObject{{"empty", true}};
  }
  return QJsonObject{
    {"min", toJson(bounds.min)},
    {"max", toJson(bounds.max)},
    {"size", toJson(bounds.size())},
    {"center", toJson(bounds.center())},
  };
}

QJsonObject toJson(const vm::plane3d& plane)
{
  return QJsonObject{
    {"normal", toJson(plane.normal)},
    {"distance", roundCoordinate(plane.distance)},
  };
}

QJsonArray toJson(const std::vector<vm::vec3d>& vertices)
{
  auto result = QJsonArray{};
  for (const auto& vertex : vertices)
  {
    result.append(toJson(vertex));
  }
  return result;
}

QJsonArray toJson(const std::vector<std::string>& strings)
{
  auto result = QJsonArray{};
  for (const auto& str : strings)
  {
    result.append(toQString(str));
  }
  return result;
}

std::string toString(const vm::vec3d& v)
{
  return fmt::format(
    "({} {} {})", roundCoordinate(v.x()), roundCoordinate(v.y()), roundCoordinate(v.z()));
}

vm::vec3d vec3FromJson(const QJsonValue& value, const std::string& context)
{
  if (value.isObject())
  {
    const auto object = value.toObject();
    return vm::vec3d{
      numberFromJson(object.value("x"), context + ".x"),
      numberFromJson(object.value("y"), context + ".y"),
      numberFromJson(object.value("z"), context + ".z"),
    };
  }

  if (!value.isArray())
  {
    throwMcpError("{}: expected [x, y, z] or {{\"x\":…,\"y\":…,\"z\":…}}", context);
  }

  const auto array = value.toArray();
  if (array.size() != 3)
  {
    throwMcpError("{}: expected 3 components, got {}", context, array.size());
  }
  return vm::vec3d{
    numberFromJson(array.at(0), context + "[0]"),
    numberFromJson(array.at(1), context + "[1]"),
    numberFromJson(array.at(2), context + "[2]"),
  };
}

vm::vec2f vec2FromJson(const QJsonValue& value, const std::string& context)
{
  if (value.isObject())
  {
    const auto object = value.toObject();
    return vm::vec2f{
      static_cast<float>(numberFromJson(object.value("x"), context + ".x")),
      static_cast<float>(numberFromJson(object.value("y"), context + ".y")),
    };
  }

  if (!value.isArray())
  {
    throwMcpError("{}: expected [x, y]", context);
  }

  const auto array = value.toArray();
  if (array.size() != 2)
  {
    throwMcpError("{}: expected 2 components, got {}", context, array.size());
  }
  return vm::vec2f{
    static_cast<float>(numberFromJson(array.at(0), context + "[0]")),
    static_cast<float>(numberFromJson(array.at(1), context + "[1]")),
  };
}

vm::vec2d vec2dFromJson(const QJsonValue& value, const std::string& context)
{
  if (value.isObject())
  {
    const auto object = value.toObject();
    return vm::vec2d{
      numberFromJson(object.value("x"), context + ".x"),
      numberFromJson(object.value("y"), context + ".y")};
  }

  if (!value.isArray())
  {
    throwMcpError("{}: expected [x, y]", context);
  }

  const auto array = value.toArray();
  if (array.size() != 2)
  {
    throwMcpError("{}: expected 2 components, got {}", context, array.size());
  }
  return vm::vec2d{
    numberFromJson(array.at(0), context + "[0]"),
    numberFromJson(array.at(1), context + "[1]")};
}

vm::bbox3d boundsFromJson(const QJsonValue& value, const std::string& context)
{
  if (!value.isObject())
  {
    throwMcpError(
      "{}: expected an object with min/max, origin/size or center/size", context);
  }

  const auto object = value.toObject();

  if (object.contains("min") && object.contains("max"))
  {
    const auto a = vec3FromJson(object.value("min"), context + ".min");
    const auto b = vec3FromJson(object.value("max"), context + ".max");
    return vm::bbox3d{vm::min(a, b), vm::max(a, b)};
  }

  if (object.contains("size"))
  {
    const auto size = vec3FromJson(object.value("size"), context + ".size");
    if (object.contains("origin"))
    {
      const auto origin = vec3FromJson(object.value("origin"), context + ".origin");
      return vm::bbox3d{vm::min(origin, origin + size), vm::max(origin, origin + size)};
    }
    if (object.contains("center"))
    {
      const auto center = vec3FromJson(object.value("center"), context + ".center");
      const auto half = vm::abs(size) / 2.0;
      return vm::bbox3d{center - half, center + half};
    }
    throwMcpError("{}: \"size\" requires \"origin\" or \"center\"", context);
  }

  throwMcpError(
    "{}: expected an object with min/max, origin/size or center/size", context);
}

} // namespace tb::mcp

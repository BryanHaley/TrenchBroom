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

#include "mcp/McpPrefabLibrary.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QProcessEnvironment>

#include "mcp/McpError.h"
#include "mcp/McpJson.h"
#include "ui/QPathUtils.h"
#include "ui/SystemPaths.h"

#include "kd/string_compare.h"
#include "kd/string_utils.h"

#include <algorithm>

namespace tb::mcp
{
namespace
{

std::vector<std::string> stringArray(const QJsonObject& object, const QString& key)
{
  auto result = std::vector<std::string>{};
  for (const auto& value : object.value(key).toArray())
  {
    result.push_back(toStdString(value.toString()));
  }
  return result;
}

vm::vec3d vec3(const QJsonArray& array, const vm::vec3d& defaultValue)
{
  if (array.size() != 3)
  {
    return defaultValue;
  }
  return vm::vec3d{
    array.at(0).toDouble(), array.at(1).toDouble(), array.at(2).toDouble()};
}

vm::bbox3d boundsOf(const QJsonObject& object, const vm::vec3d& size)
{
  const auto min = vec3(object.value("min").toArray(), vm::vec3d{0, 0, 0});
  const auto max = vec3(object.value("max").toArray(), min + size);
  return vm::bbox3d{vm::min(min, max), vm::max(min, max)};
}

} // namespace

std::string Prefab::readGeometry() const
{
  auto file = QFile{ui::pathAsQString(geometryPath)};
  if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
  {
    throwMcpError(
      "prefab \"{}\": its geometry file {} could not be read - re-run "
      "extract_prefabs.py for this collection",
      id,
      geometryPath.string());
  }
  return toStdString(QString::fromUtf8(file.readAll()));
}

void McpPrefabLibrary::ensureLoaded()
{
  if (!m_loaded)
  {
    reload();
  }
}

void McpPrefabLibrary::reload()
{
  loadFrom(searchPaths());
}

void McpPrefabLibrary::loadFrom(const std::vector<std::filesystem::path>& paths)
{
  m_collections.clear();
  m_prefabs.clear();
  m_problems.clear();
  m_loaded = true;

  for (const auto& searchPath : paths)
  {
    auto dir = QDir{ui::pathAsQString(searchPath)};
    if (!dir.exists())
    {
      continue;
    }

    for (const auto& entry : dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name))
    {
      const auto collectionPath = searchPath / toStdString(entry);
      const auto indexPath = collectionPath / "index.json";

      auto file = QFile{ui::pathAsQString(indexPath)};
      if (!file.exists())
      {
        continue;
      }
      if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
      {
        m_problems.push_back(indexPath.string() + ": could not be opened");
        continue;
      }

      auto parseError = QJsonParseError{};
      const auto document = QJsonDocument::fromJson(file.readAll(), &parseError);
      if (parseError.error != QJsonParseError::NoError || !document.isObject())
      {
        m_problems.push_back(
          indexPath.string() + ": " + toStdString(parseError.errorString()));
        continue;
      }

      const auto index = document.object();
      auto collection = PrefabCollection{
        toStdString(index.value("collection").toString()),
        collectionPath,
        toStdString(index.value("source").toString()),
        toStdString(index.value("credit").toString()),
        toStdString(index.value("license").toString()),
        toStdString(index.value("map_format").toString()),
        0,
      };
      if (collection.name.empty())
      {
        collection.name = toStdString(entry);
      }

      for (const auto& value : index.value("prefabs").toArray())
      {
        const auto object = value.toObject();
        auto prefab = Prefab{};
        prefab.id = toStdString(object.value("id").toString());
        if (prefab.id.empty())
        {
          continue;
        }
        prefab.name = toStdString(object.value("name").toString());
        prefab.collection = collection.name;
        prefab.category = toStdString(object.value("category").toString());
        prefab.description = toStdString(object.value("description").toString());
        prefab.tags = stringArray(object, "tags");
        prefab.size = vec3(object.value("size").toArray(), vm::vec3d{0, 0, 0});
        prefab.bounds = boundsOf(object.value("bounds").toObject(), prefab.size);
        prefab.brushCount = object.value("brush_count").toInt();
        prefab.entityCount = object.value("entity_count").toInt();
        prefab.entities = object.value("entities").toObject();
        prefab.materials = stringArray(object, "materials");
        prefab.textures = stringArray(object, "textures");
        prefab.geometryPath =
          collectionPath / toStdString(object.value("geometry").toString());

        ++collection.prefabCount;
        m_prefabs.push_back(std::move(prefab));
      }

      m_collections.push_back(std::move(collection));
    }
  }
}

const std::vector<PrefabCollection>& McpPrefabLibrary::collections() const
{
  return m_collections;
}

const std::vector<Prefab>& McpPrefabLibrary::prefabs() const
{
  return m_prefabs;
}

const std::vector<std::string>& McpPrefabLibrary::problems() const
{
  return m_problems;
}

const Prefab* McpPrefabLibrary::find(const std::string& id) const
{
  const auto it = std::find_if(
    m_prefabs.begin(), m_prefabs.end(), [&](const auto& p) { return p.id == id; });
  return it != m_prefabs.end() ? &*it : nullptr;
}

const Prefab& McpPrefabLibrary::require(const std::string& id) const
{
  if (const auto* prefab = find(id))
  {
    return *prefab;
  }

  if (m_prefabs.empty())
  {
    throw McpError{
      "no prefab collections are installed - run "
      "tools/trenchbroom-mcp/extract_prefabs.py "
      "to build one, then call prefab.list with reload set"};
  }

  auto suggestions = std::vector<std::string>{};
  for (const auto& prefab : m_prefabs)
  {
    if (kdl::ci::str_contains(prefab.id, id) || kdl::ci::str_contains(prefab.name, id))
    {
      suggestions.push_back(prefab.id);
      if (suggestions.size() >= 6u)
      {
        break;
      }
    }
  }

  if (!suggestions.empty())
  {
    throwMcpError(
      "no prefab with id \"{}\" - did you mean one of [{}]?",
      id,
      kdl::str_join(suggestions, ", "));
  }
  throwMcpError("no prefab with id \"{}\" - use prefab.list to find one", id);
}

std::vector<std::filesystem::path> McpPrefabLibrary::searchPaths()
{
  auto result = std::vector<std::filesystem::path>{};

  const auto environment = QProcessEnvironment::systemEnvironment();
  if (environment.contains("TB_MCP_PREFABS"))
  {
    const auto separator =
#if defined(Q_OS_WIN)
      QLatin1Char{';'};
#else
      QLatin1Char{':'};
#endif
    for (const auto& part :
         environment.value("TB_MCP_PREFABS").split(separator, Qt::SkipEmptyParts))
    {
      result.push_back(ui::pathFromQString(part));
    }
  }

  result.push_back(ui::SystemPaths::userDataDirectory() / "prefabs");
  result.push_back(ui::pathFromQString(QDir::homePath()) / ".trenchbroom" / "prefabs");

  return result;
}

} // namespace tb::mcp

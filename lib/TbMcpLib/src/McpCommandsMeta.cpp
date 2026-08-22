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

#include <QJsonArray>
#include <QJsonObject>

#include "mcp/McpArgs.h"
#include "mcp/McpCommands.h"
#include "mcp/McpContext.h"
#include "mcp/McpError.h"
#include "mcp/McpJson.h"
#include "mcp/McpServer.h"
#include "mdl/Map.h"
#include "mdl/Transaction.h"

#include "kd/string_compare.h"

#include <memory>
#include <optional>

namespace tb::mcp
{
namespace
{

QJsonValue describe(McpContext& context, const McpArgs& args)
{
  const auto filter = args.string("filter", "");

  auto commands = QJsonArray{};
  for (const auto& info : context.commandRegistry().commands())
  {
    if (
      filter.empty() || kdl::ci::str_contains(info.name, filter)
      || kdl::ci::str_contains(info.summary, filter))
    {
      commands.append(QJsonObject{
        {"name", toQString(info.name)},
        {"summary", toQString(info.summary)},
        {"parameters", toQString(info.parameters)},
      });
    }
  }

  return QJsonObject{
    {"protocol", McpServer::ProtocolVersion},
    {"command_count", commands.size()},
    {"commands", commands},
  };
}

QJsonValue batch(McpContext& context, const McpArgs& args)
{
  const auto steps = args.objectArray("commands");
  if (steps.empty())
  {
    throw McpError{"commands: expected at least one {command, params} step"};
  }

  const auto stopOnError = args.boolean("stop_on_error", true);
  const auto useTransaction = args.boolean("transaction", true);
  const auto resultMode = args.enumValue("results", {"all", "last", "none"}, "all");
  const auto name = args.string("name", "Batch");

  // A transaction makes the whole batch a single undo step, and lets a failure leave the
  // map exactly as it was rather than half built.
  auto transaction = std::optional<mdl::Transaction>{};
  if (useTransaction)
  {
    transaction.emplace(context.requireMap(), name);
  }

  auto results = QJsonArray{};
  auto errors = QJsonArray{};
  auto lastResult = QJsonValue{};
  auto succeeded = 0;
  auto aborted = false;

  for (int i = 0; i < static_cast<int>(steps.size()); ++i)
  {
    const auto& step = steps[static_cast<size_t>(i)];
    const auto commandName = step.requireString("command");
    const auto params =
      step.optionalObject("params").value_or(McpArgs{QJsonObject{}, "params"});

    try
    {
      lastResult = context.commandRegistry().execute(context, commandName, params);
      ++succeeded;
      if (resultMode == "all")
      {
        results.append(QJsonObject{
          {"index", i},
          {"command", toQString(commandName)},
          {"ok", true},
          {"result", lastResult},
        });
      }
    }
    catch (const std::exception& e)
    {
      const auto failure = QJsonObject{
        {"index", i},
        {"command", toQString(commandName)},
        {"ok", false},
        {"error", QString::fromUtf8(e.what())},
      };
      errors.append(failure);
      if (resultMode == "all")
      {
        results.append(failure);
      }

      if (stopOnError)
      {
        aborted = true;
        break;
      }
    }
  }

  // Aborting rolls the whole batch back, so a failed build leaves no half-finished
  // geometry behind. Continuing past errors keeps whatever did succeed.
  if (transaction)
  {
    if (aborted)
    {
      transaction->cancel();
    }
    else if (!transaction->commit())
    {
      throw McpError{"the batch could not be committed; the map is unchanged"};
    }
  }

  auto response = QJsonObject{
    {"ok", errors.isEmpty()},
    {"executed", succeeded},
    {"total", static_cast<int>(steps.size())},
    {"error_count", errors.size()},
  };

  if (!errors.isEmpty())
  {
    response["errors"] = errors;
    response["rolled_back"] = aborted && useTransaction;
  }

  if (resultMode == "all")
  {
    response["results"] = results;
  }
  else if (resultMode == "last" && !aborted)
  {
    response["result"] = lastResult;
  }

  return response;
}

} // namespace

void registerMetaCommands(McpCommandRegistry& registry)
{
  registry.add(
    {"mcp.describe",
     "List every command the running TrenchBroom exposes, with a parameter hint",
     "filter?, id?"},
    describe);

  registry.add(
    {"mcp.batch",
     "Run a sequence of commands as one undoable step; on failure the whole batch is "
     "rolled back",
     "commands, transaction?, name?, stop_on_error?, results?"},
    batch);
}

} // namespace tb::mcp

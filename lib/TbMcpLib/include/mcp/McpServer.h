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

#include <QHash>
#include <QObject>

#include "mcp/McpCommands.h"
#include "mcp/McpContext.h"

#include <memory>

class QTcpServer;
class QTcpSocket;

namespace tb::ui
{
class AppController;
}

namespace tb::mcp
{

/**
 * A line oriented JSON command server that lets an external process drive this
 * TrenchBroom instance. It listens on the loopback interface only.
 *
 * Requests are `{"id": …, "command": "…", "params": {…}}` terminated by a newline, and
 * every request is answered by exactly one `{"id": …, "ok": …}` line. Requests are
 * handled on the GUI thread, in arrival order, so a client can pipeline them without
 * having to wait for each response.
 */
class McpServer : public QObject
{
  Q_OBJECT
public:
  /** Protocol version, bumped when the request or response envelope changes. */
  static constexpr int ProtocolVersion = 1;

  /** Used when neither --mcp-port nor TB_MCP_PORT says otherwise. */
  static constexpr quint16 DefaultPort = 24380;

  /**
   * The file the running server writes its port to, so a client can find an instance
   * that was started on an automatically chosen port.
   */
  static QString portFilePath();

private:
  McpCommandRegistry m_registry;
  McpContext m_context;
  QTcpServer* m_tcpServer = nullptr;
  QHash<QTcpSocket*, QByteArray> m_buffers;

public:
  explicit McpServer(ui::AppController& appController, QObject* parent = nullptr);
  ~McpServer() override;

  /**
   * Starts listening on the loopback interface. Returns false and logs the reason if the
   * port is unavailable.
   */
  bool listen(quint16 port);
  quint16 port() const;

private:
  void acceptConnection();
  void readFrom(QTcpSocket& socket);
  void handleRequest(QTcpSocket& socket, const QByteArray& line);
  void send(QTcpSocket& socket, const QJsonObject& message);
  QJsonObject helloMessage() const;
  void writePortFile() const;
  void removePortFile() const;
};

} // namespace tb::mcp

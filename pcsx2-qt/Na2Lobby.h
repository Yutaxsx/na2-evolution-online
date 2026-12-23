// SPDX-FileCopyrightText: 2026 NA2 Evolution Online contributors
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include <QtCore/QObject>
#include <QtCore/QString>
#include <QtCore/QStringList>

#include <functional>
#include <memory>
#include <optional>
#include <string>

class HTTPDownloader;
class QTimer;

// Client for the meeting point of "Buscar partida" (tools/na2/lobby/worker.js). The server only brings two
// players together; the match is a direct UDP connection between them. HTTPS only (plain HTTP for a test
// server on this PC), certificates are checked. Everything the server sends is treated as untrusted: each
// field is checked against a fixed format before it is used.
//
// There is no built-in server address: without [Launcher] LobbyUrl nothing is ever contacted.
class Na2Lobby final : public QObject
{
	Q_OBJECT

public:
	/// Players waiting right now.
	struct Counts
	{
		int waiting = 0; // with the same program, BIOS and disc image (and room code)
		int others = 0; // with other ones (public searches only)
		int playing = 0; // matches running
	};

	struct Quick
	{
		bool host = false;
		QString id; // the room; a joiner keeps it to avoid a host it could not reach
		QString token; // host only
		std::string address; // join: "ip:port" of the host
		std::string lan; // join: the host's address inside the home network (same public address), or empty
		int delay = 0;
		int rollback = 0;
	};

	struct Heartbeat
	{
		bool playing = false;
		std::string guest; // "ip:port" the joiner comes from, empty while nobody joined
		std::string guest_lan; // its address inside the home network (same public address), or empty
		Counts counts;
	};

	/// Result of a request: the value, or the server's reason code ("rate", "ip", "gone", "busy", "config",
	/// "bad", "server") or "net" when the server could not be reached.
	template <typename T>
	struct Result
	{
		std::optional<T> value;
		QString code;
	};

	explicit Na2Lobby(QObject* parent = nullptr);
	~Na2Lobby() override;

	/// Server address from [Launcher] LobbyUrl, empty if none is set (or it is not HTTPS).
	static std::string GetUrl();

	/// Takes the oldest waiting room of `ver` or opens one. `ip` may be empty (no STUN answer): the server
	/// then uses the address the request comes from.
	void quick(const std::string& ver, const std::string& ip, int port, const std::string& lan, int delay, int rollback,
		bool hidden, const QStringList& avoid, std::function<void(Result<Quick>)> done);
	void heartbeat(const QString& id, const QString& token, const std::string& ip, int port, const std::string& lan,
		std::function<void(Result<Heartbeat>)> done);
	void stats(const std::string& ver, std::function<void(Result<Counts>)> done);
	/// The joiner never connected: wait for the next player.
	void reopen(const QString& id, const QString& token);
	void close(const QString& id, const QString& token);

	/// Finishes outstanding requests (at most a few seconds), e.g. to close a room when the program exits.
	void flush();

private:
	using Reply = std::function<void(int status, const QByteArray& body)>;
	void send(const std::string& form, bool get, Reply reply);

	std::unique_ptr<HTTPDownloader> m_http;
	QTimer* m_poll = nullptr;
};

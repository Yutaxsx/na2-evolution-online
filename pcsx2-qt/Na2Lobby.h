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
#include <vector>

class HTTPDownloader;
class ProgressCallback;
class QTimer;

// Client for the meeting point of the match search and the room list (tools/na2/lobby/worker.js). The server
// only brings two players together; the match is a direct UDP connection between them. HTTPS only (plain HTTP for a test
// server on this PC), certificates are checked. Everything the server sends is treated as untrusted: each
// field is checked against a fixed format before it is used.
//
// A waiting host does not ask over and over: its heartbeat is held by the server until a joiner comes or the
// hold time is over (long polling). That is what keeps the number of requests, which a free server limits
// per day, low.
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

	/// The answer to opening or taking a room.
	struct Quick
	{
		bool host = false;
		QString id; // the room; a joiner keeps it to avoid a host it could not reach
		QString token; // host only
		std::string address; // join: "ip:port" of the host
		std::string lan; // join: the host's address inside the home network (same public address), or empty
		int delay = 0;
		int rollback = 0;
		Counts counts; // host only (zeros from a server that does not tell)
	};

	/// An open room as the list shows it. No address: that comes only with taking the room.
	struct Room
	{
		QString id;
		QString name; // checked (ValidName) or empty
		bool locked = false; // needs the password
		int delay = 0;
		int rollback = 0;
		int age = 0; // seconds it has been waiting
	};

	struct List
	{
		std::vector<Room> rooms;
		Counts counts;
	};

	struct Heartbeat
	{
		bool playing = false;
		std::string guest; // "ip:port" the joiner comes from, empty while nobody joined
		std::string guest_lan; // its address inside the home network (same public address), or empty
		Counts counts;
		bool has_rooms = false; // a waiting host is told the other open rooms (not by older servers)
		std::vector<Room> rooms;
	};

	/// Result of a request: the value, or the server's reason code ("rate", "ip", "gone", "pass", "name",
	/// "busy", "config", "bad", "server") or "net" when the server could not be reached.
	template <typename T>
	struct Result
	{
		std::optional<T> value;
		QString code;
	};

	/// Longest time the server holds a heartbeat (seconds).
	static constexpr int MAX_HOLD = 25;

	explicit Na2Lobby(QObject* parent = nullptr);
	~Na2Lobby() override;

	/// Server address from [Launcher] LobbyUrl, empty if none is set (or it is not HTTPS).
	static std::string GetUrl();

	/// A room name as it is sent and shown: white space tidied up.
	static QString TidyName(const QString& name);
	/// Up to 20 letters and digits of any language, inside the name also a space and _ . - ! ?
	static bool ValidName(const QString& tidy_name);
	/// What the server gets in place of a room's password (capital letters do not matter); empty for none.
	static std::string PassHash(const std::string& ver, const QString& password);

	/// Takes the oldest open room of `ver` that has no password, or opens one (shown in the list as `name`).
	/// `ip` may be empty (no STUN answer): the server then uses the address the request comes from.
	void quick(const std::string& ver, const std::string& ip, int port, const std::string& lan, int delay, int rollback,
		const QString& name, const QStringList& avoid, std::function<void(Result<Quick>)> done);
	/// Always opens a room. `pass`: PassHash() or empty.
	void create(const std::string& ver, const std::string& ip, int port, const std::string& lan, int delay, int rollback,
		const QString& name, const std::string& pass, std::function<void(Result<Quick>)> done);
	/// Takes the room `id` from the list.
	void join(const QString& id, const std::string& ver, const std::string& ip, int port, const std::string& lan, const std::string& pass,
		std::function<void(Result<Quick>)> done);
	/// The open rooms of `ver`, oldest first.
	void list(const std::string& ver, std::function<void(Result<List>)> done);
	/// `hold` > 0: the answer comes when a joiner took the room, the room is gone, or after that many
	/// seconds. A server that does not know about holding answers at once.
	void heartbeat(const QString& id, const QString& token, const std::string& ip, int port, const std::string& lan, int hold,
		std::function<void(Result<Heartbeat>)> done);
	/// Drops the heartbeats that are being held; their answer is "net".
	void cancelHeld();
	void stats(const std::string& ver, std::function<void(Result<Counts>)> done);
	/// The joiner never connected: wait for the next player.
	void reopen(const QString& id, const QString& token);
	void close(const QString& id, const QString& token);

	/// Finishes outstanding requests (at most a few seconds), e.g. to close a room when the program exits.
	void flush();

	/// For the automatic build ([Launcher] LobbySelfTest = hold seconds): runs every kind of request against a
	/// test server (LobbyUrl, started with ALLOW_PRIVATE=1), among them a heartbeat that is held its full time,
	/// one that ends when a player joins and one that is cancelled. Result in <logs>/lobbytest.txt.
	static void StartSelfTest(QObject* parent, int hold);

private:
	using Reply = std::function<void(int status, const QByteArray& body)>;
	void send(const std::string& form, bool get, Reply reply, bool held = false);

	std::unique_ptr<HTTPDownloader> m_http;
	std::unique_ptr<HTTPDownloader> m_http_held; // its own connections and a time limit above the hold time
	std::vector<std::weak_ptr<ProgressCallback>> m_held;
	QTimer* m_poll = nullptr;
};

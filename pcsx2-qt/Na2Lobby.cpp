// SPDX-FileCopyrightText: 2026 NA2 Evolution Online contributors
// SPDX-License-Identifier: GPL-3.0+

#include "Na2Lobby.h"

#include "pcsx2/Host.h"

#include "common/HTTPDownloader.h"

#include "BuildVersion.h"

#include "fmt/format.h"

#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QRegularExpression>
#include <QtCore/QTimer>

#include <algorithm>

static constexpr int PROTOCOL = 1;

static bool Matches(const QString& s, const char* pattern)
{
	return QRegularExpression(QString::fromLatin1(pattern)).match(s).hasMatch();
}

static std::optional<int> IntIn(const QJsonValue& v, int min, int max)
{
	if (!v.isDouble())
		return std::nullopt;
	const double d = v.toDouble();
	if (d != static_cast<double>(static_cast<int>(d)) || d < min || d > max)
		return std::nullopt;
	return static_cast<int>(d);
}

/// "a.b.c.d" (four numbers 0-255, no leading zeros), else empty.
static std::string IPv4(const QJsonValue& v)
{
	static const QRegularExpression re(QStringLiteral("^(0|[1-9][0-9]{0,2})[.](0|[1-9][0-9]{0,2})[.](0|[1-9][0-9]{0,2})[.](0|[1-9][0-9]{0,2})$"));
	const QString s = v.toString();
	const QRegularExpressionMatch m = re.match(s);
	if (!m.hasMatch())
		return {};
	for (int i = 1; i <= 4; i++)
	{
		if (m.captured(i).toInt() > 255)
			return {};
	}
	return s.toStdString();
}

/// "a.b.c.d:port", else empty.
static std::string Address(const QJsonValue& v)
{
	const QString s = v.toString();
	const qsizetype colon = s.lastIndexOf(QLatin1Char(':'));
	if (colon < 0)
		return {};
	const std::string ip = IPv4(QJsonValue(s.left(colon)));
	bool ok = false;
	const int port = s.mid(colon + 1).toInt(&ok);
	if (ip.empty() || !ok || port < 1024 || port > 65535)
		return {};
	return fmt::format("{}:{}", ip, port);
}

static Na2Lobby::Counts ReadCounts(const QJsonObject& obj)
{
	Na2Lobby::Counts c;
	c.waiting = IntIn(obj.value(QStringLiteral("waiting")), 0, 100000).value_or(0);
	c.others = IntIn(obj.value(QStringLiteral("others")), 0, 100000).value_or(0);
	c.playing = IntIn(obj.value(QStringLiteral("playing")), 0, 100000).value_or(0);
	return c;
}

Na2Lobby::Na2Lobby(QObject* parent)
	: QObject(parent)
{
	// No OS details in the user agent, only the program and its version.
	m_http = HTTPDownloader::Create(fmt::format("NA2EvolutionOnline/{}", std::string_view(BuildVersion::GitHash).substr(0, 8)));
	if (m_http)
		m_http->SetTimeout(8.0f);
	m_poll = new QTimer(this);
	m_poll->setInterval(30);
	connect(m_poll, &QTimer::timeout, this, [this]() {
		m_http->PollRequests();
		if (!m_http->HasAnyRequests())
			m_poll->stop();
	});
}

Na2Lobby::~Na2Lobby() = default;

std::string Na2Lobby::GetUrl()
{
	std::string url = Host::GetBaseStringSettingValue("Launcher", "LobbyUrl", "");
	// The server hands out IP addresses: never over plain HTTP, except to a test server on this PC.
	if (!url.starts_with("https://") && !url.starts_with("http://127.0.0.1:") && !url.starts_with("http://localhost:"))
		url.clear();
	return url;
}

void Na2Lobby::send(const std::string& form, bool get, Reply reply)
{
	const std::string url = GetUrl();
	if (!m_http || url.empty())
	{
		QTimer::singleShot(0, this, [reply]() { reply(-1, {}); });
		return;
	}
	// Handed on after PollRequests() has returned: a reply may open a message box, whose event loop runs the
	// poll timer again, and a nested PollRequests() corrupts the downloader's request list.
	auto callback = [this, reply](s32 status, const std::string&, HTTPDownloader::Request::Data data) {
		QByteArray body;
		if (status >= 0)
			body = QByteArray(reinterpret_cast<const char*>(data.data()), static_cast<qsizetype>(std::min<size_t>(data.size(), 64 * 1024)));
		QTimer::singleShot(0, this, [reply, status, body = std::move(body)]() { reply(status, body); });
	};
	if (get)
		m_http->CreateRequest(url + "?" + form, std::move(callback));
	else
		m_http->CreatePostRequest(url, form, std::move(callback));
	if (!m_poll->isActive())
		m_poll->start();
}

/// The JSON object of a reply that says ok; else the reason code.
static std::optional<QJsonObject> Parse(int status, const QByteArray& body, QString* code)
{
	const QJsonDocument doc = (status >= 0) ? QJsonDocument::fromJson(body) : QJsonDocument();
	if (!doc.isObject() || doc.object().value(QStringLiteral("protocol")).toInt() != PROTOCOL)
	{
		*code = QStringLiteral("net");
		return std::nullopt;
	}
	const QJsonObject obj = doc.object();
	if (!obj.value(QStringLiteral("ok")).toBool())
	{
		const QString reason = obj.value(QStringLiteral("code")).toString();
		*code = Matches(reason, "^[a-z]{1,12}$") ? reason : QStringLiteral("server");
		return std::nullopt;
	}
	return obj;
}

static std::string AddressFields(const std::string& ip, int port, const std::string& lan)
{
	std::string form;
	if (!ip.empty())
		form += "&ip=" + ip;
	if (port >= 1024 && port <= 65535)
		form += fmt::format("&port={}", port);
	if (!lan.empty())
		form += "&lan=" + lan;
	return form;
}

void Na2Lobby::quick(const std::string& ver, const std::string& ip, int port, const std::string& lan, int delay, int rollback,
	bool hidden, const QStringList& avoid, std::function<void(Result<Quick>)> done)
{
	std::string form = fmt::format("action=quick&ver={}&delay={}&rollback={}&hidden={}{}", ver, delay, rollback, hidden ? 1 : 0,
		AddressFields(ip, port, lan));
	if (!avoid.isEmpty())
		form += "&avoid=" + avoid.mid(std::max<qsizetype>(avoid.size() - 8, 0)).join(QLatin1Char(',')).toStdString();
	send(form, false, [done](int status, const QByteArray& body) {
		Result<Quick> result;
		const std::optional<QJsonObject> obj = Parse(status, body, &result.code);
		if (obj)
		{
			Quick q;
			const QString role = obj->value(QStringLiteral("role")).toString();
			q.host = (role == QStringLiteral("host"));
			q.id = obj->value(QStringLiteral("id")).toString();
			bool valid = Matches(q.id, "^[0-9a-f]{16}$") && (q.host || role == QStringLiteral("join"));
			if (q.host)
			{
				q.token = obj->value(QStringLiteral("token")).toString();
				valid = valid && Matches(q.token, "^[0-9a-f]{64}$");
			}
			else
			{
				// The only values from the server that leave this program: IPv4 addresses and ports.
				const std::string host_ip = IPv4(obj->value(QStringLiteral("address")));
				const std::optional<int> host_port = IntIn(obj->value(QStringLiteral("port")), 1024, 65535);
				const std::optional<int> room_delay = IntIn(obj->value(QStringLiteral("delay")), 0, 8);
				const std::optional<int> room_rollback = IntIn(obj->value(QStringLiteral("rollback")), 1, 8);
				valid = valid && !host_ip.empty() && host_port && room_delay && room_rollback;
				if (valid)
				{
					q.address = fmt::format("{}:{}", host_ip, *host_port);
					q.lan = Address(obj->value(QStringLiteral("lan")));
					q.delay = *room_delay;
					q.rollback = *room_rollback;
				}
			}
			if (valid)
				result.value = std::move(q);
			else
				result.code = QStringLiteral("net");
		}
		done(std::move(result));
	});
}

void Na2Lobby::heartbeat(const QString& id, const QString& token, const std::string& ip, int port, const std::string& lan,
	std::function<void(Result<Heartbeat>)> done)
{
	send(fmt::format("action=heartbeat&id={}&token={}{}", id.toStdString(), token.toStdString(), AddressFields(ip, port, lan)), false,
		[done](int status, const QByteArray& body) {
			Result<Heartbeat> result;
			const std::optional<QJsonObject> obj = Parse(status, body, &result.code);
			if (obj)
			{
				Heartbeat hb;
				hb.playing = obj->value(QStringLiteral("status")).toString() == QStringLiteral("playing");
				hb.counts = ReadCounts(*obj);
				// The joiner's address goes only to the game (hole punching); it is not shown or stored.
				const std::string guest_ip = IPv4(obj->value(QStringLiteral("guest_address")));
				const std::optional<int> guest_port = IntIn(obj->value(QStringLiteral("guest_port")), 1024, 65535);
				if (!guest_ip.empty() && guest_port)
				{
					hb.guest = fmt::format("{}:{}", guest_ip, *guest_port);
					hb.guest_lan = Address(obj->value(QStringLiteral("guest_lan")));
				}
				result.value = std::move(hb);
			}
			done(std::move(result));
		});
}

void Na2Lobby::stats(const std::string& ver, std::function<void(Result<Counts>)> done)
{
	send("action=stats&ver=" + ver, true, [done](int status, const QByteArray& body) {
		Result<Counts> result;
		const std::optional<QJsonObject> obj = Parse(status, body, &result.code);
		if (obj)
			result.value = ReadCounts(*obj);
		done(std::move(result));
	});
}

void Na2Lobby::reopen(const QString& id, const QString& token)
{
	send(fmt::format("action=reopen&id={}&token={}", id.toStdString(), token.toStdString()), false, [](int, const QByteArray&) {});
}

void Na2Lobby::close(const QString& id, const QString& token)
{
	send(fmt::format("action=close&id={}&token={}", id.toStdString(), token.toStdString()), false, [](int, const QByteArray&) {});
}

void Na2Lobby::flush()
{
	if (m_http)
		m_http->WaitForAllRequests();
}

#include "moc_Na2Lobby.cpp"

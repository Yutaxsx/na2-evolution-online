// SPDX-FileCopyrightText: 2026 NA2 Evolution Online contributors
// SPDX-License-Identifier: GPL-3.0+

#include "Na2Lobby.h"

#include "pcsx2/Config.h"
#include "pcsx2/Host.h"

#include "common/Console.h"
#include "common/FileSystem.h"
#include "common/HTTPDownloader.h"
#include "common/Path.h"
#include "common/ProgressCallback.h"

#include "BuildVersion.h"

#include "fmt/format.h"

#include <QtCore/QElapsedTimer>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QRandomGenerator>
#include <QtCore/QRegularExpression>
#include <QtCore/QTimer>

#include <algorithm>

static constexpr int PROTOCOL = 1;
static constexpr float TIMEOUT = 8.0f;
// A held heartbeat is given up this long after the server should have answered.
static constexpr float HELD_TIMEOUT = static_cast<float>(Na2Lobby::MAX_HOLD) + 12.0f;

namespace
{
	/// The only use of the downloader's progress interface here: a request can be dropped through it.
	class CancelFlag final : public BaseProgressCallback
	{
	public:
		void Cancel() { m_cancelled = true; }

		void SetTitle(const char*) override {}
		void DisplayError(const char*) override {}
		void DisplayWarning(const char*) override {}
		void DisplayInformation(const char*) override {}
		void DisplayDebugMessage(const char*) override {}
		void ModalError(const char*) override {}
		bool ModalConfirmation(const char*) override { return false; }
		void ModalInformation(const char*) override {}
	};
} // namespace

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
	const std::string agent = fmt::format("NA2EvolutionOnline/{}", std::string_view(BuildVersion::GitHash).substr(0, 8));
	m_http = HTTPDownloader::Create(agent);
	if (m_http)
		m_http->SetTimeout(TIMEOUT);
	m_http_held = HTTPDownloader::Create(agent);
	if (m_http_held)
		m_http_held->SetTimeout(HELD_TIMEOUT);
	m_poll = new QTimer(this);
	m_poll->setInterval(30);
	connect(m_poll, &QTimer::timeout, this, [this]() {
		bool any = false;
		for (HTTPDownloader* http : {m_http.get(), m_http_held.get()})
		{
			if (!http)
				continue;
			http->PollRequests();
			any = any || http->HasAnyRequests();
		}
		if (!any)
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

void Na2Lobby::send(const std::string& form, bool get, Reply reply, bool held)
{
	const std::string url = GetUrl();
	HTTPDownloader* const http = held ? m_http_held.get() : m_http.get();
	if (!http || url.empty())
	{
		QTimer::singleShot(0, this, [reply]() { reply(-1, {}); });
		return;
	}
	// A held request can be dropped (search cancelled, program closing); the others take a moment anyway.
	std::shared_ptr<CancelFlag> cancel;
	if (held)
	{
		cancel = std::make_shared<CancelFlag>();
		std::erase_if(m_held, [](const std::weak_ptr<ProgressCallback>& flag) { return flag.expired(); });
		m_held.push_back(cancel);
	}
	// Handed on after PollRequests() has returned: a reply may open a message box, whose event loop runs the
	// poll timer again, and a nested PollRequests() corrupts the downloader's request list.
	auto callback = [this, reply, cancel](s32 status, const std::string&, HTTPDownloader::Request::Data data) {
		QByteArray body;
		if (status >= 0)
			body = QByteArray(reinterpret_cast<const char*>(data.data()), static_cast<qsizetype>(std::min<size_t>(data.size(), 64 * 1024)));
		QTimer::singleShot(0, this, [reply, status, body = std::move(body)]() { reply(status, body); });
	};
	if (get)
		http->CreateRequest(url + "?" + form, std::move(callback), cancel.get());
	else
		http->CreatePostRequest(url, form, std::move(callback), cancel.get());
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
				q.counts = ReadCounts(*obj);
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

void Na2Lobby::heartbeat(const QString& id, const QString& token, const std::string& ip, int port, const std::string& lan, int hold,
	std::function<void(Result<Heartbeat>)> done)
{
	hold = std::clamp(hold, 0, MAX_HOLD);
	std::string form = fmt::format("action=heartbeat&id={}&token={}{}", id.toStdString(), token.toStdString(), AddressFields(ip, port, lan));
	if (hold > 0)
		form += fmt::format("&wait={}", hold);
	Reply reply = [done](int status, const QByteArray& body) {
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
	};
	send(form, false, std::move(reply), hold > 0);
}

void Na2Lobby::cancelHeld()
{
	bool any = false;
	for (const std::weak_ptr<ProgressCallback>& weak : m_held)
	{
		if (const std::shared_ptr<ProgressCallback> flag = weak.lock())
		{
			static_cast<CancelFlag*>(flag.get())->Cancel();
			any = true;
		}
	}
	m_held.clear();
	// Closes the connections now. The answers ("net") are handed on later, as all answers are.
	if (any && m_http_held)
		m_http_held->PollRequests();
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
	cancelHeld();
	if (m_http)
		m_http->WaitForAllRequests();
}

// ---------------------------------------------------------------------------------------------------------
// Self-test
// ---------------------------------------------------------------------------------------------------------

namespace
{
	class SelfTest final : public QObject
	{
	public:
		SelfTest(QObject* parent, int hold)
			: QObject(parent)
			, m_hold(std::clamp(hold, 3, Na2Lobby::MAX_HOLD))
			, m_host(new Na2Lobby(this))
			, m_joiner(new Na2Lobby(this))
		{
			// Its own "game version": meets nobody else.
			QByteArray ver;
			for (int i = 0; i < 5; i++)
				ver += QByteArray::number(QRandomGenerator::global()->generate(), 16).rightJustified(8, '0');
			m_ver = ver.toStdString();
			QTimer::singleShot((m_hold * 3 + 60) * 1000, this, [this]() {
				step("finished in time", false);
				finish();
			});
			stats();
		}

	private:
		void step(const char* what, bool ok, const QString& detail = QString())
		{
			if (m_done)
				return;
			m_failed = m_failed || !ok;
			m_lines += QStringLiteral("%1 %2%3").arg(ok ? QStringLiteral("ok  ") : QStringLiteral("FAIL"), QString::fromLatin1(what),
				detail.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(detail));
			Console.WriteLn("LOBBYTEST %s", m_lines.back().toUtf8().constData());
		}

		void finish()
		{
			if (m_done)
				return;
			m_done = true;
			m_lines += QStringLiteral("LOBBYTEST RESULT: %1").arg(m_failed ? QStringLiteral("FAILED") : QStringLiteral("OK"));
			Console.WriteLn("%s", m_lines.back().toUtf8().constData());
			const std::string path = Path::Combine(EmuFolders::Logs, "lobbytest.txt");
			FileSystem::WriteStringToFile(path.c_str(), (m_lines.join(QLatin1Char('\n')) + QLatin1Char('\n')).toStdString());
		}

		static QString describe(const QString& code, qint64 ms) { return QStringLiteral("%1%2 ms").arg(code.isEmpty() ? QString() : code + QStringLiteral(", ")).arg(ms); }

		void stats()
		{
			m_host->stats(m_ver, [this](Na2Lobby::Result<Na2Lobby::Counts> r) {
				step("stats", r.value.has_value(), r.code);
				m_host->quick(m_ver, "10.201.0.1", 7000, "192.168.0.10:7000", 2, 7, true, {}, [this](Na2Lobby::Result<Na2Lobby::Quick> q) {
					step("first player becomes the host", q.value && q.value->host, q.code);
					if (!q.value || !q.value->host)
						return finish();
					m_room = *q.value;
					heldFullTime();
				});
			});
		}

		void heldFullTime()
		{
			m_clock.start();
			m_host->heartbeat(m_room.id, m_room.token, "10.201.0.1", 7000, std::string(), m_hold, [this](Na2Lobby::Result<Na2Lobby::Heartbeat> r) {
				const qint64 took = m_clock.elapsed();
				step("held heartbeat: answered when its time was over",
					r.value && !r.value->playing && took >= (m_hold - 1) * 1000 && took < (m_hold + 6) * 1000, describe(r.code, took));
				heldUntilJoin();
			});
		}

		void heldUntilJoin()
		{
			m_clock.start();
			m_host->heartbeat(m_room.id, m_room.token, "10.201.0.1", 7000, std::string(), m_hold, [this](Na2Lobby::Result<Na2Lobby::Heartbeat> r) {
				const qint64 took = m_clock.elapsed();
				step("held heartbeat: answered when a player joined, with that player's address",
					r.value && r.value->playing && r.value->guest == "10.201.0.2:7001" && took >= 2000 && took < 2000 + 5000, describe(r.code, took));
				m_host->reopen(m_room.id, m_room.token);
				QTimer::singleShot(1500, this, [this]() { heldCancelled(); });
			});
			QTimer::singleShot(2000, this, [this]() {
				m_joiner->quick(m_ver, "10.201.0.2", 7001, std::string(), 0, 1, true, {}, [this](Na2Lobby::Result<Na2Lobby::Quick> q) {
					const bool ok = q.value && !q.value->host && q.value->address == "10.201.0.1:7000" && q.value->delay == 2 &&
					                q.value->rollback == 7 && q.value->id == m_room.id;
					step("second player joins and gets the host's address and settings", ok, q.code);
				});
			});
		}

		void heldCancelled()
		{
			m_clock.start();
			m_host->heartbeat(m_room.id, m_room.token, "10.201.0.1", 7000, std::string(), m_hold, [this](Na2Lobby::Result<Na2Lobby::Heartbeat> r) {
				const qint64 took = m_clock.elapsed();
				step("held heartbeat: dropped at once when cancelled", !r.value && r.code == QStringLiteral("net") && took >= 1900 && took < 3500,
					describe(r.code, took));
				m_host->close(m_room.id, m_room.token);
				QTimer::singleShot(1500, this, [this]() { closed(); });
			});
			QTimer::singleShot(2000, this, [this]() { m_host->cancelHeld(); });
		}

		void closed()
		{
			m_host->heartbeat(m_room.id, m_room.token, std::string(), 0, std::string(), 0, [this](Na2Lobby::Result<Na2Lobby::Heartbeat> r) {
				step("closed room is gone", !r.value && r.code == QStringLiteral("gone"), r.code);
				finish();
			});
		}

		const int m_hold;
		Na2Lobby* m_host;
		Na2Lobby* m_joiner;
		std::string m_ver;
		Na2Lobby::Quick m_room;
		QElapsedTimer m_clock;
		QStringList m_lines;
		bool m_failed = false;
		bool m_done = false;
	};
} // namespace

void Na2Lobby::StartSelfTest(QObject* parent, int hold)
{
	new SelfTest(parent, hold);
}

#include "moc_Na2Lobby.cpp"

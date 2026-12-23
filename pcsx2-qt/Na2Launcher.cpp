// SPDX-FileCopyrightText: 2026 NA2 Evolution Online contributors
// SPDX-License-Identifier: GPL-3.0+

#include "Na2Launcher.h"
#include "Na2Lobby.h"
#include "MainWindow.h"
#include "QtHost.h"

#include "pcsx2/Host.h"
#include "pcsx2/Rollback/Netplay.h"
#include "pcsx2/VMManager.h"
#include "pcsx2/ps2/BiosTools.h"

#include "BuildVersion.h"
#include "common/Console.h"
#include "common/Error.h"
#include "common/FileSystem.h"
#include "common/Path.h"
#include "common/StringUtil.h"

#include "fmt/format.h"

#include <QtCore/QCryptographicHash>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QDateTime>
#include <QtCore/QLocale>
#include <QtCore/QPointer>
#include <QtCore/QRegularExpression>
#include <QtCore/QTimer>
#include <QtCore/QUrl>
#include <QtGui/QCloseEvent>
#include <QtGui/QShowEvent>
#include <QtGui/QDesktopServices>
#include <QtGui/QScreen>
#include <QtWidgets/QApplication>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QFrame>
#include <QtWidgets/QGridLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>
#include <thread>

static constexpr const char* SECTION = "Launcher";
static constexpr int DEFAULT_PORT = 7000;
static constexpr int DEFAULT_DELAY = 2;
static constexpr int DEFAULT_ROLLBACK = 7;
static constexpr int MAX_DELAY = 8;
static constexpr int MAX_ROLLBACK = 8;
// A found player who does not come through within this time after the game is up counts as unreachable.
static constexpr int CONNECT_TIMEOUT_MS = 25000;
// How many found hosts in a row may be unreachable before the search gives up.
static constexpr int MAX_JOIN_FAILURES = 3;
// Heartbeats of a host. While it waits the server holds each one (Na2Lobby::MAX_HOLD); a server that does
// not is asked this often instead:
static constexpr int HEARTBEAT_PLAIN_MS = 2000;
static constexpr int HEARTBEAT_RETRY_MS = 5000; // after several failures in a row
static constexpr int HEARTBEAT_BOOTING_MS = 20000; // a joiner was found, the game is starting
static constexpr int HEARTBEAT_PLAYING_MS = 120000; // only so that the match counts as running
// The numbers of waiting players are asked for while the player is at this window, not for a window that
// was left open: every request counts against what a free server may answer per day.
static constexpr int STATS_EVERY_MS = 60000;
static constexpr int STATS_ACTIVE_FOR_MS = 10 * 60000;
static constexpr int STATS_AT_LEAST_MS = 20000;

static const char* STYLE = R"(
#Na2Launcher { background: qlineargradient(x1:0, y1:0, x2:1, y2:1, stop:0 #0b1018, stop:0.6 #131c2c, stop:1 #2b1a10); }
QLabel { color: #e8edf4; font-size: 13px; background: transparent; }
QLabel#Title { color: #ffffff; font-size: 28px; font-weight: 800; letter-spacing: 2px; }
QLabel#Subtitle { color: #ff9a3c; font-size: 12px; font-weight: 700; letter-spacing: 4px; }
QLabel#Section { color: #ff9a3c; font-size: 13px; font-weight: 800; letter-spacing: 2px; }
QLabel#Hint { color: #9fb0c6; font-size: 12px; }
QLabel#Status { color: #e8edf4; font-size: 13px; }
QFrame#Line { background: rgba(255, 255, 255, 28); max-height: 1px; border: none; }
QFrame#Panel { background: rgba(255, 255, 255, 12); border: 1px solid rgba(255, 255, 255, 28); border-radius: 6px; }
QPushButton { color: #e8edf4; background: rgba(255, 255, 255, 20); border: 1px solid rgba(255, 255, 255, 50);
	border-radius: 4px; padding: 7px 14px; font-size: 13px; font-weight: 600; }
QPushButton:hover { background: rgba(255, 255, 255, 38); }
QPushButton#Main { color: #1a1006; background: #ff9a3c; border: none; font-size: 14px; font-weight: 800; padding: 9px 22px; }
QPushButton#Main:hover { background: #ffb266; }
QPushButton:disabled, QPushButton#Main:disabled { color: #77818f; background: rgba(255, 255, 255, 10); }
QLineEdit, QComboBox { color: #ffffff; background: rgba(0, 0, 0, 110); border: 1px solid rgba(255, 255, 255, 50);
	border-radius: 4px; padding: 6px 8px; font-size: 13px; }
QComboBox QAbstractItemView { color: #ffffff; background: #131c2c; selection-background-color: #b5601a; }
QCheckBox { color: #e8edf4; font-size: 13px; spacing: 8px; }
)";

bool Na2Launcher::IsEnabled()
{
	return Host::GetBaseStringSettingValue(SECTION, "Game", "") == "NA2";
}

QString Na2Launcher::text(const char* pt, const char* en) const
{
	return QString::fromUtf8(m_portuguese ? pt : en);
}

Na2Launcher::Na2Launcher()
{
	m_portuguese = (QLocale::system().language() == QLocale::Portuguese);
	if (const std::string lang = Host::GetBaseStringSettingValue(SECTION, "Language", ""); !lang.empty())
		m_portuguese = (lang == "pt");

	setObjectName(QStringLiteral("Na2Launcher"));
	setAttribute(Qt::WA_StyledBackground, true);
	setStyleSheet(QString::fromUtf8(STYLE));
	setWindowTitle(QStringLiteral("NA2 Evolution Online"));
	setWindowIcon(QtHost::GetAppIcon());
	setMinimumSize(840, 690);

	QVBoxLayout* root = new QVBoxLayout(this);
	root->setContentsMargins(26, 16, 26, 12);
	root->setSpacing(10);

	QLabel* title = new QLabel(QStringLiteral("NA2 EVOLUTION ONLINE"), this);
	title->setObjectName(QStringLiteral("Title"));
	root->addWidget(title);
	QHBoxLayout* sub_row = new QHBoxLayout();
	QLabel* subtitle = new QLabel(text("VERSÃO DE TESTE COM ROLLBACK", "ROLLBACK TEST VERSION"), this);
	subtitle->setObjectName(QStringLiteral("Subtitle"));
	sub_row->addWidget(subtitle);
	sub_row->addStretch(1);
	QLabel* version = new QLabel(text("versão %1", "version %1").arg(QString::fromUtf8(BuildVersion::GitHash).left(8)), this);
	version->setObjectName(QStringLiteral("Hint"));
	sub_row->addWidget(version);
	root->addLayout(sub_row);

	auto panel = [this, root](const QString& name) {
		QFrame* frame = new QFrame(this);
		frame->setObjectName(QStringLiteral("Panel"));
		QVBoxLayout* l = new QVBoxLayout(frame);
		l->setContentsMargins(18, 11, 18, 12);
		l->setSpacing(8);
		QLabel* t = new QLabel(name, frame);
		t->setObjectName(QStringLiteral("Section"));
		l->addWidget(t);
		root->addWidget(frame);
		return l;
	};
	auto button = [this](const QString& name, bool main = false) {
		QPushButton* b = new QPushButton(name, this);
		if (main)
			b->setObjectName(QStringLiteral("Main"));
		b->setCursor(Qt::PointingHandCursor);
		return b;
	};
	auto hint = [this](const QString& t) {
		QLabel* l = new QLabel(t, this);
		l->setObjectName(QStringLiteral("Hint"));
		l->setWordWrap(true);
		return l;
	};

	// ---- Files ----
	QVBoxLayout* files = panel(text("ARQUIVOS", "FILES"));
	QGridLayout* grid = new QGridLayout();
	grid->setHorizontalSpacing(12);
	grid->setColumnStretch(0, 1);
	m_game_status = new QLabel(this);
	m_bios_status = new QLabel(this);
	QPushButton* game_browse = button(text("Escolher ISO...", "Choose ISO..."));
	QPushButton* bios_browse = button(text("Escolher BIOS...", "Choose BIOS..."));
	grid->addWidget(m_game_status, 0, 0);
	grid->addWidget(game_browse, 0, 1);
	grid->addWidget(m_bios_status, 1, 0);
	grid->addWidget(bios_browse, 1, 1);
	files->addLayout(grid);
	m_code = hint(QString());
	m_code->setTextInteractionFlags(Qt::TextSelectableByMouse);
	files->addWidget(m_code);

	// ---- Online ----
	QVBoxLayout* online = panel(text("JOGAR ONLINE", "PLAY ONLINE"));
	const int port = Host::GetBaseIntSettingValue(SECTION, "Port", DEFAULT_PORT);
	auto number_box = [this](int from, int to, int value) {
		QComboBox* box = new QComboBox(this);
		for (int i = from; i <= to; i++)
			box->addItem(QString::number(i), i);
		box->setCurrentIndex(std::max(box->findData(std::clamp(value, from, to)), 0));
		return box;
	};
	QHBoxLayout* search_row = new QHBoxLayout();
	search_row->setSpacing(10);
	m_search_button = button(text("BUSCAR PARTIDA", "FIND MATCH"), true);
	m_search_button->setMinimumWidth(190);
	search_row->addWidget(m_search_button);
	m_room_code = new QLineEdit(this);
	m_room_code->setMaxLength(16);
	m_room_code->setPlaceholderText(text("Código da sala (opcional)", "Room code (optional)"));
	m_room_code->setToolTip(text("Para jogar com um amigo: os dois digitam o mesmo código e clicam em Buscar partida.",
		"To play with a friend: both enter the same code and click Find match."));
	m_room_code->setText(QString::fromStdString(Host::GetBaseStringSettingValue(SECTION, "RoomCode", "")));
	m_room_code->setFixedWidth(210);
	search_row->addWidget(m_room_code);
	search_row->addStretch(1);
	search_row->addWidget(new QLabel(text("Atraso", "Delay"), this));
	m_delay = number_box(0, MAX_DELAY, Host::GetBaseIntSettingValue(SECTION, "Delay", DEFAULT_DELAY));
	search_row->addWidget(m_delay);
	search_row->addWidget(new QLabel(text("Rollback", "Rollback"), this));
	m_rollback = number_box(1, MAX_ROLLBACK, Host::GetBaseIntSettingValue(SECTION, "Rollback", DEFAULT_ROLLBACK));
	search_row->addWidget(m_rollback);
	online->addLayout(search_row);
	m_search_status = new QLabel(this);
	m_search_status->setObjectName(QStringLiteral("Status"));
	m_search_status->setWordWrap(true);
	m_search_status->setMinimumHeight(38);
	m_search_status->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
	online->addWidget(m_search_status);
	QFrame* line = new QFrame(this);
	line->setObjectName(QStringLiteral("Line"));
	line->setFixedHeight(1);
	online->addWidget(line);
	QHBoxLayout* direct_row = new QHBoxLayout();
	direct_row->setSpacing(10);
	direct_row->addWidget(new QLabel(text("Ou por IP:", "Or by IP:"), this));
	m_host = button(text("Criar partida", "Host"));
	direct_row->addWidget(m_host);
	m_address = new QLineEdit(this);
	m_address->setPlaceholderText(text("IP de quem criou a partida", "IP address of the host"));
	m_address->setText(QString::fromStdString(Host::GetBaseStringSettingValue(SECTION, "HostAddress", "")));
	direct_row->addWidget(m_address, 1);
	m_join = button(text("Entrar", "Join"));
	direct_row->addWidget(m_join);
	online->addLayout(direct_row);
	online->addWidget(hint(text("Por IP, quem cria libera a porta UDP %1 no roteador. No mesmo PC: 127.0.0.1. "
								"Quem cria (ou quem esperava na busca) é o jogador 1 e define atraso e rollback.",
		"By IP, the host forwards UDP port %1 in the router. On the same PC: 127.0.0.1. "
		"The host (or whoever waited in the search) is player 1 and sets delay and rollback.")
							   .arg(port)));

	// ---- Offline and settings ----
	QVBoxLayout* other = panel(text("OPÇÕES", "OPTIONS"));
	QHBoxLayout* options = new QHBoxLayout();
	options->setSpacing(10);
	options->addWidget(new QLabel(text("Qualidade", "Quality"), this));
	m_scale = new QComboBox(this);
	for (int i = 1; i <= 6; i++)
		m_scale->addItem((i == 1) ? text("1x (PC fraco)", "1x (slow PC)") : QStringLiteral("%1x").arg(i), i);
	m_scale->setCurrentIndex(std::max(m_scale->findData(Host::GetBaseIntSettingValue(SECTION, "Scale", 2)), 0));
	options->addWidget(m_scale);
	options->addSpacing(12);
	m_fullscreen = new QCheckBox(text("Tela cheia", "Fullscreen"), this);
	m_fullscreen->setChecked(Host::GetBaseBoolSettingValue(SECTION, "Fullscreen", false));
	options->addWidget(m_fullscreen);
	options->addSpacing(12);
	m_ping = new QCheckBox(text("Mostrar ping", "Show ping"), this);
	m_ping->setChecked(Host::GetBaseBoolSettingValue(SECTION, "ShowPing", true));
	options->addWidget(m_ping);
	options->addStretch(1);
	other->addLayout(options);
	QHBoxLayout* tools = new QHBoxLayout();
	tools->setSpacing(10);
	m_offline = button(text("Jogar sem internet", "Play offline"));
	tools->addWidget(m_offline);
	QPushButton* controls = button(text("Configurar controle", "Controller setup"));
	tools->addWidget(controls);
	QPushButton* logs = button(text("Abrir pasta de registros", "Open logs folder"));
	tools->addWidget(logs);
	tools->addStretch(1);
	other->addLayout(tools);
	root->addStretch(1);
	root->addWidget(hint(text("Baseado no PCSX2 e no Mawarunco (GPL-3.0). Não inclui BIOS nem jogo.",
		"Based on PCSX2 and Mawarunco (GPL-3.0). Contains no BIOS and no game.")));

	connect(game_browse, &QPushButton::clicked, this, &Na2Launcher::onBrowseGame);
	connect(bios_browse, &QPushButton::clicked, this, &Na2Launcher::onBrowseBios);
	m_lobby = new Na2Lobby(this);
	m_tick = new QTimer(this);
	m_tick->setInterval(50);
	connect(m_tick, &QTimer::timeout, this, &Na2Launcher::tick);
	m_heartbeat = new QTimer(this);
	m_heartbeat->setSingleShot(true);
	connect(m_heartbeat, &QTimer::timeout, this, &Na2Launcher::sendHeartbeat);
	m_hold = std::clamp(Host::GetBaseIntSettingValue(SECTION, "LobbyHoldSeconds", Na2Lobby::MAX_HOLD), 0, Na2Lobby::MAX_HOLD);
	m_monitor = new QTimer(this);
	m_monitor->setInterval(500);
	connect(m_monitor, &QTimer::timeout, this, &Na2Launcher::monitor);
	m_stats_timer = new QTimer(this);
	m_stats_timer->setInterval(STATS_EVERY_MS);
	connect(m_stats_timer, &QTimer::timeout, this, &Na2Launcher::pollStats);
	m_stats_timer->start();
	connect(m_search_button, &QPushButton::clicked, this, &Na2Launcher::onSearch);
	connect(m_room_code, &QLineEdit::returnPressed, this, &Na2Launcher::onSearch);
	connect(m_room_code, &QLineEdit::editingFinished, this, [this]() {
		// Another room code: other players count as waiting.
		m_stats_clock.invalidate();
		pollStats();
	});
	connect(m_host, &QPushButton::clicked, this, &Na2Launcher::onHost);
	connect(m_join, &QPushButton::clicked, this, &Na2Launcher::onJoin);
	connect(m_address, &QLineEdit::returnPressed, this, &Na2Launcher::onJoin);
	connect(m_offline, &QPushButton::clicked, this, [this]() { boot(std::string()); });
	connect(controls, &QPushButton::clicked, this, []() { g_main_window->openControllerSettings(); });
	connect(logs, &QPushButton::clicked, this, []() {
		QDesktopServices::openUrl(QUrl::fromLocalFile(QString::fromStdString(EmuFolders::Logs)));
	});
	connect(g_emu_thread, &EmuThread::onVMStarted, this, &QWidget::hide);
	connect(g_emu_thread, &EmuThread::onVMStarted, this, &Na2Launcher::applyWindowSize);
	connect(g_emu_thread, &EmuThread::onVMStarted, this, [this]() { m_boot_clock.start(); });
	connect(g_emu_thread, &EmuThread::onVMStopped, this, &Na2Launcher::showAgain);
	refresh();
	if (const int hold = Host::GetBaseIntSettingValue(SECTION, "LobbySelfTest", 0); hold > 0)
		QTimer::singleShot(1000, this, [this, hold]() { Na2Lobby::StartSelfTest(this, hold); });
}

Na2Launcher::~Na2Launcher()
{
	if (m_cancel_fingerprint)
		m_cancel_fingerprint->store(true);
}

void Na2Launcher::closeEvent(QCloseEvent* event)
{
	// A room must not stay behind when the program closes.
	cancelSearch();
	m_lobby->flush();
	event->accept();
	g_main_window->requestExit(false);
}

void Na2Launcher::showEvent(QShowEvent* event)
{
	QWidget::showEvent(event);
	QTimer::singleShot(0, this, &Na2Launcher::noteActivity);
}

bool Na2Launcher::event(QEvent* event)
{
	if (event->type() == QEvent::WindowActivate || event->type() == QEvent::Enter)
		noteActivity();
	return QWidget::event(event);
}

void Na2Launcher::noteActivity()
{
	const bool was_away = !m_activity_clock.isValid() || m_activity_clock.elapsed() > STATS_ACTIVE_FOR_MS;
	m_activity_clock.start();
	// Back at the window: the numbers shown may be old.
	if (was_away || !m_stats_clock.isValid() || m_stats_clock.elapsed() > STATS_EVERY_MS)
		pollStats();
}

void Na2Launcher::setBusy(bool busy)
{
	m_busy = busy;
	const bool searching = (m_search != Search::Idle);
	const bool ready = !busy && !searching && !m_bios_file.empty() && !m_game_path.empty();
	// Online needs the fingerprint of the disc image: another image would run apart from the first frames on.
	m_host->setEnabled(ready && !m_fingerprint.empty());
	m_join->setEnabled(ready && !m_fingerprint.empty());
	m_offline->setEnabled(ready);
	// While it searches, the button cancels.
	m_search_button->setEnabled(!busy && (searching || (ready && !m_fingerprint.empty() && !Na2Lobby::GetUrl().empty())));
	m_room_code->setEnabled(!busy && !searching);
	m_delay->setEnabled(!busy && !searching);
	m_rollback->setEnabled(!busy && !searching);
	updateSearchText();
}

void Na2Launcher::refresh()
{
	m_bios_file.clear();
	u32 version, region;
	std::string description, zone;
	const std::string configured = Host::GetBaseStringSettingValue("Filenames", "BIOS", "");
	if (!configured.empty() && IsBIOS(Path::Combine(EmuFolders::Bios, configured).c_str(), version, description, region, zone))
		m_bios_file = configured;
	if (m_bios_file.empty())
	{
		FileSystem::FindResultsArray files;
		FileSystem::FindFiles(EmuFolders::Bios.c_str(), "*", FILESYSTEM_FIND_FILES | FILESYSTEM_FIND_SORT_BY_NAME, &files);
		for (const FILESYSTEM_FIND_DATA& fd : files)
		{
			if (IsBIOS(fd.FileName.c_str(), version, description, region, zone))
			{
				m_bios_file = std::string(Path::GetFileName(fd.FileName));
				break;
			}
		}
	}
	const QString red = QStringLiteral("<span style='color:#ff6b6b'>&#9679;</span> ");
	const QString green = QStringLiteral("<span style='color:#6fd08c'>&#9679;</span> ");
	m_bios_description = m_bios_file.empty() ? std::string() : description;
	m_bios_status->setText(m_bios_file.empty() ? red + text("Falta a BIOS do PS2", "PS2 BIOS missing") :
												 green + QStringLiteral("BIOS: %1").arg(QString::fromStdString(description).toHtmlEscaped()));

	const std::string previous = m_game_path;
	m_game_path = Host::GetBaseStringSettingValue(SECTION, "GamePath", "");
	if (!m_game_path.empty() && !FileSystem::FileExists(m_game_path.c_str()))
		m_game_path.clear();
	m_game_status->setText(m_game_path.empty() ?
							   red + text("Falta a ISO do NA2 Evolution", "NA2 Evolution ISO missing") :
							   green + QStringLiteral("ISO: %1").arg(QString::fromStdString(std::string(Path::GetFileName(m_game_path))).toHtmlEscaped()));
	if (m_game_path != previous || m_fingerprint.empty())
		startFingerprint();
	setBusy(m_busy);
}

void Na2Launcher::startFingerprint()
{
	if (m_cancel_fingerprint)
		m_cancel_fingerprint->store(true);
	m_cancel_fingerprint.reset();
	m_fingerprint.clear();
	if (m_game_path.empty())
	{
		m_code->setText(QString());
		return;
	}

	const QString path = QString::fromStdString(m_game_path);
	const QFileInfo info(path);
	const std::string key = fmt::format("{}|{}|{}", m_game_path, info.size(), info.lastModified().toMSecsSinceEpoch());
	auto show = [this](const std::string& value) {
		m_fingerprint = value;
		// Now the search knows which players fit: is somebody waiting?
		QTimer::singleShot(0, this, &Na2Launcher::pollStats);
		m_code->setText(text("Código da ISO: %1. Os dois jogadores precisam ter o mesmo código.",
			"ISO code: %1. Both players need the same code.")
							.arg(QString::fromStdString(value.substr(0, 8)).toUpper()));
	};
	if (Host::GetBaseStringSettingValue(SECTION, "FingerprintKey", "") == key)
	{
		if (const std::string value = Host::GetBaseStringSettingValue(SECTION, "Fingerprint", ""); value.size() == 16)
		{
			show(value);
			return;
		}
	}

	m_code->setText(text("Lendo a ISO inteira pela primeira vez... 0%", "Reading the whole ISO for the first time... 0%"));
	auto cancel = std::make_shared<std::atomic_bool>(false);
	m_cancel_fingerprint = cancel;
	QPointer<Na2Launcher> self(this);
	std::thread([self, cancel, path, key, show]() {
		QFile file(path);
		QCryptographicHash hash(QCryptographicHash::Md5);
		bool ok = file.open(QIODevice::ReadOnly);
		const qint64 size = file.size();
		QByteArray block(8 * 1024 * 1024, Qt::Uninitialized);
		qint64 done = 0;
		int shown = 0;
		while (ok && done < size && !cancel->load())
		{
			const qint64 n = file.read(block.data(), block.size());
			if (n <= 0)
			{
				ok = false;
				break;
			}
			hash.addData(QByteArrayView(block.constData(), n));
			done += n;
			if (const int percent = static_cast<int>(done * 100 / size); percent != shown)
			{
				shown = percent;
				QMetaObject::invokeMethod(qApp, [self, cancel, percent]() {
					if (self && !cancel->load())
						self->m_code->setText(self->text("Lendo a ISO inteira pela primeira vez... %1%",
							"Reading the whole ISO for the first time... %1%").arg(percent));
				}, Qt::QueuedConnection);
			}
		}
		if (cancel->load())
			return;
		const std::string value = ok ? hash.result().toHex().left(16).toStdString() : std::string();
		QMetaObject::invokeMethod(qApp, [self, cancel, key, value, show]() {
			if (!self || cancel->load())
				return;
			if (value.empty())
			{
				self->m_code->setText(self->text("Não consegui ler a ISO.", "The ISO could not be read."));
				return;
			}
			Host::SetBaseStringSettingValue(SECTION, "FingerprintKey", key.c_str());
			Host::SetBaseStringSettingValue(SECTION, "Fingerprint", value.c_str());
			Host::CommitBaseSettingChanges();
			show(value);
			self->setBusy(self->m_busy);
		}, Qt::QueuedConnection);
	}).detach();
}

void Na2Launcher::onBrowseBios()
{
	const QString file = QFileDialog::getOpenFileName(this, text("Escolha a sua BIOS do PS2", "Choose your PS2 BIOS"), QString(),
		QStringLiteral("BIOS (*.bin *.rom *.rom0);;* (*.*)"));
	if (file.isEmpty())
		return;
	const std::string path = QDir::toNativeSeparators(file).toStdString();
	u32 version, region;
	std::string description, zone;
	if (!IsBIOS(path.c_str(), version, description, region, zone))
	{
		QMessageBox::warning(this, windowTitle(), text("Este arquivo não é uma BIOS de PS2.", "This file is not a PS2 BIOS."));
		return;
	}
	const std::string name(Path::GetFileName(path));
	const std::string target = Path::Combine(EmuFolders::Bios, name);
	FileSystem::EnsureDirectoryExists(EmuFolders::Bios.c_str(), false);
	if (path != target && !FileSystem::CopyFilePath(path.c_str(), target.c_str(), true))
	{
		QMessageBox::warning(this, windowTitle(), text("Não consegui copiar a BIOS para a pasta \"bios\".",
			"The BIOS could not be copied into the \"bios\" folder."));
		return;
	}
	Host::SetBaseStringSettingValue("Filenames", "BIOS", name.c_str());
	Host::CommitBaseSettingChanges();
	refresh();
}

void Na2Launcher::onBrowseGame()
{
	const QString file = QFileDialog::getOpenFileName(this, text("Escolha a ISO do NA2 Evolution", "Choose the NA2 Evolution ISO"),
		QString(), QStringLiteral("ISO (*.iso);;* (*.*)"));
	if (file.isEmpty())
		return;
	Host::SetBaseStringSettingValue(SECTION, "GamePath", QDir::toNativeSeparators(file).toUtf8().constData());
	Host::CommitBaseSettingChanges();
	refresh();
}

void Na2Launcher::showAgain()
{
	m_monitor->stop();
	const bool online = std::exchange(m_session_online, false);
	const bool by_launcher = std::exchange(m_ended_by_launcher, false);
	const bool connected = std::exchange(m_was_connected, false);
	const QString reason = std::exchange(m_end_reason, QString());
	// A session that never started must not start with the next game.
	Netplay::CancelLaunchOptions();
	const QString ended = reason.isEmpty() ? QString() : text("A partida terminou: %1.", "The match ended: %1.").arg(reason);

	if (m_search == Search::Booting || m_search == Search::Playing)
	{
		if (!connected && by_launcher && m_is_host)
		{
			// The joiner never came through: wait for the next player, on the same port.
			m_lobby->reopen(m_room_id, m_room_token);
			Error error;
			m_port = Netplay::OpenSearchSocket(m_port, &error);
			if (m_port == 0)
			{
				cancelSearch(text("Não consegui abrir a porta de rede de novo.", "The network port could not be opened again."));
			}
			else
			{
				m_search = Search::Hosting;
				m_counts = {}; // they counted this room as a running match
				m_notice = text("O outro jogador não conseguiu conectar. Continuando a busca.",
					"The other player could not connect. Still searching.");
				// Not at once: the server must have seen "reopen" before this room's next heartbeat.
				startHeartbeat(HEARTBEAT_PLAIN_MS);
				m_tick->start();
			}
		}
		else if (!connected && by_launcher)
		{
			// This host cannot be reached from here: look for another one.
			m_avoid.append(m_room_id);
			m_room_id.clear();
			if (++m_join_failures >= MAX_JOIN_FAILURES)
			{
				cancelSearch(text("Não deu para conectar com os jogadores encontrados. A internet de um dos lados pode não "
								  "aceitar conexão direta.",
					"Could not connect to the players that were found. One side's internet may not allow direct connections."));
			}
			else
			{
				m_notice = text("Não deu para conectar com esse jogador. Buscando outro.",
					"Could not connect to that player. Searching for another one.");
				beginSearch();
			}
		}
		else
		{
			// The match is over, or the player closed the game.
			cancelSearch(ended);
		}
	}
	else if (online)
	{
		m_notice = ended;
	}

	setBusy(false);
	refresh();
	show();
	raise();
	activateWindow();
}

void Na2Launcher::applyWindowSize()
{
	if (m_fullscreen->isChecked())
		return;
	int w = 1280;
	int h = 720;
	if (const QScreen* screen = this->screen())
	{
		const QRect area = screen->availableGeometry();
		const qreal dpr = screen->devicePixelRatio();
		h = std::min(h, static_cast<int>(std::min((area.height() - 40) * dpr, area.width() * dpr * 9 / 16)));
		w = h * 16 / 9;
	}
	emit g_emu_thread->onResizeRenderWindowRequested(w, h);
}

void Na2Launcher::onHost()
{
	m_notice.clear();
	boot(fmt::format("host={},delay={},rollback={}", Host::GetBaseIntSettingValue(SECTION, "Port", DEFAULT_PORT),
		m_delay->currentData().toInt(), m_rollback->currentData().toInt()));
}

void Na2Launcher::onJoin()
{
	if (!m_join->isEnabled())
		return;
	std::string address = m_address->text().trimmed().toStdString();
	// Only an IP address (IPv4 or [IPv6]) with an optional port.
	static const QRegularExpression valid(QStringLiteral("^[0-9A-Fa-f.:\\[\\]]+$"));
	if (address.empty() || !valid.match(QString::fromStdString(address)).hasMatch())
	{
		QMessageBox::warning(this, windowTitle(), text("Digite o IP de quem criou a partida. No mesmo PC: 127.0.0.1",
			"Enter the IP address of the host. On the same PC: 127.0.0.1"));
		m_address->setFocus();
		return;
	}
	const bool ipv6 = address.starts_with('[');
	if (!(ipv6 ? (address.find("]:") != std::string::npos) : (address.find(':') != std::string::npos)))
		address += fmt::format(":{}", Host::GetBaseIntSettingValue(SECTION, "Port", DEFAULT_PORT));
	m_notice.clear();
	boot(fmt::format("join={},delay={},rollback={}", address, m_delay->currentData().toInt(), m_rollback->currentData().toInt()));
}

bool Na2Launcher::boot(const std::string& netplay_spec)
{
	refresh();
	if (m_bios_file.empty() || m_game_path.empty() || QtHost::IsVMValid())
		return false;
	const bool online = !netplay_spec.empty();

	Host::SetBaseIntSettingValue(SECTION, "Delay", m_delay->currentData().toInt());
	Host::SetBaseIntSettingValue(SECTION, "Rollback", m_rollback->currentData().toInt());
	Host::SetBaseIntSettingValue(SECTION, "Scale", m_scale->currentData().toInt());
	Host::SetBaseBoolSettingValue(SECTION, "Fullscreen", m_fullscreen->isChecked());
	Host::SetBaseBoolSettingValue(SECTION, "ShowPing", m_ping->isChecked());
	Host::SetBaseStringSettingValue(SECTION, "HostAddress", m_address->text().trimmed().toUtf8().constData());
	Host::SetBaseStringSettingValue(SECTION, "RoomCode", m_room_code->text().trimmed().toUtf8().constData());

	Host::SetBaseStringSettingValue("Filenames", "BIOS", m_bios_file.c_str());
	Host::SetBaseStringSettingValue("Pad1", "Type", "DualShock2");
	Host::SetBaseStringSettingValue("Pad2", "Type", "DualShock2");
	// Another memory card on one side would change what the game does: none in a match.
	Host::SetBaseBoolSettingValue("MemoryCards", "Slot1_Enable", !online);
	Host::SetBaseBoolSettingValue("MemoryCards", "Slot2_Enable", false);
	Host::SetBaseBoolSettingValue("EmuCore", "EnableCheats", false);
	// Everything that changes how the game is emulated must be the same on both PCs, or the two games run
	// apart: set it here every time, whatever a settings file says. (Multi-threaded VU1 is not repeatable
	// at all; cycle rates and the recompilers change the timing.)
	Host::SetBaseBoolSettingValue("EmuCore", "EnablePatches", true);
	Host::SetBaseBoolSettingValue("EmuCore", "EnableGameFixes", true);
	Host::SetBaseBoolSettingValue("EmuCore", "EnableWideScreenPatches", false);
	Host::SetBaseBoolSettingValue("EmuCore", "EnableNoInterlacingPatches", false);
	Host::SetBaseBoolSettingValue("EmuCore", "EnableFastBoot", true);
	Host::SetBaseBoolSettingValue("EmuCore", "EnableFastBootFastForward", false);
	Host::SetBaseIntSettingValue("EmuCore/Speedhacks", "EECycleRate", 0);
	Host::SetBaseIntSettingValue("EmuCore/Speedhacks", "EECycleSkip", 0);
	Host::SetBaseBoolSettingValue("EmuCore/Speedhacks", "fastCDVD", false);
	Host::SetBaseBoolSettingValue("EmuCore/Speedhacks", "IntcStat", true);
	Host::SetBaseBoolSettingValue("EmuCore/Speedhacks", "WaitLoop", true);
	Host::SetBaseBoolSettingValue("EmuCore/Speedhacks", "vuFlagHack", true);
	Host::SetBaseBoolSettingValue("EmuCore/Speedhacks", "vuThread", false);
	Host::SetBaseBoolSettingValue("EmuCore/Speedhacks", "vu1Instant", true);
	Host::SetBaseBoolSettingValue("EmuCore/CPU/Recompiler", "EnableEE", true);
	Host::SetBaseBoolSettingValue("EmuCore/CPU/Recompiler", "EnableIOP", true);
	Host::SetBaseBoolSettingValue("EmuCore/CPU/Recompiler", "EnableEECache", false);
	Host::SetBaseBoolSettingValue("EmuCore/CPU/Recompiler", "EnableVU0", true);
	Host::SetBaseBoolSettingValue("EmuCore/CPU/Recompiler", "EnableVU1", true);
	Host::SetBaseBoolSettingValue("EmuCore/CPU/Recompiler", "EnableFastmem", true);
	Host::SetBaseBoolSettingValue("EmuCore/Rollback", "DeterministicEEBlocks", true);
	Host::SetBaseBoolSettingValue("EmuCore/Rollback", "DeterministicIOPBlocks", true);
	// One more emulated frame per frame for one frame less input delay: too heavy for slower PCs.
	Host::SetBaseIntSettingValue("EmuCore/Rollback", "RunAhead", 0);
	Host::SetBaseStringSettingValue("EmuCore/GS", "AspectRatio", "16:9");
	Host::SetBaseFloatSettingValue("EmuCore/GS", "upscale_multiplier", static_cast<float>(m_scale->currentData().toInt()));
	Host::SetBaseBoolSettingValue("UI", "StartFullscreen", m_fullscreen->isChecked());
	Host::SetBaseBoolSettingValue("UI", "RenderToSeparateWindow", true);
	Host::SetBaseBoolSettingValue("UI", "HideMainWindowWhenRunning", true);
	Host::CommitBaseSettingChanges();
	g_emu_thread->applySettings();

	// Nothing left over from a game that never started.
	Netplay::CancelLaunchOptions();
	if (online)
	{
		// Both disc images are compared before the match starts.
		std::string spec = netplay_spec + fmt::format(",game={}", m_fingerprint);
		if (m_ping->isChecked())
			spec += ",ping";
		if (m_portuguese)
			spec += ",lang=pt";
		// Automated tests only: further session options (scripted input).
		if (const std::string test = Host::GetBaseStringSettingValue(SECTION, "TestSpec", ""); !test.empty())
			spec += "," + test;
		Error error;
		if (!Netplay::SetLaunchOptions(spec, &error))
		{
			QMessageBox::critical(this, windowTitle(), QString::fromStdString(error.GetDescription()));
			return false;
		}
	}
	m_session_online = online;
	m_was_connected = false;
	m_ended_by_launcher = false;
	m_end_reason.clear();

	// Stays visible until the game runs. If the boot fails, the buttons come back.
	setBusy(true);
	QTimer::singleShot(15000, this, [this]() {
		if (!QtHost::IsVMValid() && isVisible() && m_busy)
			showAgain();
	});
	auto params = std::make_shared<VMBootParameters>();
	params->filename = m_game_path;
	params->fullscreen = m_fullscreen->isChecked();
	g_emu_thread->startVM(std::move(params));
	if (online)
		m_monitor->start();
	return true;
}

// ---------------------------------------------------------------------------------------------------
// Match search: the meeting point (Na2Lobby) brings two players together, the match is direct.
// ---------------------------------------------------------------------------------------------------

std::string Na2Launcher::lobbyVersion() const
{
	// Only players with the same program, BIOS and disc image can play together; a room code makes a
	// private group of its own. The server only ever sees this hash.
	const std::string key = fmt::format("NA2Q1|{}|{}|{}|{}", BuildVersion::GitHash, m_bios_description, m_fingerprint,
		m_room_code->text().trimmed().toUpper().toStdString());
	return QCryptographicHash::hash(QByteArray::fromStdString(key), QCryptographicHash::Sha1).toHex().toStdString();
}

void Na2Launcher::onSearch()
{
	if (m_search != Search::Idle)
	{
		cancelSearch();
		return;
	}
	refresh();
	if (!m_search_button->isEnabled() || QtHost::IsVMValid())
		return;
	static const QRegularExpression valid(QStringLiteral("^[A-Za-z0-9]{3,16}$"));
	const QString code = m_room_code->text().trimmed();
	if (!code.isEmpty() && !valid.match(code).hasMatch())
	{
		QMessageBox::information(this, windowTitle(), text("O código da sala tem de 3 a 16 letras ou números, sem espaços.", "A room code has 3 to 16 letters or digits, no spaces."));
		m_room_code->setFocus();
		return;
	}
	Host::SetBaseIntSettingValue(SECTION, "Delay", m_delay->currentData().toInt());
	Host::SetBaseIntSettingValue(SECTION, "Rollback", m_rollback->currentData().toInt());
	Host::SetBaseStringSettingValue(SECTION, "RoomCode", code.toUtf8().constData());
	Host::CommitBaseSettingChanges();

	m_search_ver = lobbyVersion();
	m_search_hidden = !code.isEmpty();
	m_avoid.clear();
	m_join_failures = 0;
	m_lobby_failures = 0;
	m_notice.clear();
	m_counts = {};
	m_search_clock.start();
	beginSearch();
}

void Na2Launcher::beginSearch()
{
	// The UDP socket of the match, from now on: the meeting point is told its public address, and the game
	// takes this very socket over, so the router's mapping is the one the other player was given.
	Error error;
	m_port = Netplay::OpenSearchSocket(Host::GetBaseIntSettingValue(SECTION, "Port", DEFAULT_PORT), &error);
	if (m_port == 0)
	{
		cancelSearch(text("Não consegui abrir uma porta de rede neste PC.", "No network port could be opened on this PC."));
		return;
	}
	m_generation++;
	m_is_host = false;
	m_search = Search::Preparing;
	m_step_clock.start();
	m_tick->start();
	setBusy(m_busy);
}

void Na2Launcher::cancelSearch(const QString& message)
{
	m_generation++;
	m_tick->stop();
	stopHeartbeat();
	m_lobby->cancelHeld();
	if (!m_room_id.isEmpty() && m_is_host)
		m_lobby->close(m_room_id, m_room_token);
	m_room_id.clear();
	m_room_token.clear();
	m_is_host = false;
	Netplay::CloseSearchSocket();
	Netplay::SetPunchTarget({});
	m_search = Search::Idle;
	m_notice = message;
	setBusy(m_busy);
}

void Na2Launcher::tick()
{
	// Keeps the socket's place in the router, asks the STUN servers, punches towards a joiner.
	Netplay::PollSearchSocket();
	if (m_search == Search::Preparing)
	{
		int symmetric = -1;
		const std::string address = Netplay::GetPublicAddress(&symmetric);
		const qint64 waited = m_step_clock.elapsed();
		// Both STUN servers answered, or one did and the other stays silent. Without any answer the
		// meeting point uses the address the request comes from.
		if ((!address.empty() && (symmetric >= 0 || waited > 1500)) || waited > 3500)
		{
			m_symmetric = (symmetric == 1);
			ask();
		}
	}
	if (m_search_clock.elapsed() / 1000 != m_shown_seconds)
		updateSearchText();
}

/// "ip:port" from the STUN servers, split; without an answer no address and the local port.
static void SplitPublic(const std::string& address, int local_port, std::string* ip, int* port)
{
	const size_t colon = address.rfind(':');
	*ip = (colon == std::string::npos) ? std::string() : address.substr(0, colon);
	*port = (colon == std::string::npos) ? local_port : StringUtil::FromChars<int>(std::string_view(address).substr(colon + 1)).value_or(local_port);
}

std::string Na2Launcher::lanAddress() const
{
	// On the same PC or in the same home network the other player reaches this address, not the public one.
	// Only an address of a private network counts (10.x, 172.16-31.x, 192.168.x, 100.64-127.x, 169.254.x);
	// anything else leaves the address of this PC itself, which still covers two windows on one PC.
	const std::string local = Netplay::GetLocalAddress();
	static const QRegularExpression privateNet(
		QStringLiteral("^(10\\.|192\\.168\\.|169\\.254\\.|172\\.(1[6-9]|2[0-9]|3[01])\\.|100\\.(6[4-9]|[7-9][0-9]|1[01][0-9]|12[0-7])\\.)"));
	const bool usable = !local.empty() && privateNet.match(QString::fromStdString(local)).hasMatch();
	return fmt::format("{}:{}", usable ? local : std::string("127.0.0.1"), m_port);
}

void Na2Launcher::ask()
{
	m_search = Search::Asking;
	std::string ip;
	int port = 0;
	SplitPublic(Netplay::GetPublicAddress(), m_port, &ip, &port);
	m_lobby->quick(m_search_ver, ip, port, lanAddress(), m_delay->currentData().toInt(), m_rollback->currentData().toInt(),
		m_search_hidden, m_avoid, [this, generation = m_generation](Na2Lobby::Result<Na2Lobby::Quick> result) {
			if (generation != m_generation || m_search != Search::Asking)
			{
				// Cancelled meanwhile: do not leave a room behind.
				if (result.value && result.value->host)
					m_lobby->close(result.value->id, result.value->token);
				return;
			}
			if (!result.value)
			{
				cancelSearch(lobbyMessage(result.code));
				return;
			}
			const Na2Lobby::Quick& q = *result.value;
			m_room_id = q.id;
			m_is_host = q.host;
			if (q.host)
			{
				// Nobody was waiting: wait here, the game opens when somebody comes.
				m_room_token = q.token;
				m_search = Search::Hosting;
				// The next numbers come with the first heartbeat, which the server may hold for a while.
				m_counts = q.counts;
				startHeartbeat(0);
				updateSearchText();
				return;
			}
			std::string spec = fmt::format("join={},port={},delay={},rollback={}", q.address, m_port, q.delay, q.rollback);
			if (!q.lan.empty())
				spec += ",alt=" + q.lan;
			bootFound(spec);
		});
}

void Na2Launcher::startHeartbeat(int first_ms)
{
	m_heartbeat_chain++;
	m_heartbeat->start(first_ms);
}

void Na2Launcher::stopHeartbeat()
{
	m_heartbeat_chain++;
	m_heartbeat->stop();
}

void Na2Launcher::scheduleHeartbeat(qint64 took, bool failed)
{
	if (m_room_id.isEmpty() || !m_is_host)
		return;
	switch (m_search)
	{
		case Search::Hosting:
			// A held heartbeat comes back after its hold time: the next one goes out at once. An answer that
			// came early (a server that does not hold, an error) must not turn this into a tight loop.
			if (failed)
				m_heartbeat->start((m_lobby_failures >= 3) ? HEARTBEAT_RETRY_MS : HEARTBEAT_PLAIN_MS);
			else
				m_heartbeat->start(static_cast<int>(std::clamp<qint64>(HEARTBEAT_PLAIN_MS - took, 0, HEARTBEAT_PLAIN_MS)));
			break;
		case Search::Booting:
			m_heartbeat->start(HEARTBEAT_BOOTING_MS);
			break;
		case Search::Playing:
			m_heartbeat->start(HEARTBEAT_PLAYING_MS);
			break;
		default:
			break;
	}
}

void Na2Launcher::sendHeartbeat()
{
	if (m_room_id.isEmpty() || !m_is_host)
	{
		stopHeartbeat();
		return;
	}
	std::string ip;
	int port = 0;
	SplitPublic(Netplay::GetPublicAddress(), m_port, &ip, &port);
	// Only a waiting host is held: then the answer is the news that somebody came.
	const int hold = (m_search == Search::Hosting) ? m_hold : 0;
	QElapsedTimer clock;
	clock.start();
	m_lobby->heartbeat(m_room_id, m_room_token, ip, port, lanAddress(), hold,
		[this, id = m_room_id, chain = m_heartbeat_chain, hold, clock](Na2Lobby::Result<Na2Lobby::Heartbeat> result) {
			if (id != m_room_id || chain != m_heartbeat_chain)
				return; // answer for a room that is already closed, or of heartbeats that were started anew
			const qint64 took = clock.elapsed();
			if (!result.value)
			{
				if (result.code == QStringLiteral("gone") && m_search == Search::Hosting)
				{
					// The room timed out (the PC slept, the connection was away): ask again with the same socket.
					m_room_id.clear();
					m_room_token.clear();
					stopHeartbeat();
					m_search = Search::Preparing;
					m_step_clock.start();
					updateSearchText();
					return;
				}
				m_lobby_failures++;
				// A held request that was cut on its way, before its time was over (a proxy, an antivirus, a
				// network that drops long connections): hold for a shorter time from now on, down to plain asking.
				if (hold > 0 && result.code == QStringLiteral("net") && took > 4000 && took < hold * 1000 - 500 && m_hold >= hold)
				{
					m_hold = (hold > 6) ? hold / 2 : 0;
					Console.Warning("Lobby: a heartbeat held for %d s failed after %.1f s; holding for %d s from now on.", hold,
						static_cast<double>(took) / 1000.0, m_hold);
				}
				scheduleHeartbeat(took, true);
				updateSearchText();
				return;
			}
			m_lobby_failures = 0;
			m_counts = result.value->counts;
			if (m_search == Search::Hosting && result.value->playing && !result.value->guest.empty())
			{
				// Somebody took the room: open the router towards them right away, then the game.
				std::string target = result.value->guest;
				if (!result.value->guest_lan.empty())
					target += "," + result.value->guest_lan;
				Netplay::SetPunchTarget(target);
				bootFound(fmt::format("host={},delay={},rollback={}", m_port, m_delay->currentData().toInt(),
					m_rollback->currentData().toInt()));
				scheduleHeartbeat(took, false);
				return;
			}
			scheduleHeartbeat(took, false);
			updateSearchText();
		});
}

void Na2Launcher::bootFound(const std::string& spec)
{
	m_search = Search::Booting;
	m_notice.clear();
	updateSearchText();
	// "private": the other player's address is not shown on the screen.
	if (!boot(spec + ",private"))
		cancelSearch(text("O jogo não abriu.", "The game did not start."));
}

void Na2Launcher::monitor()
{
	// Not up yet, or already gone (then showAgain handles the end).
	if (!QtHost::IsVMValid() || !m_session_online)
		return;
	const Netplay::Phase phase = Netplay::GetPhase();
	if (phase == Netplay::Phase::Running)
	{
		if (!m_was_connected)
		{
			m_was_connected = true;
			m_tick->stop();
			if (m_search == Search::Booting)
			{
				m_search = Search::Playing;
			}
		}
	}
	else if (phase == Netplay::Phase::Failed)
	{
		// The other player left, the connection is gone, or the handshake was refused: back to this window.
		m_end_reason = QString::fromStdString(Netplay::GetFailure());
		endSession();
	}
	else if (m_search == Search::Booting && m_boot_clock.isValid() &&
			 m_boot_clock.elapsed() > Host::GetBaseIntSettingValue(SECTION, "ConnectTimeoutMs", CONNECT_TIMEOUT_MS))
	{
		endSession();
	}
}

void Na2Launcher::endSession()
{
	m_monitor->stop();
	m_ended_by_launcher = true;
	// As when the player closes the game window (keeps a window visible meanwhile: without one Qt would end
	// the whole program). In launcher mode there is no question and no save state.
	g_main_window->requestShutdown(false, false, false);
}

QString Na2Launcher::lobbyMessage(const QString& code) const
{
	if (code == QStringLiteral("rate"))
		return text("Muitas buscas em pouco tempo. Espere alguns minutos e tente de novo.", "Too many searches in a short time. Wait a few minutes and try again.");
	if (code == QStringLiteral("ip"))
		return text("Não consegui descobrir o endereço deste PC na internet (o roteador ou a rede bloqueiam). Tente por IP ou com uma VPN.",
			"The public address of this PC could not be found (the router or network blocks it). Try by IP or with a VPN.");
	if (code == QStringLiteral("net"))
		return text("Não consegui falar com o servidor de partidas. Confira a internet e tente de novo.",
			"The match server could not be reached. Check the internet connection and try again.");
	return text("O servidor de partidas não aceitou o pedido (%1). Tente de novo mais tarde.", "The match server refused the request (%1). Try again later.").arg(code);
}

void Na2Launcher::updateSearchText()
{
	const bool searching = (m_search != Search::Idle);
	m_search_button->setText(searching ? text("CANCELAR", "CANCEL") : text("BUSCAR PARTIDA", "FIND MATCH"));
	m_shown_seconds = m_search_clock.isValid() ? m_search_clock.elapsed() / 1000 : 0;

	auto people = [this](int n, const char* pt_one, const char* pt_many, const char* en_one, const char* en_many) {
		return (n == 1) ? text(pt_one, en_one) : text(pt_many, en_many).arg(n);
	};
	QStringList notes;
	if (m_counts.waiting > 0 && !searching)
		notes << QStringLiteral("<b>%1</b>").arg(people(m_counts.waiting, "1 pessoa esperando agora.", "%1 pessoas esperando agora.", "1 player is waiting now.", "%1 players are waiting now."));
	if (m_counts.others > 0)
		notes << people(m_counts.others, "1 pessoa espera com outra ISO, BIOS ou versão do programa.",
			"%1 pessoas esperam com outra ISO, BIOS ou versão do programa.", "1 player waits with another ISO, BIOS or program version.",
			"%1 players wait with another ISO, BIOS or program version.");
	if (m_counts.playing > 0)
		notes << people(m_counts.playing, "1 partida em andamento.", "%1 partidas em andamento.", "1 match is running.", "%1 matches are running.");

	QString main;
	const QString notice = m_notice.isEmpty() ? QString() : QStringLiteral("<span style='color:#ffb266'>%1</span>").arg(m_notice.toHtmlEscaped());
	switch (m_search)
	{
		case Search::Idle:
			if (Na2Lobby::GetUrl().empty())
				main = text("O servidor de partidas ainda não foi configurado neste pacote. Por enquanto, jogue por IP.",
					"The match server is not set up in this package yet. For now, play by IP.");
			else if (!notice.isEmpty())
				main = notice;
			else if (notes.isEmpty())
				main = text("Acha outra pessoa que esteja buscando agora. Para jogar com um amigo, os dois digitam o mesmo "
							"código de sala e clicam em Buscar partida.",
					"Finds another player who is searching now. To play with a friend, both enter the same room code and click Find match.");
			break;
		case Search::Preparing:
		case Search::Asking:
			main = text("Preparando a conexão ...", "Preparing the connection ...");
			break;
		case Search::Hosting:
			main = text("Procurando adversário ... %1:%2", "Searching for an opponent ... %1:%2")
			           .arg(m_shown_seconds / 60)
			           .arg(m_shown_seconds % 60, 2, 10, QLatin1Char('0'));
			if (m_lobby_failures >= 3)
				main += QStringLiteral(" ") + text("(sem resposta do servidor, tentando de novo)", "(no answer from the server, trying again)");
			if (!notice.isEmpty())
				notes.prepend(notice);
			if (m_symmetric)
				notes << text("Aviso: este roteador troca de porta a cada conexão; com algumas pessoas pode não conectar.",
					"Note: this router changes the port per connection; it may not connect with some players.");
			break;
		case Search::Booting:
		case Search::Playing:
			main = text("Adversário encontrado! Conectando ...", "Opponent found! Connecting ...");
			break;
	}
	if (!main.isEmpty() && !notes.isEmpty())
		main += QStringLiteral("<br>");
	m_search_status->setText(main + notes.join(QStringLiteral(" ")));
}

void Na2Launcher::pollStats()
{
	// Shows whether somebody waits, before the player decides to search. Only while the player is at this
	// window, and not again right after the last time.
	const bool away = !m_activity_clock.isValid() || m_activity_clock.elapsed() > STATS_ACTIVE_FOR_MS;
	if (away && m_search == Search::Idle && (m_counts.waiting > 0 || m_counts.others > 0 || m_counts.playing > 0))
	{
		// Nobody is looking and nothing is asked any more: rather no numbers than old ones.
		m_counts = {};
		updateSearchText();
	}
	if (away || m_search != Search::Idle || m_busy || !isVisible() || isMinimized() || m_fingerprint.empty() || m_bios_file.empty() ||
		Na2Lobby::GetUrl().empty() || (m_stats_clock.isValid() && m_stats_clock.elapsed() < STATS_AT_LEAST_MS))
	{
		return;
	}
	m_stats_clock.start();
	m_lobby->stats(lobbyVersion(), [this](Na2Lobby::Result<Na2Lobby::Counts> result) {
		if (m_search != Search::Idle || !result.value)
			return;
		m_counts = *result.value;
		updateSearchText();
	});
}

#include "moc_Na2Launcher.cpp"

// SPDX-FileCopyrightText: 2026 NA2 Evolution Online contributors
// SPDX-License-Identifier: GPL-3.0+

#include "Na2Launcher.h"
#include "MainWindow.h"
#include "QtHost.h"

#include "pcsx2/Host.h"
#include "pcsx2/Rollback/Netplay.h"
#include "pcsx2/VMManager.h"
#include "pcsx2/ps2/BiosTools.h"

#include "BuildVersion.h"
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

static const char* STYLE = R"(
#Na2Launcher { background: qlineargradient(x1:0, y1:0, x2:1, y2:1, stop:0 #0b1018, stop:0.6 #131c2c, stop:1 #2b1a10); }
QLabel { color: #e8edf4; font-size: 13px; background: transparent; }
QLabel#Title { color: #ffffff; font-size: 28px; font-weight: 800; letter-spacing: 2px; }
QLabel#Subtitle { color: #ff9a3c; font-size: 12px; font-weight: 700; letter-spacing: 4px; }
QLabel#Section { color: #ff9a3c; font-size: 13px; font-weight: 800; letter-spacing: 2px; }
QLabel#Hint { color: #9fb0c6; font-size: 12px; }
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
	setMinimumSize(820, 700);

	QVBoxLayout* root = new QVBoxLayout(this);
	root->setContentsMargins(26, 20, 26, 16);
	root->setSpacing(12);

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
		l->setContentsMargins(18, 14, 18, 14);
		l->setSpacing(10);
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
	QHBoxLayout* host_row = new QHBoxLayout();
	host_row->setSpacing(10);
	m_host = button(text("CRIAR PARTIDA", "HOST"), true);
	host_row->addWidget(m_host);
	host_row->addSpacing(10);
	auto number_box = [this](int from, int to, int value) {
		QComboBox* box = new QComboBox(this);
		for (int i = from; i <= to; i++)
			box->addItem(QString::number(i), i);
		box->setCurrentIndex(std::max(box->findData(std::clamp(value, from, to)), 0));
		return box;
	};
	host_row->addWidget(new QLabel(text("Atraso", "Delay"), this));
	m_delay = number_box(0, MAX_DELAY, Host::GetBaseIntSettingValue(SECTION, "Delay", DEFAULT_DELAY));
	host_row->addWidget(m_delay);
	host_row->addWidget(new QLabel(text("Rollback", "Rollback"), this));
	m_rollback = number_box(1, MAX_ROLLBACK, Host::GetBaseIntSettingValue(SECTION, "Rollback", DEFAULT_ROLLBACK));
	host_row->addWidget(m_rollback);
	host_row->addStretch(1);
	online->addLayout(host_row);
	QHBoxLayout* join_row = new QHBoxLayout();
	join_row->setSpacing(10);
	m_address = new QLineEdit(this);
	m_address->setPlaceholderText(text("IP de quem criou a partida", "IP address of the host"));
	m_address->setText(QString::fromStdString(Host::GetBaseStringSettingValue(SECTION, "HostAddress", "")));
	join_row->addWidget(m_address, 1);
	m_join = button(text("ENTRAR", "JOIN"), true);
	join_row->addWidget(m_join);
	online->addLayout(join_row);
	online->addWidget(hint(text("Quem cria é o jogador 1 e escolhe atraso e rollback para os dois. Teste no mesmo PC: abra o programa "
								"duas vezes, crie em uma janela e entre na outra com 127.0.0.1. Pela internet, quem cria precisa liberar a "
								"porta UDP %1 no roteador (ou os dois usam uma VPN como Radmin).",
		"The host is player 1 and picks delay and rollback for both. Test on one PC: start the program twice, host in one "
		"window and join in the other with 127.0.0.1. Over the internet the host forwards UDP port %1 in the router (or both "
		"use a VPN such as Radmin).")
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
	connect(g_emu_thread, &EmuThread::onVMStopped, this, &Na2Launcher::showAgain);
	refresh();
}

Na2Launcher::~Na2Launcher()
{
	if (m_cancel_fingerprint)
		m_cancel_fingerprint->store(true);
}

void Na2Launcher::closeEvent(QCloseEvent* event)
{
	event->accept();
	g_main_window->requestExit(false);
}

void Na2Launcher::setBusy(bool busy)
{
	m_busy = busy;
	const bool ready = !busy && !m_bios_file.empty() && !m_game_path.empty();
	// Online needs the fingerprint of the disc image: another image would run apart from the first frames on.
	m_host->setEnabled(ready && !m_fingerprint.empty());
	m_join->setEnabled(ready && !m_fingerprint.empty());
	m_offline->setEnabled(ready);
}

void Na2Launcher::refresh()
{
	m_bios_file.clear();
	QString bios_name;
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
	boot(fmt::format("host={},delay={},rollback={},game={}", Host::GetBaseIntSettingValue(SECTION, "Port", DEFAULT_PORT),
		m_delay->currentData().toInt(), m_rollback->currentData().toInt(), m_fingerprint));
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
	boot(fmt::format("join={},delay={},rollback={},game={}", address, m_delay->currentData().toInt(),
		m_rollback->currentData().toInt(), m_fingerprint));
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

	Host::SetBaseStringSettingValue("Filenames", "BIOS", m_bios_file.c_str());
	Host::SetBaseStringSettingValue("Pad1", "Type", "DualShock2");
	Host::SetBaseStringSettingValue("Pad2", "Type", "DualShock2");
	// Another memory card on one side would change what the game does: none in a match.
	Host::SetBaseBoolSettingValue("MemoryCards", "Slot1_Enable", !online);
	Host::SetBaseBoolSettingValue("MemoryCards", "Slot2_Enable", false);
	Host::SetBaseBoolSettingValue("EmuCore", "EnableCheats", false);
	Host::SetBaseStringSettingValue("EmuCore/GS", "AspectRatio", "16:9");
	Host::SetBaseFloatSettingValue("EmuCore/GS", "upscale_multiplier", static_cast<float>(m_scale->currentData().toInt()));
	Host::SetBaseBoolSettingValue("UI", "StartFullscreen", m_fullscreen->isChecked());
	Host::SetBaseBoolSettingValue("UI", "RenderToSeparateWindow", true);
	Host::SetBaseBoolSettingValue("UI", "HideMainWindowWhenRunning", true);
	Host::CommitBaseSettingChanges();
	g_emu_thread->applySettings();

	Error error;
	if (online && !Netplay::SetLaunchOptions(m_ping->isChecked() ? netplay_spec + ",ping" : netplay_spec, &error))
	{
		QMessageBox::critical(this, windowTitle(), QString::fromStdString(error.GetDescription()));
		return false;
	}

	// Stays visible until the game runs. If the boot fails, the buttons come back.
	setBusy(true);
	QTimer::singleShot(15000, this, [this]() {
		if (!QtHost::IsVMValid() && isVisible())
			showAgain();
	});
	auto params = std::make_shared<VMBootParameters>();
	params->filename = m_game_path;
	params->fullscreen = m_fullscreen->isChecked();
	g_emu_thread->startVM(std::move(params));
	return true;
}

#include "moc_Na2Launcher.cpp"

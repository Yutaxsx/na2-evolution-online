// SPDX-FileCopyrightText: 2026 NA2 Evolution Online contributors
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include <QtCore/QString>
#include <QtWidgets/QWidget>

#include <atomic>
#include <memory>
#include <string>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;

// Start window of NA2 Evolution Online ([UI] RollbackLauncher = true, [Launcher] Game = NA2): host or join a
// match by IP address, or play offline. The game boots normally from the player's own disc image and BIOS; in
// a match both controllers are shared from the first frame, menus included.
//
// Nothing here talks to a server: no room list, no update check.
class Na2Launcher final : public QWidget
{
	Q_OBJECT

public:
	Na2Launcher();
	~Na2Launcher();

	/// True when the package is the one for this game.
	static bool IsEnabled();

protected:
	void closeEvent(QCloseEvent* event) override;

private:
	void onHost();
	void onJoin();
	void onBrowseBios();
	void onBrowseGame();
	void showAgain();
	void applyWindowSize();
	/// Finds the BIOS and the disc image and updates the status lines and buttons.
	void refresh();
	/// Fingerprint of the whole disc image (worker thread, remembered per file): both players need the same one.
	void startFingerprint();
	bool boot(const std::string& netplay_spec);
	void setBusy(bool busy);
	QString text(const char* pt, const char* en) const;

	bool m_portuguese = false;
	bool m_busy = false;
	QLabel* m_bios_status = nullptr;
	QLabel* m_game_status = nullptr;
	QLabel* m_code = nullptr;
	QComboBox* m_delay = nullptr;
	QComboBox* m_rollback = nullptr;
	QComboBox* m_scale = nullptr;
	QCheckBox* m_fullscreen = nullptr;
	QCheckBox* m_ping = nullptr;
	QLineEdit* m_address = nullptr;
	QPushButton* m_host = nullptr;
	QPushButton* m_join = nullptr;
	QPushButton* m_offline = nullptr;

	std::string m_bios_file;   // file name in the BIOS folder
	std::string m_game_path;   // full path of the disc image
	std::string m_fingerprint; // 16 hex digits, empty while unknown
	std::shared_ptr<std::atomic_bool> m_cancel_fingerprint;
};

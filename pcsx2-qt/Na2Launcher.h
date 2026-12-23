// SPDX-FileCopyrightText: 2026 NA2 Evolution Online contributors
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include "Na2Lobby.h"

#include <QtCore/QElapsedTimer>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtWidgets/QWidget>

#include <atomic>
#include <memory>
#include <string>
#include <vector>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QScrollArea;
class QTimer;
class QVBoxLayout;

// Start window of NA2 Evolution Online ([UI] RollbackLauncher = true, [Launcher] Game = NA2): open a room or
// enter one from the list, find a match, host or join one by IP address, or play offline. The game boots
// normally from the player's own disc image and BIOS; in a match both controllers are shared from the first
// frame, menus included.
//
// Rooms are kept by a meeting point (Na2Lobby, [Launcher] LobbyUrl) and seen by the players who have the
// same program, BIOS and disc image. Without that setting this window talks to no server at all; there is
// no update check either.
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
	void showEvent(QShowEvent* event) override;
	bool event(QEvent* event) override;

private:
	/// Where a match search stands.
	enum class Search
	{
		Idle,
		Preparing, // waiting for the public address of the socket (STUN)
		Asking, // asking the meeting point
		Hosting, // this player's room is open: it waits, in this window
		Booting, // found somebody: the game starts and connects
		Playing,
	};

	/// What the player asked for.
	enum class Intent
	{
		Quick, // "Find match": the oldest open room without a password, else a room of one's own
		Create, // a room of one's own, with a password if the player gave one
		Join, // a room chosen in the list
	};

	void onHost();
	void onJoin();
	void onSearch();
	void onCreateRoom();
	void onEnterRoom(Na2Lobby::Room room);
	/// Checks that a search can start, takes the name from its field and starts.
	void startSearch(Intent intent);
	void onBrowseBios();
	void onBrowseGame();
	/// The game has ended (or never started): decides what happens next and shows this window.
	void showAgain();
	void applyWindowSize();
	/// Finds the BIOS and the disc image and updates the status lines and buttons.
	void refresh();
	/// Fingerprint of the whole disc image (worker thread, remembered per file): both players need the same one.
	void startFingerprint();
	bool boot(const std::string& netplay_spec);
	void setBusy(bool busy);
	QString text(const char* pt, const char* en) const;

	/// What only players who can play together share (program, BIOS, disc image, room code), as a hash.
	std::string lobbyVersion() const;
	std::string lanAddress() const;
	void beginSearch();
	void cancelSearch(const QString& message = QString());
	void tick();
	void ask();
	/// Starts the host's heartbeats anew, the first one in `first_ms`.
	void startHeartbeat(int first_ms);
	void stopHeartbeat();
	void sendHeartbeat();
	/// When the next heartbeat goes out, by what the search is doing now. `took`: how long the last one took.
	void scheduleHeartbeat(qint64 took, bool failed);
	void bootFound(const std::string& spec);
	/// Watches a running online session: connected, failed, or the found player never came through.
	void monitor();
	void endSession();
	QString lobbyMessage(const QString& code) const;
	void updateSearchText();
	/// Asks for the room list (and the numbers of players) if the player is at this window and it is time.
	void pollRooms(bool now = false);
	void showRooms(const std::vector<Na2Lobby::Room>& rooms);
	/// Builds the rows of the list anew, or shows roomsNote() when there are none.
	void rebuildRooms();
	/// What an empty list says.
	QString roomsNote() const;
	void updateRoomAges();
	bool canEnterRooms() const;
	/// The player is at this window (it got the focus, the mouse came in).
	void noteActivity();

	bool m_portuguese = false;
	bool m_busy = false;
	QLabel* m_bios_status = nullptr;
	QLabel* m_game_status = nullptr;
	QLabel* m_code = nullptr;
	QLabel* m_search_status = nullptr;
	QComboBox* m_delay = nullptr;
	QComboBox* m_rollback = nullptr;
	QComboBox* m_scale = nullptr;
	QCheckBox* m_fullscreen = nullptr;
	QCheckBox* m_ping = nullptr;
	QLineEdit* m_address = nullptr;
	QLineEdit* m_room_name = nullptr;
	QLineEdit* m_room_pass = nullptr;
	QPushButton* m_search_button = nullptr;
	QPushButton* m_create_button = nullptr;
	QLabel* m_rooms_title = nullptr;
	QScrollArea* m_rooms_area = nullptr;
	QVBoxLayout* m_rooms_layout = nullptr;
	QPushButton* m_host = nullptr;
	QPushButton* m_join = nullptr;
	QPushButton* m_offline = nullptr;

	std::string m_bios_file; // file name in the BIOS folder
	std::string m_bios_description; // e.g. "USA v01.60(07/02/2002) Console"
	std::string m_game_path; // full path of the disc image
	std::string m_fingerprint; // 16 hex digits, empty while unknown
	std::shared_ptr<std::atomic_bool> m_cancel_fingerprint;

	// Match search.
	Na2Lobby* m_lobby = nullptr;
	QTimer* m_tick = nullptr; // 50 ms while the search socket is open
	QTimer* m_heartbeat = nullptr; // host: keeps the room, learns about the joiner (one shot, set after each answer)
	int m_heartbeat_chain = 0; // answers of an earlier chain of heartbeats set nothing
	int m_hold = Na2Lobby::MAX_HOLD; // seconds the server may hold a waiting host's heartbeat; 0 = ask every 2 s
	QTimer* m_monitor = nullptr; // while an online game runs
	QTimer* m_second = nullptr; // the room list: asks for it when it is time, counts on the waiting times shown
	Search m_search = Search::Idle;
	Intent m_intent = Intent::Quick;
	QString m_name; // of this player's room
	std::string m_pass; // Na2Lobby::PassHash of the room to open or to enter, or empty
	QString m_join_id; // Intent::Join: the room
	int m_generation = 0; // answers of an earlier search are ignored
	int m_port = 0; // local UDP port of the search socket
	bool m_symmetric = false;
	std::string m_search_ver;
	bool m_is_host = false;
	QString m_room_id;
	QString m_room_token;
	QStringList m_avoid; // hosts this player could not reach
	int m_join_failures = 0;
	int m_lobby_failures = 0;
	Na2Lobby::Counts m_counts;
	QString m_notice; // what happened last, shown in the status line
	QElapsedTimer m_search_clock;
	QElapsedTimer m_step_clock;
	QElapsedTimer m_boot_clock;
	QElapsedTimer m_activity_clock; // since the player last was at this window
	QElapsedTimer m_rooms_clock; // since the room list was last asked for
	QElapsedTimer m_rooms_age_clock; // since the list that is shown arrived

	// The room list.
	struct RoomRow
	{
		Na2Lobby::Room room;
		QLabel* age = nullptr;
		QPushButton* enter = nullptr;
	};
	std::vector<RoomRow> m_room_rows;
	std::vector<Na2Lobby::Room> m_rooms;
	QString m_rooms_error; // why the list could not be read, if so
	QString m_rooms_note_shown; // what the empty list says right now
	bool m_rooms_known = false; // a list has arrived
	bool m_rooms_due = false; // asked for at once, but the last request was a moment ago
	bool m_rooms_unsupported = false; // the server is of a version without rooms
	qint64 m_shown_seconds = 0;

	// The running game.
	bool m_session_online = false;
	bool m_was_connected = false;
	bool m_ended_by_launcher = false;
	QString m_end_reason;
};

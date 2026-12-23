// NA2 Evolution Online: meeting point for the match search and the room list (Cloudflare Worker with a D1
// database bound as DB).
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The match itself never goes through this server. A player opens a room and waits in it; another player
// takes it and gets the host's address to connect to (UDP, directly). The host learns the joiner's address
// with its heartbeat, so both games can open their routers towards each other (UDP hole punching).
//
//   POST action=quick      ver, ip, port, [lan], delay, rollback, [name], [hidden], [avoid]
//                          takes the oldest open room without a password, or opens one
//                          -> role "join": id, address, port, [lan], delay, rollback
//                          -> role "host": id, token, waiting, others, playing
//   POST action=create     ver, ip, port, [lan], delay, rollback, [name], [pass]
//                          always opens a room            -> role "host" as above
//   POST action=join       id, ver, ip, port, [lan], [pass]
//                          takes that room                -> role "join" as above
//   GET  action=list       ver          -> rooms: [{ id, name, locked, delay, rollback, age }], waiting, others, playing
//   POST action=heartbeat  id, token, [ip], [port], [lan], [wait]
//                          -> status, [guest_address, guest_port, guest_lan], rooms, waiting, others, playing
//                          wait: seconds (up to 25) the answer may be held back while nobody joined
//   POST action=reopen     id, token      the joiner never connected: wait again
//   POST action=close      id, token
//   GET  action=stats      [ver]          -> waiting, others, playing
//
// ver: 40 hex digits, a hash of program version, BIOS and disc image; only players with the same value see
// each other's rooms and meet. ip and port: the public address of the game's UDP socket as STUN servers see
// it (the HTTP request may arrive over IPv6, the game is IPv4 only). lan: the address inside the home
// network; it is passed on only to a player with the same public IP address. name: what the list shows for
// the room, up to 20 letters, digits and a few signs. pass: 40 hex digits, a hash the program makes from the
// room's password; a room that has one is listed as locked and taken only with the same value.
//
// A waiting host does not ask again and again: its heartbeat is held until a joiner comes or "wait" is over
// (long polling), which is what keeps the number of requests low. While it is held a space goes out every
// few seconds, so nothing on the way takes the silent connection for a dead one; the JSON follows at the end.
//
// Stored per room, until at most 5 min after the host's last heartbeat: those addresses, the settings, the
// name, the hash of the password and a hash of the host's token. Rate limits keep a hash of the client
// address for at most an hour. Nothing is logged. Every value from a client is checked against a fixed
// format; all queries use bound parameters. Addresses are given only to the two players of a room.

const PROTOCOL = 1;
const OPEN_TIMEOUT = 45; // seconds without heartbeat until a waiting room is gone
const PLAYING_TIMEOUT = 300; // same for a room in a match
const TOUCH_EVERY = 10; // a heartbeat that is not held writes to the database at most this often (seconds)
const MAX_WAIT = 25; // longest time a heartbeat is held (seconds)
const WAIT_STEP = 2500; // how often a held heartbeat looks at its room and sends its sign of life (ms)
const COUNTS_TTL = 15; // the numbers of waiting players are counted at most this often (seconds)
const LIST_TTL = 2; // the room list is read at most this often (seconds)
const MAX_ROOMS = 500;
const MAX_LISTED = 50;
// Requests per client address and window: [limit, seconds]. Opening or taking a room can reveal one address
// (and try one password).
const LIMITS = { quick: [40, 600] };

const RE_VER = /^[0-9a-f]{40}$/;
const RE_ID = /^[0-9a-f]{16}$/;
const RE_TOKEN = /^[0-9a-f]{64}$/;
const RE_IPV4 = /^(\d{1,3})\.(\d{1,3})\.(\d{1,3})\.(\d{1,3})$/;
// Shown to other players: letters and digits of any language, and inside the name a space and _ . - ! ?
const RE_NAME = /^[\p{L}\p{N}][\p{L}\p{N} _.\-!?]{0,19}$/u;

const SCHEMA = [
	`CREATE TABLE IF NOT EXISTS rooms2 (
		id TEXT PRIMARY KEY, token_hash TEXT NOT NULL, ver TEXT NOT NULL, hidden INTEGER NOT NULL,
		name TEXT, pass TEXT,
		host_ip TEXT NOT NULL, host_port INTEGER NOT NULL, host_lan TEXT,
		delay INTEGER NOT NULL, rollback INTEGER NOT NULL, status TEXT NOT NULL,
		guest_ip TEXT, guest_port INTEGER, guest_lan TEXT,
		created INTEGER NOT NULL, last_seen INTEGER NOT NULL)`,
	`CREATE TABLE IF NOT EXISTS limits (
		client TEXT NOT NULL, bucket TEXT NOT NULL, window_start INTEGER NOT NULL, hits INTEGER NOT NULL,
		PRIMARY KEY (client, bucket))`,
	// The table of the versions without names and passwords: its rows would never be cleaned up.
	"DROP TABLE IF EXISTS rooms",
];

let schemaReady = null;
let roomsCache = null; // { at, rows }: kept by this instance of the Worker only; no addresses in it

const HEADERS = {
	"Content-Type": "application/json; charset=utf-8",
	// no-transform: nothing on the way may collect (compress) the signs of life of a held answer.
	"Cache-Control": "no-store, no-transform",
	"X-Content-Type-Options": "nosniff",
	"Referrer-Policy": "no-referrer",
	"Content-Security-Policy": "default-src 'none'; frame-ancestors 'none'",
};

function reply(status, body) {
	return new Response(JSON.stringify({ ...body, protocol: PROTOCOL }), { status, headers: HEADERS });
}

const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

class Refusal extends Error {
	constructor(status, code, message) {
		super(message);
		this.status = status;
		this.code = code;
	}
}

function fail(status, code, message) {
	throw new Refusal(status, code, message);
}

function ipv4Parts(text) {
	const m = RE_IPV4.exec(text || "");
	if (!m) return null;
	const parts = m.slice(1).map(Number);
	// No leading zeros ("010" could be read as octal elsewhere), each part 0-255.
	if (parts.some((p, i) => p > 255 || String(p) !== m[i + 1])) return null;
	return parts;
}

/// Inside a home or carrier network (or this PC): never a public address.
function isPrivate([a, b]) {
	return a === 10 || a === 127 || (a === 172 && b >= 16 && b <= 31) || (a === 192 && b === 168) ||
		(a === 100 && b >= 64 && b <= 127) || (a === 169 && b === 254);
}

function isPublic(parts) {
	const [a, b, c] = parts;
	if (isPrivate(parts) || a === 0 || a >= 224) return false;
	// Documentation and benchmark ranges.
	if ((a === 192 && b === 0 && (c === 0 || c === 2)) || (a === 198 && (b === 18 || b === 19)) ||
		(a === 198 && b === 51 && c === 100) || (a === 203 && b === 0 && c === 113)) return false;
	return true;
}

function intParam(p, key, min, max, optional = false) {
	const text = p.get(key);
	if ((text === null || text === "") && optional) return null;
	if (!/^\d{1,5}$/.test(text || "")) fail(400, "bad", `invalid or missing value: ${key}`);
	const n = Number(text);
	if (n < min || n > max) fail(400, "bad", `value out of range: ${key}`);
	return n;
}

function textParam(p, key, re, optional = false) {
	const text = p.get(key);
	if ((text === null || text === "") && optional) return null;
	if (!re.test(text || "")) fail(400, "bad", `invalid or missing value: ${key}`);
	return text;
}

/// What the room list shows, or null. White space is tidied up; anything else that does not fit is refused,
/// because other players' programs get this text.
function nameParam(p) {
	const text = (p.get("name") || "").normalize("NFC").replace(/\s+/g, " ").trim();
	if (text === "") return null;
	if (!RE_NAME.test(text)) fail(400, "name", "invalid room name");
	return text;
}

/// The public IPv4 address the other player sends to: what the game's STUN query saw, or else where this
/// request came from (if that is IPv4).
function publicIp(p, request, env) {
	const allowPrivate = env.ALLOW_PRIVATE === "1"; // tests on one PC or a LAN only
	const parts = ipv4Parts(p.get("ip") || request.headers.get("CF-Connecting-IP") || "");
	if (!parts) fail(422, "ip", "no public IPv4 address known for the game");
	if (!isPublic(parts) && !(allowPrivate && isPrivate(parts))) fail(422, "ip", "the game needs a public IPv4 address");
	return parts.join(".");
}

/// "a.b.c.d:port" inside the player's network, or null. Anything else (a network that uses public addresses
/// inside, say) counts as none: the search still works, only not between two PCs of that network.
function lanParam(p) {
	const text = p.get("lan") || "";
	const colon = text.lastIndexOf(":");
	const parts = ipv4Parts(text.slice(0, Math.max(colon, 0)));
	const port = Number(text.slice(colon + 1));
	if (colon < 0 || !parts || !isPrivate(parts) || !/^\d{1,5}$/.test(text.slice(colon + 1)) || port < 1024 || port > 65535) return null;
	return `${parts.join(".")}:${port}`;
}

async function sha256(text) {
	const digest = await crypto.subtle.digest("SHA-256", new TextEncoder().encode(text));
	return [...new Uint8Array(digest)].map((b) => b.toString(16).padStart(2, "0")).join("");
}

function randomHex(bytes) {
	return [...crypto.getRandomValues(new Uint8Array(bytes))].map((b) => b.toString(16).padStart(2, "0")).join("");
}

async function rateLimit(env, request, bucket, now) {
	const [limit, window] = LIMITS[bucket];
	// The key changes every day, so entries cannot be linked across days.
	const day = new Date(now * 1000).toISOString().slice(0, 10);
	const client = await sha256(`${env.SALT || "na2"}|${day}|${request.headers.get("CF-Connecting-IP") || "local"}`);
	const row = await env.DB.prepare(
		`INSERT INTO limits (client, bucket, window_start, hits) VALUES (?1, ?2, ?3, 1)
		 ON CONFLICT (client, bucket) DO UPDATE SET
			hits = CASE WHEN window_start > ?3 - ?4 THEN hits + 1 ELSE 1 END,
			window_start = CASE WHEN window_start > ?3 - ?4 THEN window_start ELSE ?3 END
		 RETURNING hits`
	).bind(client, bucket, now, window).first();
	if (row && row.hits > limit) fail(429, "rate", "too many requests, try again later");
}

async function cleanup(env, now) {
	await env.DB.batch([
		env.DB.prepare("DELETE FROM rooms2 WHERE (status = 'open' AND last_seen < ?1) OR last_seen < ?2").bind(now - OPEN_TIMEOUT, now - PLAYING_TIMEOUT),
		env.DB.prepare("DELETE FROM limits WHERE window_start < ?1").bind(now - 3600),
	]);
}

/// The rooms that are alive, without addresses: what counting and listing read. The whole table is read for
/// it, so the result is shared for a few seconds (`maxAge`).
async function liveRooms(env, now, maxAge) {
	if (env.COUNTS_TTL !== undefined) maxAge = Math.min(maxAge, Number(env.COUNTS_TTL) || 0); // tests: always fresh
	if (!roomsCache || now < roomsCache.at || now - roomsCache.at >= maxAge) {
		const result = await env.DB.prepare(
			`SELECT id, ver, hidden, status, name, pass IS NOT NULL AS locked, delay, rollback, created FROM rooms2
			 WHERE (status = 'open' AND last_seen >= ?1) OR (status = 'playing' AND last_seen >= ?2)
			 ORDER BY created, id LIMIT ${MAX_ROOMS}`
		).bind(now - OPEN_TIMEOUT, now - PLAYING_TIMEOUT).all();
		roomsCache = { at: now, rows: result.results };
	}
	return roomsCache.rows;
}

/// waiting: open rooms of the same version; others: of another one (not the hidden ones); playing: matches.
async function counts(env, ver, now, maxAge = COUNTS_TTL) {
	let waiting = 0, others = 0, playing = 0;
	for (const row of await liveRooms(env, now, maxAge)) {
		if (row.status === "playing") playing++;
		else if (row.ver === (ver || "")) waiting++;
		else if (!row.hidden) others++;
	}
	return { waiting, others, playing };
}

/// The open rooms a player with this version can take, oldest first. `except`: the asking host's own room.
async function listRooms(env, ver, now, maxAge, except) {
	const rooms = [];
	for (const row of await liveRooms(env, now, maxAge)) {
		if (row.status !== "open" || row.ver !== ver || row.hidden || row.id === except) continue;
		rooms.push({ id: row.id, name: row.name || "", locked: !!row.locked, delay: row.delay, rollback: row.rollback,
			age: Math.max(now - row.created, 0) });
		if (rooms.length >= MAX_LISTED) break;
	}
	return rooms;
}

async function ownedRoom(env, p) {
	const id = textParam(p, "id", RE_ID);
	const token = textParam(p, "token", RE_TOKEN);
	const room = await env.DB.prepare("SELECT * FROM rooms2 WHERE id = ?1").bind(id).first();
	if (!room || room.token_hash !== (await sha256(token))) fail(404, "gone", "room not found");
	return room;
}

function joinReply(taken, ip) {
	const body = { ok: true, role: "join", id: taken.id, address: taken.host_ip, port: taken.host_port,
		delay: taken.delay, rollback: taken.rollback };
	// Same public address: same home network (or the same PC), where the public address often does not
	// work from the inside. Only then each side learns the other's address in that network.
	if (taken.host_ip === ip && taken.host_lan) body.lan = taken.host_lan;
	return reply(200, body);
}

/// What every player who opens or takes a room tells about its game.
function playerParams(p, request, env) {
	return { ver: textParam(p, "ver", RE_VER), ip: publicIp(p, request, env), port: intParam(p, "port", 1024, 65535), lan: lanParam(p) };
}

/// quick: takes the oldest open room without a password, or opens one. create: always opens one.
async function openRoom(env, request, p, now, always) {
	const { ver, ip, port, lan } = playerParams(p, request, env);
	const delay = intParam(p, "delay", 0, 8);
	const rollback = intParam(p, "rollback", 1, 8);
	const name = nameParam(p);
	const pass = always ? textParam(p, "pass", RE_VER, true) : null;
	const hidden = always ? 0 : intParam(p, "hidden", 0, 1, true) || 0;
	// Rooms this player could not reach before (their ids), so the search does not end there again.
	const avoid = (p.get("avoid") || "").split(",").filter((id) => RE_ID.test(id)).slice(0, 8);
	while (avoid.length < 8) avoid.push("");
	await rateLimit(env, request, "quick", now);
	await cleanup(env, now);

	const candidates = `ver = ?1 AND status = 'open' AND pass IS NULL AND last_seen >= ?2 AND NOT (host_ip = ?3 AND host_port = ?4)
		AND id NOT IN (?5, ?6, ?7, ?8, ?9, ?10, ?11, ?12)`;
	const who = [ver, now - OPEN_TIMEOUT, ip, port, ...avoid];
	for (let attempt = 0; attempt < 8; attempt++) {
		if (!always) {
			// One statement: two players who search at the same moment cannot both take the room.
			const taken = await env.DB.prepare(
				`UPDATE rooms2 SET status = 'playing', guest_ip = ?3, guest_port = ?4, guest_lan = ?13, last_seen = ?14
				 WHERE status = 'open' AND id = (SELECT id FROM rooms2 WHERE ${candidates} ORDER BY created, id LIMIT 1)
				 RETURNING id, host_ip, host_port, host_lan, delay, rollback`
			).bind(...who, lan, now).first();
			if (taken) return joinReply(taken, ip);
		}
		// Nobody waits (or a room of one's own was asked for): become the host. Again one statement, so two
		// players who search at the same moment do not both end up waiting in their own room. An older room
		// of this same socket is replaced.
		const id = randomHex(8);
		const token = randomHex(32);
		const created = await env.DB.batch([
			env.DB.prepare("DELETE FROM rooms2 WHERE host_ip = ?1 AND host_port = ?2").bind(ip, port),
			env.DB.prepare(
				`INSERT INTO rooms2 (id, token_hash, ver, hidden, name, pass, host_ip, host_port, host_lan, delay, rollback, status, created, last_seen)
				 SELECT ?15, ?16, ?1, ?17, ?20, ?21, ?3, ?4, ?13, ?18, ?19, 'open', ?14, ?14
				 WHERE (?22 = 1 OR NOT EXISTS (SELECT 1 FROM rooms2 WHERE ${candidates}))
				   AND (SELECT COUNT(*) FROM rooms2) < ${MAX_ROOMS}`
			).bind(...who, lan, now, id, await sha256(token), hidden, delay, rollback, name, pass, always ? 1 : 0),
		]);
		if (created[1].meta.changes === 1) {
			roomsCache = null; // the next list shows this room
			return reply(200, { ok: true, role: "host", id, token, ...(await counts(env, ver, now)) });
		}
		if (always) break; // only a full server refuses a new room
	}
	fail(503, "busy", "the lobby is busy, try again");
}

/// Takes the room the player chose in the list.
async function join(env, request, p, now) {
	const id = textParam(p, "id", RE_ID);
	const { ver, ip, port, lan } = playerParams(p, request, env);
	const pass = textParam(p, "pass", RE_VER, true);
	await rateLimit(env, request, "quick", now);
	await cleanup(env, now);
	const room = await env.DB.prepare("SELECT ver, status, pass, host_ip, host_port, last_seen FROM rooms2 WHERE id = ?1").bind(id).first();
	if (!room || room.ver !== ver || room.status !== "open" || room.last_seen < now - OPEN_TIMEOUT) fail(404, "gone", "this room is not open any more");
	if (room.host_ip === ip && room.host_port === port) fail(400, "bad", "this is the player's own room");
	if (room.pass && room.pass !== pass) fail(403, "pass", "wrong password");
	// One statement again: of two players who choose the room at the same moment only one gets it.
	const taken = await env.DB.prepare(
		`UPDATE rooms2 SET status = 'playing', guest_ip = ?2, guest_port = ?3, guest_lan = ?4, last_seen = ?5
		 WHERE id = ?1 AND status = 'open' AND ver = ?6 AND (pass IS NULL OR pass = ?7)
		 RETURNING id, host_ip, host_port, host_lan, delay, rollback`
	).bind(id, ip, port, lan, now, ver, pass).first();
	if (!taken) fail(404, "gone", "this room is not open any more");
	roomsCache = null;
	return joinReply(taken, ip);
}

async function heartbeatBody(env, room, ip, now) {
	const body = { ok: true, status: room.status, ...(await counts(env, room.ver, now)) };
	// The other rooms a waiting host could take instead of waiting (as old as the numbers above).
	if (room.status === "open") body.rooms = await listRooms(env, room.ver, now, COUNTS_TTL, room.id);
	if (room.status === "playing" && room.guest_ip) {
		body.guest_address = room.guest_ip;
		body.guest_port = room.guest_port;
		if (room.guest_ip === ip && room.guest_lan) body.guest_lan = room.guest_lan;
	}
	return body;
}

async function heartbeat(env, request, p, now, ctx) {
	let room = await ownedRoom(env, p);
	const wait = intParam(p, "wait", 0, MAX_WAIT, true) || 0;
	// The game's socket may get another public address while it waits (the router's choice): only what the
	// game itself reports counts here, never where this request came from.
	const ip = p.get("ip") ? publicIp(p, request, env) : room.host_ip;
	const port = intParam(p, "port", 1024, 65535, true) || room.host_port;
	const lan = lanParam(p) || room.host_lan;
	const held = wait > 0 && room.status === "open";
	// Mostly reads: the database is only written when the address changed, the last write is old, or the
	// answer is held (then this is the room's only sign of life until the next heartbeat).
	if (held || ip !== room.host_ip || port !== room.host_port || lan !== room.host_lan || room.last_seen <= now - TOUCH_EVERY) {
		await env.DB.prepare("UPDATE rooms2 SET last_seen = ?1, host_ip = ?2, host_port = ?3, host_lan = ?4 WHERE id = ?5")
			.bind(now, ip, port, lan, room.id).run();
	}
	if (!held) return reply(200, await heartbeatBody(env, room, ip, now));

	// Held: the answer starts now and ends when somebody took the room, the room is gone, or the time is
	// over. Always status 200; a refusal is in the JSON, as everywhere.
	const { readable, writable } = new TransformStream();
	const writer = writable.getWriter();
	const encoder = new TextEncoder();
	const work = (async () => {
		let body;
		try {
			const end = Date.now() + wait * 1000;
			while (room.status === "open" && Date.now() < end) {
				// White space before a JSON value is allowed. If the host is gone this fails and the work ends.
				await writer.write(encoder.encode(" "));
				await sleep(Math.max(Math.min(WAIT_STEP, end - Date.now()), 0));
				const fresh = await env.DB.prepare("SELECT status, guest_ip, guest_port, guest_lan FROM rooms2 WHERE id = ?1")
					.bind(room.id).first();
				if (!fresh) {
					body = { ok: false, code: "gone", error: "room not found" };
					break;
				}
				room = { ...room, ...fresh };
			}
			if (!body) body = await heartbeatBody(env, room, ip, Math.floor(Date.now() / 1000));
		} catch (e) {
			body = { ok: false, code: "server", error: "server error" };
		}
		try {
			await writer.write(encoder.encode(JSON.stringify({ ...body, protocol: PROTOCOL })));
			await writer.close();
		} catch (e) {
			// The host closed the connection: nothing to tell anybody.
		}
	})();
	ctx.waitUntil(work);
	return new Response(readable, { status: 200, headers: HEADERS });
}

async function handle(request, env, ctx) {
	const url = new URL(request.url);
	if (!env.DB) fail(500, "config", "server not configured: bind a D1 database as DB");
	if (!schemaReady) schemaReady = env.DB.batch(SCHEMA.map((sql) => env.DB.prepare(sql))).catch((e) => { schemaReady = null; throw e; });
	await schemaReady;
	const now = Math.floor(Date.now() / 1000);

	if (request.method === "GET") {
		const action = url.searchParams.get("action");
		if (action === "list") {
			const ver = textParam(url.searchParams, "ver", RE_VER);
			return reply(200, { ok: true, rooms: await listRooms(env, ver, now, LIST_TTL), ...(await counts(env, ver, now, LIST_TTL)) });
		}
		if (action !== null && action !== "stats") fail(400, "bad", "unknown action");
		const ver = textParam(url.searchParams, "ver", RE_VER, true);
		// "rooms": this server knows named rooms and the room list.
		return reply(200, { ok: true, service: "NA2 Evolution Online lobby", rooms: true, ...(await counts(env, ver, now)) });
	}
	if (request.method !== "POST") fail(405, "bad", "wrong method");
	const text = await request.text();
	if (text.length > 2000) fail(413, "bad", "request too large");
	const p = new URLSearchParams(text);
	switch (p.get("action")) {
		case "quick":
			return openRoom(env, request, p, now, false);
		case "create":
			return openRoom(env, request, p, now, true);
		case "join":
			return join(env, request, p, now);
		case "heartbeat":
			return heartbeat(env, request, p, now, ctx);
		case "reopen": {
			// The host's game saw no connection from the joiner: wait for the next player.
			const room = await ownedRoom(env, p);
			await env.DB.prepare(
				"UPDATE rooms2 SET status = 'open', guest_ip = NULL, guest_port = NULL, guest_lan = NULL, last_seen = ?1 WHERE id = ?2"
			).bind(now, room.id).run();
			roomsCache = null;
			return reply(200, { ok: true });
		}
		case "close": {
			const room = await ownedRoom(env, p);
			await env.DB.prepare("DELETE FROM rooms2 WHERE id = ?1").bind(room.id).run();
			roomsCache = null;
			return reply(200, { ok: true });
		}
		default:
			fail(400, "bad", "unknown action");
	}
}

export default {
	async fetch(request, env, ctx) {
		try {
			return await handle(request, env, ctx);
		} catch (e) {
			if (e instanceof Refusal) return reply(e.status, { ok: false, code: e.code, error: e.message });
			// No details in the reply: they can name tables or internals.
			return reply(500, { ok: false, code: "server", error: "server error" });
		}
	},
};

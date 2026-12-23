// Checks a running lobby: node test.mjs [url]   (default http://127.0.0.1:8787, started with
// "wrangler dev --var ALLOW_PRIVATE:1 --var COUNTS_TTL:0"). Uses its own game version values, so it does
// not meet real players.
// SPDX-License-Identifier: GPL-3.0-or-later
import { randomBytes } from "node:crypto";

const url = process.argv[2] || "http://127.0.0.1:8787";
let failed = 0;
const check = (ok, what) => { if (!ok) failed++; console.log(`${ok ? "ok  " : "FAIL"} ${what}`); };
const ver = () => randomBytes(20).toString("hex");
// Local test servers take the client address from this header, so every run counts as a new client for
// the rate limits (a real Cloudflare Worker always gets the true address).
const newClient = () => `10.${randomBytes(1)[0]}.${randomBytes(1)[0]}.${randomBytes(1)[0]}`;
let client = newClient();
const post = async (form) => {
	const r = await fetch(url, { method: "POST", headers: { "Content-Type": "application/x-www-form-urlencoded", "CF-Connecting-IP": client }, body: new URLSearchParams(form) });
	return { status: r.status, ...(await r.json()) };
};
const quick = (v, ip, port, more = {}) => post({ action: "quick", ver: v, ip, port, delay: 2, rollback: 7, ...more });

// Two players with different public addresses.
let v = ver();
const a = await quick(v, "8.8.4.4", 7000, { lan: "192.168.0.10:7000" });
check(a.ok && a.role === "host" && /^[0-9a-f]{16}$/.test(a.id) && /^[0-9a-f]{64}$/.test(a.token), "first player becomes the host");
check(a.waiting === 1 && a.others >= 0 && a.playing >= 0, "and is told how many players wait and play");
let hb = await post({ action: "heartbeat", id: a.id, token: a.token });
check(hb.ok && hb.status === "open" && hb.waiting === 1 && !hb.guest_address, "heartbeat: still waiting, one player waits");
const other = await post({ action: "heartbeat", id: a.id, token: "0".repeat(64) });
check(!other.ok && other.status === 404, "heartbeat with a wrong token is refused");
const b = await quick(v, "1.1.1.1", 40123, { lan: "192.168.0.10:7001", delay: 0, rollback: 1 });
if (!(b.ok && b.role === "join" && b.address === "8.8.4.4" && b.port === 7000 && b.delay === 2 && b.rollback === 7 && b.id === a.id)) console.log(a, b);
check(b.ok && b.role === "join" && b.address === "8.8.4.4" && b.port === 7000 && b.delay === 2 && b.rollback === 7 && b.id === a.id,
	"second player joins and gets the host's address and settings");
check(b.lan === undefined, "other public address: no home network address is passed on");
hb = await post({ action: "heartbeat", id: a.id, token: a.token, ip: "8.8.4.4", port: 7000 });
check(hb.status === "playing" && hb.guest_address === "1.1.1.1" && hb.guest_port === 40123 && hb.guest_lan === undefined && hb.waiting === 0,
	"host's heartbeat tells where the joiner comes from");
const c = await quick(v, "9.9.9.9", 7000);
check(c.role === "host", "a third player does not get the taken room");
await post({ action: "close", id: c.id, token: c.token });
check((await post({ action: "reopen", id: a.id, token: a.token })).ok, "reopen");
hb = await post({ action: "heartbeat", id: a.id, token: a.token });
check(hb.status === "open" && !hb.guest_address, "after reopen the room waits again");
const d = await quick(v, "1.1.1.1", 40123, { avoid: a.id });
check(d.role === "host", "a player who avoids the room becomes a host instead");
await post({ action: "close", id: d.id, token: d.token });
await post({ action: "close", id: a.id, token: a.token });
check((await post({ action: "heartbeat", id: a.id, token: a.token })).status === 404, "closed room is gone");

// Same public address (same home network or same PC).
v = ver();
const e = await quick(v, "8.8.4.4", 7000, { lan: "192.168.0.10:7000" });
const f = await quick(v, "8.8.4.4", 7001, { lan: "192.168.0.11:7001" });
check(f.role === "join" && f.lan === "192.168.0.10:7000", "same public address: the joiner gets the host's home network address");
hb = await post({ action: "heartbeat", id: e.id, token: e.token });
check(hb.guest_lan === "192.168.0.11:7001", "and the host the joiner's");
await post({ action: "close", id: e.id, token: e.token });

// A new search from the same socket replaces its old room instead of joining it.
v = ver();
const g1 = await quick(v, "8.8.4.4", 7000);
const g2 = await quick(v, "8.8.4.4", 7000);
check(g2.role === "host" && g2.id !== g1.id && (await post({ action: "heartbeat", id: g1.id, token: g1.token })).status === 404,
	"searching again from the same socket replaces the old room");
await post({ action: "close", id: g2.id, token: g2.token });

// Other versions do not meet; hidden rooms are not counted for others.
const v1 = ver(), v2 = ver(), v3 = ver();
const h1 = await quick(v1, "8.8.4.4", 7000);
const h2 = await quick(v2, "1.1.1.1", 7000);
const h3 = await quick(v3, "9.9.9.9", 7000, { hidden: 1 });
check(h1.role === "host" && h2.role === "host" && h3.role === "host", "different versions do not meet");
const stats = await (await fetch(`${url}/?action=stats&ver=${v1}`)).json();
check(stats.waiting === 1 && stats.others >= 1, "stats: waiting with my version and with others");
const statsHidden = await (await fetch(`${url}/?action=stats&ver=${v3}`)).json();
check(statsHidden.waiting === 1 && statsHidden.others === stats.others + 1 - 0, "hidden rooms are not counted for other versions");
for (const r of [h1, h2, h3]) await post({ action: "close", id: r.id, token: r.token });

// Refused values.
check((await quick(ver(), "203.0.113.5", 7000)).status === 422, "documentation address refused");
check((await quick(ver(), "256.1.1.1", 7000)).status === 422, "invalid address refused");
check((await quick("xyz", "8.8.4.4", 7000)).status === 400, "invalid version refused");
check((await quick(ver(), "8.8.4.4", 80)).status === 400, "low port refused");
v = ver();
const pub1 = await quick(v, "8.8.4.4", 7000, { lan: "8.8.8.8:7000" });
const pub2 = await quick(v, "8.8.4.4", 7001, { lan: "192.168.0.11:7001" });
check(pub1.role === "host" && pub2.role === "join" && pub2.lan === undefined, "a public address given as home network address is ignored");
await post({ action: "close", id: pub1.id, token: pub1.token });
check((await post({ action: "nope" })).status === 400, "unknown action refused");
check((await fetch(url, { method: "PUT" })).status === 405, "wrong method refused");

// Rooms with a name: opened, listed, taken by choice.
client = newClient();
const list = async (version) => (await fetch(`${url}/?action=list&ver=${version}`)).json();
const create = (version, ip, port, more = {}) => post({ action: "create", ver: version, ip, port, delay: 2, rollback: 7, ...more });
const join = (version, id, ip, port, more = {}) => post({ action: "join", ver: version, id, ip, port, ...more });
const passA = "a".repeat(40), passB = "b".repeat(40);
v = ver();
const r1 = await create(v, "8.8.4.4", 7000, { delay: 3, rollback: 5, name: "  Sala   de Teste " });
check(r1.ok && r1.role === "host" && /^[0-9a-f]{64}$/.test(r1.token), "create: opens a room");
let l = await list(v);
check(l.ok && l.rooms.length === 1 && l.rooms[0].id === r1.id && l.rooms[0].name === "Sala de Teste" && l.rooms[0].locked === false &&
	l.rooms[0].delay === 3 && l.rooms[0].rollback === 5 && l.rooms[0].age >= 0 && l.rooms[0].age < 5 && l.waiting === 1,
	"list: shows the room with its tidied name and its settings");
check(!JSON.stringify(l).includes("8.8.4.4") && Object.keys(l.rooms[0]).sort().join() === "age,delay,id,locked,name,rollback", "list: no addresses, nothing else");
const r2 = await create(v, "9.9.9.9", 7000, { name: "Sala 2", pass: passA });
l = await list(v);
check(r2.role === "host" && l.rooms.length === 2 && l.rooms.find((r) => r.id === r2.id).locked === true && l.waiting === 2,
	"create: always a room of its own; one with a password is listed as locked");
check((await list(ver())).rooms.length === 0, "list: another version sees none of them");
const q1 = await quick(v, "1.1.1.1", 40000);
check(q1.role === "join" && q1.id === r1.id && q1.delay === 3 && q1.rollback === 5, "quick: takes the oldest room without a password");
l = await list(v);
check(l.rooms.length === 1 && l.rooms[0].id === r2.id && l.playing >= 1, "list: a taken room is not listed any more");
const q2 = await quick(v, "1.1.1.2", 40000, { name: "Zé" });
check(q2.role === "host", "quick: never takes a room with a password");
l = await list(v);
check(l.rooms.some((r) => r.id === q2.id && r.name === "Zé" && !r.locked), "quick: the room it opens is listed with its name");
const qh = await quick(ver(), "1.1.1.9", 40000, { hidden: 1 });
check(qh.role === "host" && (await post({ action: "close", id: qh.id, token: qh.token })).ok, "quick: hidden rooms of older programs still work");
let j = await join(v, r2.id, "1.1.1.3", 40000);
check(j.status === 403 && j.code === "pass", "join: a locked room is refused without the password");
j = await join(v, r2.id, "1.1.1.3", 40000, { pass: passB });
check(j.status === 403 && j.code === "pass", "join: and with a wrong one");
j = await join(ver(), r2.id, "1.1.1.3", 40000, { pass: passA });
check(j.status === 404 && j.code === "gone", "join: another version cannot take the room");
j = await join(v, r2.id, "9.9.9.9", 7000, { pass: passA });
check(j.status === 400, "join: not the player's own room");
j = await join(v, r2.id, "9.9.9.9", 40001, { pass: passA, lan: "192.168.0.5:40001" });
check(j.ok && j.role === "join" && j.id === r2.id && j.address === "9.9.9.9" && j.port === 7000 && j.delay === 2 && j.rollback === 7,
	"join: with the password the player gets the host's address and settings");
hb = await post({ action: "heartbeat", id: r2.id, token: r2.token });
check(hb.status === "playing" && hb.guest_address === "9.9.9.9" && hb.guest_port === 40001 && hb.rooms === undefined, "join: the host learns where the joiner comes from");
j = await join(v, r2.id, "1.1.1.4", 40000, { pass: passA });
check(j.status === 404 && j.code === "gone", "join: a room in a match is gone");
const four = await Promise.all([1, 2, 3, 4].map((i) => join(v, q2.id, `2.2.2.${i}`, 40000)));
check(four.filter((r) => r.ok).length === 1 && four.filter((r) => r.code === "gone").length === 3, "join: of four players at the same moment one gets the room");
const m1 = await create(v, "3.3.3.1", 7000, { name: "A" });
const m2 = await create(v, "3.3.3.2", 7000, { name: "B", pass: passB });
hb = await post({ action: "heartbeat", id: m1.id, token: m1.token });
check(hb.rooms.length === 1 && hb.rooms[0].id === m2.id && hb.rooms[0].name === "B" && hb.rooms[0].locked, "heartbeat: a waiting host sees the other open rooms, not its own");
const m3 = await create(v, "3.3.3.1", 7000, { name: "A again" });
l = await list(v);
check(m3.role === "host" && l.rooms.filter((r) => r.name.startsWith("A")).length === 1 && l.rooms.some((r) => r.id === m3.id), "create: a new room from the same socket replaces the old one");
for (const r of [m2, m3, r1, r2, q2]) await post({ action: "close", id: r.id, token: r.token });
check((await list(v)).rooms.length === 0, "list: closed rooms are gone");
v = ver();
client = newClient();
let n = 0;
for (const [name, shown] of [["<b>x</b>", null], ["a".repeat(21), null], ["x\u0000y", null], ["_x", null], ["a/b", null], ["Ana_Luíza-2.0!?", "Ana_Luíza-2.0!?"],
	["日本語のへや", "日本語のへや"], ["a".repeat(20), "a".repeat(20)], ["   ", ""], ["x\ty", "x y"]]) {
	const r = await create(v, "4.4.4.4", 7100 + n++, { name });
	const row = r.ok ? (await list(v)).rooms.find((x) => x.id === r.id) : null;
	check(shown === null ? r.status === 400 && r.code === "name" : r.ok && row && row.name === shown, `name ${JSON.stringify(name)}: ${shown === null ? "refused" : "listed as " + JSON.stringify(shown)}`);
	if (r.ok) await post({ action: "close", id: r.id, token: r.token });
}
check((await create(v, "4.4.4.4", 7000, { pass: "secret" })).status === 400, "create: a password that is not in the program's form is refused");
const status = await (await fetch(url)).json();
check(status.ok && status.rooms === true, "the server says that it knows rooms");

// A waiting host's heartbeat is held instead of being repeated (long polling).
client = newClient();
const held = async (form) => {
	const start = Date.now();
	const r = await fetch(url, { method: "POST", headers: { "Content-Type": "application/x-www-form-urlencoded", "CF-Connecting-IP": client }, body: new URLSearchParams(form) });
	const reader = r.body.getReader();
	let text = "", first = -1;
	for (;;) {
		const { done, value } = await reader.read();
		if (done) break;
		if (first < 0) first = Date.now() - start;
		text += new TextDecoder().decode(value);
	}
	return { http: r.status, first, took: Date.now() - start, text, json: JSON.parse(text) };
};
v = ver();
const w = await quick(v, "8.8.4.4", 7000);
let t = await held({ action: "heartbeat", id: w.id, token: w.token, wait: 4 });
check(t.http === 200 && t.json.ok && t.json.status === "open" && t.took >= 3500 && t.took < 6500,
	`held heartbeat: nobody came, answered when the time was over (${t.took} ms)`);
check(t.first >= 0 && t.first < 1500 && /^ +\{/.test(t.text), `held heartbeat: a sign of life goes out at once (${t.first} ms) and now and then`);
let joined = 0;
const waking = held({ action: "heartbeat", id: w.id, token: w.token, wait: 25 });
await new Promise((r) => setTimeout(r, 1000));
const w2 = await quick(v, "1.1.1.1", 40123);
joined = Date.now();
t = await waking;
check(w2.role === "join" && t.json.status === "playing" && t.json.guest_address === "1.1.1.1" && t.json.guest_port === 40123 &&
	Date.now() - joined < 4000, `held heartbeat: answered ${Date.now() - joined} ms after a player joined, with that player's address`);
t = await held({ action: "heartbeat", id: w.id, token: w.token, wait: 25 });
check(t.json.status === "playing" && t.took < 1500, "a room in a match is never held");
await post({ action: "reopen", id: w.id, token: w.token });
const closing = held({ action: "heartbeat", id: w.id, token: w.token, wait: 25 });
await new Promise((r) => setTimeout(r, 1000));
await post({ action: "close", id: w.id, token: w.token });
const closedAt = Date.now();
t = await closing;
check(t.json.ok === false && t.json.code === "gone" && Date.now() - closedAt < 4000, `held heartbeat: ends ${Date.now() - closedAt} ms after the room was closed`);
const w3 = await quick(v, "8.8.4.4", 7000);
check((await post({ action: "heartbeat", id: w3.id, token: w3.token, wait: 26 })).status === 400, "a wait that is too long is refused");
// A client that leaves in the middle (program closed, connection lost) must not keep the server busy or break it.
const gone = new AbortController();
const left = fetch(url, { method: "POST", signal: gone.signal, headers: { "Content-Type": "application/x-www-form-urlencoded", "CF-Connecting-IP": client },
	body: new URLSearchParams({ action: "heartbeat", id: w3.id, token: w3.token, wait: 25 }) }).then((r) => r.text()).catch(() => "aborted");
await new Promise((r) => setTimeout(r, 1200));
gone.abort();
check((await left) === "aborted" && (await post({ action: "heartbeat", id: w3.id, token: w3.token })).status === "open",
	"a held heartbeat whose client left does no harm");
await post({ action: "close", id: w3.id, token: w3.token });

// Many players at the same moment: everybody ends up in a pair, nobody twice.
client = newClient();
v = ver();
const many = await Promise.all(Array.from({ length: 12 }, (_, i) => quick(v, `8.8.${i}.1`, 7000 + i)));
const hosts = many.filter((r) => r.role === "host"), joins = many.filter((r) => r.role === "join");
const joinedIds = joins.map((r) => r.id);
if (!many.every((r) => r.ok)) console.log(many.filter((r) => !r.ok));
check(many.every((r) => r.ok) && hosts.length === 6 && joins.length === 6 && new Set(joinedIds).size === 6 &&
	joinedIds.every((id) => hosts.some((h) => h.id === id)), `12 players at once: ${hosts.length} hosts, ${joins.length} joiners, each room taken once`);
for (const r of hosts) await post({ action: "close", id: r.id, token: r.token });

// Rate limit: a client that keeps asking is stopped (each answer can reveal one waiting player's address).
client = newClient();
v = ver();
let limited = -1;
for (let i = 0; i < 60 && limited < 0; i++) {
	const r = await quick(v, "8.8.4.4", 7000);
	if (r.status === 429) limited = i;
	else await post({ action: "close", id: r.id, token: r.token });
}
check(limited === 40, `rate limit after 40 searches in ten minutes (stopped at ${limited})`);

console.log(failed ? `${failed} check(s) FAILED` : "all checks passed");
process.exit(failed ? 1 : 0);

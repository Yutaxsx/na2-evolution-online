// Checks a running lobby: node test.mjs [url]   (default http://127.0.0.1:8787, started with
// "wrangler dev --var ALLOW_PRIVATE:1"). Uses its own game version values, so it does not meet real players.
// SPDX-License-Identifier: GPL-3.0-or-later
import { randomBytes } from "node:crypto";

const url = process.argv[2] || "http://127.0.0.1:8787";
let failed = 0;
const check = (ok, what) => { if (!ok) failed++; console.log(`${ok ? "ok  " : "FAIL"} ${what}`); };
const ver = () => randomBytes(20).toString("hex");
// Local test servers take the client address from this header, so every run counts as a new client for
// the rate limits (a real Cloudflare Worker always gets the true address).
let client = `10.${randomBytes(1)[0]}.${randomBytes(1)[0]}.${randomBytes(1)[0]}`;
const post = async (form) => {
	const r = await fetch(url, { method: "POST", headers: { "Content-Type": "application/x-www-form-urlencoded", "CF-Connecting-IP": client }, body: new URLSearchParams(form) });
	return { status: r.status, ...(await r.json()) };
};
const quick = (v, ip, port, more = {}) => post({ action: "quick", ver: v, ip, port, delay: 2, rollback: 7, ...more });

// Two players with different public addresses.
let v = ver();
const a = await quick(v, "8.8.4.4", 7000, { lan: "192.168.0.10:7000" });
check(a.ok && a.role === "host" && /^[0-9a-f]{16}$/.test(a.id) && /^[0-9a-f]{64}$/.test(a.token), "first player becomes the host");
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

// Many players at the same moment: everybody ends up in a pair, nobody twice.
v = ver();
const many = await Promise.all(Array.from({ length: 12 }, (_, i) => quick(v, `8.8.${i}.1`, 7000 + i)));
const hosts = many.filter((r) => r.role === "host"), joins = many.filter((r) => r.role === "join");
const joinedIds = joins.map((r) => r.id);
if (!many.every((r) => r.ok)) console.log(many.filter((r) => !r.ok));
check(many.every((r) => r.ok) && hosts.length === 6 && joins.length === 6 && new Set(joinedIds).size === 6 &&
	joinedIds.every((id) => hosts.some((h) => h.id === id)), `12 players at once: ${hosts.length} hosts, ${joins.length} joiners, each room taken once`);
for (const r of hosts) await post({ action: "close", id: r.id, token: r.token });

// Rate limit: a client that keeps asking is stopped (each answer can reveal one waiting player's address).
client = `10.${randomBytes(1)[0]}.${randomBytes(1)[0]}.${randomBytes(1)[0]}`;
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

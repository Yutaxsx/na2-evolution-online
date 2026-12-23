# Meeting point: rooms and "Find match"

A small server that brings two players together. It runs for free as a Cloudflare Worker with a D1
database. The match itself never goes through it: the two games connect directly.

A player opens a room (with a name and, if wanted, a password) and waits in it. The players who have the
same program version, BIOS and disc image see it in their room list and can take it; "Find match" takes
the oldest open room without a password, or opens one.

It is not part of the program: whoever distributes a package sets up their own and puts its address into
`[Launcher] LobbyUrl` of `inis/PCSX2.ini`. Without that setting the program contacts no server.

## Set up (Cloudflare dashboard, no tools needed)

1. Create a free account at <https://dash.cloudflare.com/sign-up>.
2. **Workers & Pages** > **Create application** > **Start with Hello World!** > **Get started**. Name it
   `na2-lobby` and click **Deploy**.
3. **D1 SQL database** > **Create Database**. Name it `na2-lobby` and click **Create**.
4. Back in the Worker `na2-lobby`: tab **Bindings** > **Add binding** > **D1 database** > **Add binding**.
   Variable name: `DB` (capital letters). Choose the database `na2-lobby` and click **Add binding**.
5. Click **Edit code** (the `</>` icon), replace everything with the contents of `worker.js`, save and deploy.
6. Open the Worker's address (`https://na2-lobby.<your name>.workers.dev`) in a browser. It answers
   `{"ok":true,"service":"NA2 Evolution Online lobby","rooms":true, ...}`. The tables are created by the
   first request. Without `"rooms":true` the code is an older version: do step 5 again with this one.

Or with the command line: put the id of your D1 database into `wrangler.jsonc` and run `npx wrangler deploy`.

## What it stores

Per waiting or playing room, until at most 5 minutes after the host's last sign of life: the public
address and UDP port of both games, their addresses inside the home network (only passed on to a player
with the same public address), the room settings, the room's name, a hash of its password (made by the
program; the password itself never reaches the server) and a hash of the host's token. For rate limits: a
hash of the client address, for at most an hour. Nothing is logged by the script.

A player who takes a room learns the host's address, and the host learns the joiner's: that is what a
direct connection needs. Nobody else gets addresses from this server; the room list has none.

Room names are written by players and shown to other players. The server and the program both accept
only up to 20 letters and digits (of any language) and, inside the name, a space and `_ . - ! ?`, and the
program shows them as plain text. To remove a room by hand: D1 console, `DELETE FROM rooms2 WHERE name = '...'`.

## Limits of the free plan

100,000 requests and 100,000 database row writes per day (December 2026); past that the server answers
errors until midnight UTC, and the search tells the player it could not reach the server.

To stay far below that, a waiting player does not ask again and again. Its request is held by the server
until somebody joins or 25 seconds are over (long polling), with a space sent every 2.5 seconds so that
nothing on the way closes the quiet connection. What a player costs:

| | requests | rows written |
|---|---|---|
| waiting in a room, per hour | about 145 | about 145 |
| opening and taking a room (both players together) | about 5 | about 5 |
| a running match, per hour | 30 | 30 |
| the room list, while the player is at the start window | 6 per minute, later 2 | 0 |

The room list is only asked for while the player is at the start window: every 10 seconds, after three
minutes without a click or mouse move there every 30 seconds, after ten minutes not at all until the
player is back. A waiting host gets the list with its heartbeat instead.

That is roughly 690 hours of waiting per day, all players together. A program that finds its held
requests cut on the way (some proxies do that) holds them for a shorter time by itself, down to asking
every 2 seconds; an older server that does not hold requests is asked every 2 seconds too.

## Test

```
npm install wrangler
npx wrangler dev --var ALLOW_PRIVATE:1 --var COUNTS_TTL:0     # local server on http://127.0.0.1:8787
node test.mjs                                                 # in a second terminal
```

`ALLOW_PRIVATE` accepts private addresses (tests on one PC or in a LAN); never set it on the real server.
`COUNTS_TTL:0` counts the waiting players anew for every request, as the tests expect (normally the
numbers are shared for 15 seconds).

The program can test its own side against such a server: with `LobbyUrl = http://127.0.0.1:8787` and
`LobbySelfTest = 20` under `[Launcher]` in `inis/PCSX2.ini` it runs every kind of request once, among them
a request held for 20 seconds, and writes the result to `logs/lobbytest.txt`. The automatic build does
this on Windows (`tools/na2/test-lobby-client.ps1`).

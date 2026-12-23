# Meeting point for "Find match"

A small server that brings two players together. It runs for free as a Cloudflare Worker with a D1
database. The match itself never goes through it: the two games connect directly.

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
   `{"ok":true,"service":"NA2 Evolution Online lobby", ...}`. The tables are created by the first request.

Or with the command line: put the id of your D1 database into `wrangler.jsonc` and run `npx wrangler deploy`.

## What it stores

Per waiting or playing room, until at most 90 seconds after the host's last sign of life: the public
address and UDP port of both games, their addresses inside the home network (only passed on to a player
with the same public address), the room settings and a hash of the host's token. For rate limits: a hash
of the client address, for at most an hour. Nothing is logged by the script.

A player who takes a room learns the host's address, and the host learns the joiner's: that is what a
direct connection needs. Nobody else gets addresses from this server.

## Limits of the free plan

100,000 requests and 100,000 database row writes per day (December 2026). A waiting player writes about 6
rows per minute, a running match 3; the start window asks once a minute whether somebody waits.

## Test

```
npm install wrangler
npx wrangler dev --var ALLOW_PRIVATE:1      # local server on http://127.0.0.1:8787
node test.mjs                               # in a second terminal
```

`ALLOW_PRIVATE` accepts private addresses (tests on one PC or in a LAN); never set it on the real server.

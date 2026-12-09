// The rosters post office (2026-10-28): the daily roster job's files, served to every New Blitz device over the air.
//
// The job (blitz-rosters' rosters.yml) builds the files on GitHub and uploads them here; each device's app follows
// this as its rosters hub (<app folder>/rosters/hub or the build's Resources/rosters/hub: the base address below),
// which needs no GitHub key (src/game/rosters_live.cpp). Nothing else changes in the app.
//
//   PUT  /upload/<path>          the job: a file (manifest.json last), Authorization: Bearer <UPLOAD_SECRET>
//   GET  /<HUB_KEY>/<path>       a device: manifest.json, players.json, skill.json, lineups/<name>.json, psp/<name>.txt (the PSP's
//                                pack, docs/PSP_PORT.md §6; the PSP asks over plain http://, workers.dev answers it)
//   GET  /<HUB_KEY>/status       when the last upload landed, and the manifest's "latest" (alerts, tools)
//
// HUB_KEY is a long random path segment: the address isn't a public, findable endpoint (privacy, not security).
// Files live in KV (free, no billing): a few writes a day, well under its limits.
//
// The season server (2026-11-13; docs/design/SEASON_PAK.md): the public New Blitz app downloads the 2026 Season pak
// from here. Its routes are public and need no HUB_KEY (the public app carries this address; it must never carry the
// key), and nothing under them reveals it:
//   PUT  /upload/paks/catalog.json        tools/publish_pak.sh, last: the catalog (blitz-paks/1), same Bearer secret
//   PUT  /upload/paks/<name>.nbpak        tools/publish_pak.sh, first: a pak (a zip, at most 25 MiB, KV's limit)
//   GET  /paks/catalog.json               the app: which pak, its file, size and SHA-256, and the switches every
//                                         installed copy follows ("headshots", "live_rosters"). Removing the pak's
//                                         entry (or "available": false) is the kill switch: no new installs.
//   GET  /paks/<name>.nbpak               the pak (a versioned name: cached for good)
//   GET  /paks/rosters/<path>             the weekly roster files for a pak install that opted in (manifest.json,
//                                         players.json, lineups/*.json: the same files the pak carries, newer), only
//                                         while the catalog's season2026 entry has "live_rosters" on
//
// Crash reports (2026-11-15; docs/design/FIRST_RUN_V2.md §6.2): the app sends one, opted in, at the start after a crash
// (src/main/crash_report.cpp). Public like the paks; kept apart from the private blitz-logs Worker.
//   POST /reports/crash                   the app: the report, plain text that starts "New Blitz crash report", at most
//                                         256 KiB. Kept 30 days. Nothing about the sender is stored: not the address
//                                         (CF-Connecting-IP is never read), not the headers; only the text and when.
//                                         At most 300 a day (KV's free writes), then 429 and the app tries next start.
//   GET  /<HUB_KEY>/reports               the newest 100: id, when, size, first crash line
//   GET  /<HUB_KEY>/reports/<id>          one report's text
//
// Tester logs (2026-12-09; the tester edition, make TESTER=1, src/main/crash_report.cpp, docs/TESTERS.md): a tester
// edition sends its last run's log at each start, and this run's from Settings → General → Send Log or when the graphics
// can't start. Cleaned like a crash report in the app; the tester code (6 letters and digits) is the only link to a
// person, and only because the tester posts it on Discord.
//   POST /reports/tester                  the app: plain text that starts "New Blitz tester log\ncode: <code>\n", at most
//                                         1 MiB. Kept 30 days; nothing about the sender. At most 300 a day.
//   GET  /<HUB_KEY>/testers[?code=<code>] the newest 200: id, when, size, code, why, app line, system line
//   GET  /<HUB_KEY>/testers/<id>          one log's text
//
// Daily counts (2026-11-15 night): totals per day (Pacific time) of what the public routes served, so we can see that
// people use it without tracking anyone. Only a number per day and kind is kept: no address, header, id or anything
// about who asked. Kinds: roster_checks (GET /paks/rosters/manifest.json, which an installed copy asks for at start
// and every few hours), season_catalog (GET /paks/catalog.json), season_downloads (a pak served), crash_reports.
// Kept in the STATS Durable Object (SQLite) when the deployment binds it (wrangler.public.toml); without it, nothing.
//   GET  /<HUB_KEY>/stats                 the last 60 days: [{day, kind, n}]

const PATH = /^(manifest\.json|players\.json|skill\.json|lineups\/[A-Za-z0-9._-]+\.json|psp\/[A-Za-z0-9._-]+\.txt)$/;
const TEXT = /^psp\//;  // plain text, not JSON
const PAK = /^[a-z0-9_]+(-[A-Za-z0-9.]+)?\.nbpak$/;
const PUBLIC_ROSTERS = /^(manifest\.json|players\.json|skill\.json|lineups\/[A-Za-z0-9._-]+\.json)$/;
const MAX_PAK = 25 * 1024 * 1024;
const MAX_REPORT = 256 * 1024;
const REPORT_DAYS = 30;
const REPORTS_PER_DAY = 300;
const REPORT_ID = /^[0-9TZ:.-]+-[0-9a-f]{8}$/;
const MAX_TESTER = 1024 * 1024;
const TESTER_CODE = /^[A-Z0-9]{6}$/;

// POST /reports/crash: checked, then kept with an expiry. The id is the arrival time and a random tag.
async function report_crash(request, env) {
  const length = Number(request.headers.get("content-length") || "0");
  if (length > MAX_REPORT) return json({ error: "too big" }, 413);
  const body = await request.text();
  if (body.length > MAX_REPORT) return json({ error: "too big" }, 413);
  if (!body.startsWith("New Blitz crash report\n")) return json({ error: "not a crash report" }, 400);
  const day = new Date().toISOString().slice(0, 10);
  const count_key = `reports:count:${day}`;
  const count = Number((await env.ROSTERS.get(count_key)) || "0");
  if (count >= REPORTS_PER_DAY) return json({ error: "enough for today" }, 429);
  await env.ROSTERS.put(count_key, String(count + 1), { expirationTtl: 2 * 86400 });
  const tag = [...crypto.getRandomValues(new Uint8Array(4))].map((b) => b.toString(16).padStart(2, "0")).join("");
  const id = `${new Date().toISOString()}-${tag}`;
  const crash = (body.split("\n").find((l) => l.startsWith("[crash]")) || "").slice(0, 200);
  await env.ROSTERS.put(`report:${id}`, body, {
    expirationTtl: REPORT_DAYS * 86400,
    metadata: { bytes: body.length, crash },
  });
  return json({ ok: true, id }, 201);
}

// POST /reports/tester: checked, then kept with an expiry, its code and first lines in the key's metadata.
async function report_tester(request, env) {
  const length = Number(request.headers.get("content-length") || "0");
  if (length > MAX_TESTER) return json({ error: "too big" }, 413);
  const body = await request.text();
  if (body.length > MAX_TESTER) return json({ error: "too big" }, 413);
  const lines = body.split("\n", 8);
  const code = (lines[1] || "").startsWith("code: ") ? lines[1].slice(6) : "";
  if (lines[0] !== "New Blitz tester log" || !TESTER_CODE.test(code)) return json({ error: "not a tester log" }, 400);
  const day = new Date().toISOString().slice(0, 10);
  const count_key = `testers:count:${day}`;
  const count = Number((await env.ROSTERS.get(count_key)) || "0");
  if (count >= REPORTS_PER_DAY) return json({ error: "enough for today" }, 429);
  await env.ROSTERS.put(count_key, String(count + 1), { expirationTtl: 2 * 86400 });
  const tag = [...crypto.getRandomValues(new Uint8Array(4))].map((b) => b.toString(16).padStart(2, "0")).join("");
  const id = `${new Date().toISOString()}-${tag}`;
  const line = (prefix) => (lines.find((l) => l.startsWith(prefix)) || "").slice(prefix.length, prefix.length + 120);
  await env.ROSTERS.put(`tester:${id}`, body, {
    expirationTtl: REPORT_DAYS * 86400,
    metadata: { bytes: body.length, code, why: line("why: "), app: line("app: "), system: line("system: ") },
  });
  return json({ ok: true, id }, 201);
}

// GET /<HUB_KEY>/testers[/<id>][?code=]
async function read_testers(path, url, env) {
  if (path === "testers") {
    const code = url.searchParams.get("code");
    const list = await env.ROSTERS.list({ prefix: "tester:", limit: 1000 });
    let rows = list.keys.map((k) => ({ id: k.name.slice("tester:".length), ...(k.metadata || {}) }));
    if (code) rows = rows.filter((r) => r.code === code.toUpperCase());
    rows.sort((a, b) => (a.id < b.id ? 1 : -1));
    return json(rows.slice(0, 200));
  }
  const id = path.slice("testers/".length);
  if (!REPORT_ID.test(id)) return new Response("Not found", { status: 404 });
  const body = await env.ROSTERS.get(`tester:${id}`);
  if (body === null) return new Response("Not found", { status: 404 });
  return new Response(body, { headers: { "content-type": "text/plain; charset=utf-8", "cache-control": "no-store" } });
}

// GET /<HUB_KEY>/reports[/<id>]
async function read_reports(path, env) {
  if (path === "reports") {
    const list = await env.ROSTERS.list({ prefix: "report:", limit: 1000 });
    const rows = list.keys.map((k) => ({ id: k.name.slice("report:".length), ...(k.metadata || {}) }));
    rows.sort((a, b) => (a.id < b.id ? 1 : -1));
    return json(rows.slice(0, 100));
  }
  const id = path.slice("reports/".length);
  if (!REPORT_ID.test(id)) return new Response("Not found", { status: 404 });
  const body = await env.ROSTERS.get(`report:${id}`);
  if (body === null) return new Response("Not found", { status: 404 });
  return new Response(body, { headers: { "content-type": "text/plain; charset=utf-8", "cache-control": "no-store" } });
}

// The catalog's entry for the season pak, or null (withdrawn, or no catalog yet).
async function season_entry(env) {
  try {
    const cat = JSON.parse((await env.ROSTERS.get("pak:catalog.json")) || "null");
    const e = cat && cat.paks && cat.paks.season2026;
    return e && e.available !== false ? e : null;
  } catch {
    return null;
  }
}

// The public season routes (no key): GET /paks/...
async function paks(path, env) {
  if (path === "catalog.json") {
    const body = await env.ROSTERS.get("pak:catalog.json");
    if (body === null) return new Response("Not found", { status: 404 });
    return new Response(body, { headers: { "content-type": "application/json", "cache-control": "max-age=60" } });
  }
  if (PAK.test(path)) {
    const body = await env.ROSTERS.get(`pak:file:${path}`, "arrayBuffer");
    if (body === null) return new Response("Not found", { status: 404 });
    return new Response(body, {
      headers: { "content-type": "application/octet-stream", "cache-control": "public, max-age=31536000, immutable" },
    });
  }
  if (path.startsWith("rosters/")) {
    const file = path.slice("rosters/".length);
    const entry = await season_entry(env);
    if (!PUBLIC_ROSTERS.test(file) || !entry || entry.live_rosters === false) return new Response("Not found", { status: 404 });
    const body = await env.ROSTERS.get(`file:${file}`);
    if (body === null) return new Response("Not found", { status: 404 });
    return new Response(body, {
      headers: { "content-type": "application/json", "cache-control": file === "manifest.json" ? "no-store" : "max-age=300" },
    });
  }
  return new Response("Not found", { status: 404 });
}

// PUT /upload/paks/...: a pak (a zip) or the catalog (checked JSON).
async function upload_pak(path, request, env) {
  if (path === "catalog.json") {
    const body = await request.text();
    let cat;
    try {
      cat = JSON.parse(body);
    } catch {
      return json({ error: "not JSON" }, 400);
    }
    if (!cat || cat.format !== "blitz-paks/1" || typeof cat.paks !== "object") return json({ error: "not a blitz-paks/1 catalog" }, 400);
    for (const [id, e] of Object.entries(cat.paks)) {
      if (!e || !PAK.test(e.file || "") || !/^[0-9a-f]{64}$/.test(e.sha256 || "")) return json({ error: `entry ${id} needs file and sha256` }, 400);
      // The pak it names must be here already (publish_pak.sh uploads it first): a catalog never points at nothing.
      if (e.available !== false && (await env.ROSTERS.get(`pak:file:${e.file}`, "arrayBuffer")) === null) {
        return json({ error: `${e.file} isn't uploaded` }, 400);
      }
    }
    await env.ROSTERS.put("pak:catalog.json", body);
    return json({ ok: true, path, bytes: body.length });
  }
  if (!PAK.test(path)) return json({ error: "not a pak name" }, 400);
  const body = await request.arrayBuffer();
  const head = new Uint8Array(body, 0, Math.min(4, body.byteLength));
  if (body.byteLength > MAX_PAK || head.length < 4 || head[0] !== 0x50 || head[1] !== 0x4b || head[2] !== 3 || head[3] !== 4) {
    return json({ error: "not a zip (or over 25 MiB)" }, 400);
  }
  await env.ROSTERS.put(`pak:file:${path}`, body);
  return json({ ok: true, path, bytes: body.byteLength });
}

// A PSP pack (tools/psp/make_pack.py): its header, then P| and L| lines only.
function is_pack(body) {
  const lines = body.split("\n");
  if (!/^#blitz-psp-pack\/1 \S+ \S+$/.test(lines[0])) return false;
  if (lines[lines.length - 1] === "") lines.pop();
  return lines.length > 1 && lines.slice(1).every((l) => /^[PL]\|[^\r]*$/.test(l));
}

// The daily counts (above): one row per day and kind, a number and nothing else.
export class Stats {
  constructor(state) {
    this.sql = state.storage.sql;
    this.sql.exec("CREATE TABLE IF NOT EXISTS counts (day TEXT NOT NULL, kind TEXT NOT NULL, n INTEGER NOT NULL, PRIMARY KEY (day, kind))");
  }
  async fetch(request) {
    const url = new URL(request.url);
    if (request.method === "POST") {
      const kind = url.searchParams.get("kind") || "";
      if (!STAT_KINDS.includes(kind)) return new Response("no", { status: 400 });
      this.sql.exec("INSERT INTO counts (day, kind, n) VALUES (?, ?, 1) ON CONFLICT (day, kind) DO UPDATE SET n = n + 1", today(), kind);
      return new Response("ok");
    }
    const since = today(Date.now() - 60 * 86400e3);
    return json(this.sql.exec("SELECT day, kind, n FROM counts WHERE day >= ? ORDER BY day, kind", since).toArray());
  }
}

const STAT_KINDS = ["roster_checks", "season_catalog", "season_downloads", "crash_reports", "tester_logs"];

// YYYY-MM-DD in Pacific time (the team's day).
function today(ms = Date.now()) {
  return new Date(ms).toLocaleDateString("en-CA", { timeZone: "America/Los_Angeles" });
}

// Which count a served request adds to, if any: only successful public reads and accepted crash reports.
function stat_kind(request, head, path, status) {
  if (head === "paks" && request.method === "GET" && status === 200) {
    if (path === "rosters/manifest.json") return "roster_checks";
    if (path === "catalog.json") return "season_catalog";
    if (PAK.test(path)) return "season_downloads";
  }
  if (head === "reports" && path === "crash" && status === 201) return "crash_reports";
  if (head === "reports" && path === "tester" && status === 201) return "tester_logs";
  return null;
}

// Adds one, after the response has gone (it never slows or breaks a request).
function count(env, ctx, kind) {
  if (!kind || !env.STATS || !ctx || typeof ctx.waitUntil !== "function") return;
  try {
    const stub = env.STATS.get(env.STATS.idFromName("stats"));
    ctx.waitUntil(stub.fetch(`https://stats/count?kind=${kind}`, { method: "POST" }).catch(() => {}));
  } catch {}
}

function json(body, status = 200) {
  return new Response(JSON.stringify(body, null, 1), {
    status,
    headers: { "content-type": "application/json", "cache-control": "no-store" },
  });
}

export default {
  async fetch(request, env, ctx) {
    const url = new URL(request.url);
    const parts = url.pathname.replace(/^\/+/, "").split("/");
    const head = parts.shift();
    const path = parts.join("/");
    const response = await handle(request, env, head, path);
    count(env, ctx, stat_kind(request, head, path, response.status));
    return response;
  },
};

// The routes (fetch above counts what they served).
async function handle(request, env, head, path) {

  if (head === "reports") {  // public: the app's crash reports, in only (above)
    if (request.method !== "POST") return new Response("Not found", { status: 404 });
    if (path === "tester") return report_tester(request, env);
    if (path !== "crash") return new Response("Not found", { status: 404 });
    return report_crash(request, env);
  }

  if (head === "paks") {  // public: no key (above)
    if (request.method !== "GET" && request.method !== "HEAD") return new Response("Not found", { status: 404 });
    return paks(path, env);
  }

  if (head === "upload") {
    if (request.method !== "PUT") return json({ error: "PUT only" }, 405);
    if (!env.UPLOAD_SECRET || request.headers.get("authorization") !== `Bearer ${env.UPLOAD_SECRET}`) return json({ error: "no" }, 403);
    if (path.startsWith("paks/")) return upload_pak(path.slice("paks/".length), request, env);
    if (!PATH.test(path)) return json({ error: "not a roster file" }, 400);
    const body = await request.text();
    if (TEXT.test(path)) {
      if (!is_pack(body)) return json({ error: "not a PSP pack" }, 400);  // a broken file never reaches a device
    } else {
      try {
        JSON.parse(body);  // a broken file never reaches a device
      } catch {
        return json({ error: "not JSON" }, 400);
      }
    }
    await env.ROSTERS.put(`file:${path}`, body);
    if (path === "manifest.json") {
      const latest = JSON.parse(body).latest || null;
      await env.ROSTERS.put("status", JSON.stringify({ uploaded: new Date().toISOString(), latest }));
    }
    return json({ ok: true, path, bytes: body.length });
  }

  if (!env.HUB_KEY || head !== env.HUB_KEY || request.method !== "GET") return new Response("Not found", { status: 404 });
  if (path === "reports" || path.startsWith("reports/")) return read_reports(path, env);
  if (path === "testers" || path.startsWith("testers/")) return read_testers(path, new URL(request.url), env);
  if (path === "stats") {
    if (!env.STATS) return new Response("Not found", { status: 404 });
    return env.STATS.get(env.STATS.idFromName("stats")).fetch("https://stats/counts");
  }
  if (path === "status") {  // the last upload, how long ago, and whether that's overdue (a day and a half)
    const st = JSON.parse((await env.ROSTERS.get("status")) || "{}");
    if (st.uploaded) {
      st.hours_ago = Math.round((Date.now() - Date.parse(st.uploaded)) / 36e5 * 10) / 10;
      st.stale = st.hours_ago > 36;
    }
    return json(st);
  }
  if (!PATH.test(path)) return new Response("Not found", { status: 404 });
  const body = await env.ROSTERS.get(`file:${path}`);
  if (body === null) return new Response("Not found", { status: 404 });
  return new Response(body, {
    headers: {
      "content-type": TEXT.test(path) ? "text/plain; charset=utf-8" : "application/json",
      "cache-control": path === "manifest.json" ? "no-store" : "max-age=300",
    },
  });
}

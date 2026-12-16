// Vivify Quest log relay (Send Logs, 0.15.20).
//
// The mod POSTs what Vivify logged since its last upload here; this worker
// commits it to the repository's LOGS branch. The GitHub token lives only in
// this worker's secrets (GITHUB_TOKEN), never in the mod, so a copy of the mod
// cannot be used to write to the repository.
//
// Accepted: JSON { version, lite, upload, files: [{ name, from, text }] } with
// known log file names only, at most 12 files and 4.5 MB of text. Each upload
// becomes one commit, under logs/<date>/<time>_<version>_<upload>/.
//
// Settings (wrangler.toml [vars] / secrets):
//   GITHUB_TOKEN  secret: fine-grained token, this repository, Contents: write
//   REPO          "owner/name"           (default trail-b1az3r/vivify-quest)
//   BRANCH        branch to commit to    (default LOGS; created as an orphan)

const MAX_BODY = 20 * 1024 * 1024;
const MAX_TEXT = 4.5 * 1024 * 1024;
const MAX_FILES = 12;
// Trigger a full log sweep above this active-branch storage budget (override with MAX_LOG_STORAGE_BYTES).
const DEFAULT_MAX_LOG_STORAGE_BYTES = 450 * 1024 * 1024;
const RECENT_LOG_WINDOW_MS = 2 * 60 * 60 * 1000;
const NAME = /^(?:VivifyCrash|VivifyReport|RecoveryMaps|PlayingLevel|VivifySession)(?:-part\d{3})?\.txt$|^vivify_global(?:-p\d{1,3})?(?:-part\d{3})?\.txt$/;
const VERSION = /^[0-9A-Za-z.\- ]{1,32}$/;
const UPLOAD = /^[0-9a-f]{16}$/;

function reply(status, text) {
  return new Response(text + "\n", { status, headers: { "Content-Type": "text/plain" } });
}

// GitHub's remaining API calls this hour, from the last response (0.17.1).
// Health reports the relay as overloaded when they run low.
let lastRateLimitRemaining = null;
const LOW_RATE_LIMIT = 100;
function isRateLimited(result) {
  return result.status === 429 || (result.status === 403 && (result.rateLimitRemaining === "0" || Boolean(result.retryAfter)));
}

async function github(env, method, path, body) {
  const repo = env.REPO || "trail-b1az3r/vivify-quest";
  const response = await fetch(`https://api.github.com/repos/${repo}${path}`, {
    method,
    headers: {
      // Use the configured token for reads as well as writes. This supports
      // private repositories and avoids anonymous-read 403s. Public repositories
      // still work without a token; never send a literal "Bearer undefined".
      ...(env.GITHUB_TOKEN ? { Authorization: `Bearer ${env.GITHUB_TOKEN}` } : {}),
      Accept: "application/vnd.github+json",
      "X-GitHub-Api-Version": "2022-11-28",
      "User-Agent": "vivify-log-relay",
      ...(body ? { "Content-Type": "application/json" } : {}),
    },
    body: body ? JSON.stringify(body) : undefined,
  });
  const data = response.status === 204 ? null : await response.json().catch(() => null);
  const remaining = response.headers.get("X-RateLimit-Remaining");
  if (remaining !== null) lastRateLimitRemaining = Number(remaining);
  return {
    status: response.status,
    data,
    rateLimitRemaining: response.headers.get("X-RateLimit-Remaining"),
    rateLimitReset: response.headers.get("X-RateLimit-Reset"),
    retryAfter: response.headers.get("Retry-After"),
  };
}

function githubFailure(label, result) {
  const message = typeof result.data?.message === "string" ? result.data.message : "no GitHub error message";
  const rate = result.rateLimitRemaining !== null ? `, rate-limit remaining: ${result.rateLimitRemaining}` : "";
  const retry = result.retryAfter ? `, retry after: ${result.retryAfter}s` : "";
  const error = new Error(`${label}: GitHub HTTP ${result.status} (${message})${rate}${retry}`);
  error.overloaded = isRateLimited(result);
  return error;
}

// Cache the branch index briefly: the dashboard refreshes every 15 seconds,
// and without this each page view makes three GitHub API calls.
const LOG_INDEX_CACHE_SECONDS = 20;
function logIndexCacheKey(env, onlyDate = null) {
  const repo = encodeURIComponent(env.REPO || "trail-b1az3r/vivify-quest");
  const branch = encodeURIComponent(env.BRANCH || "LOGS");
  return new Request(`https://vivify-log-relay-cache.internal/api/logs?repo=${repo}&branch=${branch}&date=${onlyDate || "all"}`);
}
async function readLogsCached(env, onlyDate = null) {
  if (typeof caches === "undefined" || !caches.default) return readLogs(env, onlyDate);
  const cache = caches.default;
  const key = logIndexCacheKey(env, onlyDate);
  const cached = await cache.match(key);
  if (cached) return cached.json();
  const data = await readLogs(env, onlyDate);
  await cache.put(key, new Response(JSON.stringify(data), {
    headers: { "Content-Type": "application/json", "Cache-Control": `public, max-age=${LOG_INDEX_CACHE_SECONDS}` },
  }));
  return data;
}
async function invalidateLogIndexCache(env) {
  if (typeof caches === "undefined" || !caches.default) return;
  await caches.default.delete(logIndexCacheKey(env));
  await caches.default.delete(logIndexCacheKey(env, new Date().toISOString().slice(0, 10)));
}

// Content hashes for deduplication: SHA-256 through Web Crypto, which runs
// natively. The SHA3-256 used before ran in JavaScript and took about 100 ms
// of CPU per 1.5 MB upload, which is more than a Worker request is allowed:
// uploads failed with Cloudflare's "Worker exceeded resource limits" (503).
// SHA-256 of the same text takes about 5 ms. Keys carry an algorithm prefix,
// so the SHA3 keys already in the index can never match a new hash; content
// stored before the switch is simply not deduplicated against.
// The index file keeps its name, so its stored savings totals carry over.
const DEDUPE_INDEX_PATH = ".vivify-sha3-index.json";
export async function contentHash(text) {
  return contentHashBytes(new TextEncoder().encode(text));
}
async function contentHashBytes(bytes) {
  const digest = new Uint8Array(await crypto.subtle.digest("SHA-256", bytes));
  let hex = "sha256:";
  for (const byte of digest) hex += byte.toString(16).padStart(2, "0");
  return hex;
}
function decodeBase64Text(content) {
  const raw = atob(content.replace(/\n/g, ""));
  return new TextDecoder().decode(Uint8Array.from(raw, ch => ch.charCodeAt(0)));
}
function uploadTimestamp(path) {
  const match = path.match(/^logs\/(\d{4}-\d{2}-\d{2})\/(\d{2})(\d{2})(\d{2})_/);
  return match ? Date.parse(match[1] + "T" + match[2] + ":" + match[3] + ":" + match[4] + "Z") : NaN;
}

// Branch reads, one folder level at a time (0.16.8). The LOGS branch grew to
// tens of thousands of files; reading it recursively in one request -- every
// upload did, and the size cleanup after it again -- went past the Worker's
// CPU and memory limits ("Worker exceeded resource limits") and past what
// GitHub returns untruncated, so uploads failed and the cleanup that should
// have shrunk the branch never ran. Uploads now read only the branch's top
// folder; the dashboard and maintenance read one day folder at a time.
async function branchHead(env) {
  const branch = env.BRANCH || "LOGS";
  const ref = await github(env, "GET", `/git/ref/heads/${branch}`);
  if (ref.status === 404) return null;
  if (ref.status !== 200) throw githubFailure("reading the logs branch", ref);
  const headSha = ref.data.object.sha;
  const commitResult = await github(env, "GET", `/git/commits/${headSha}`);
  if (commitResult.status !== 200) throw githubFailure("reading the logs commit", commitResult);
  return { headSha, rootTree: commitResult.data.tree.sha };
}
async function treeItems(env, sha, recursive = false) {
  const result = await github(env, "GET", `/git/trees/${sha}${recursive ? "?recursive=1" : ""}`);
  if (result.status !== 200) throw githubFailure("reading a logs folder", result);
  if (recursive && result.data.truncated) throw new Error("GitHub returned a truncated logs folder");
  return result.data.tree || [];
}
// [{ date, sha }] for logs/<date>/, oldest first.
async function logDays(env, rootItems) {
  const logs = rootItems.find(item => item.path === "logs" && item.type === "tree");
  if (!logs) return [];
  return (await treeItems(env, logs.sha))
    .filter(item => item.type === "tree" && /^\d{4}-\d{2}-\d{2}$/.test(item.path))
    .map(item => ({ date: item.path, sha: item.sha }))
    .sort((a, b) => a.date.localeCompare(b.date));
}
// Every file of one day: [{ path: "logs/<date>/<upload>/<file>", size, sha }].
async function dayFiles(env, day) {
  return (await treeItems(env, day.sha, true))
    .filter(item => item.type === "blob")
    .map(item => ({ path: `logs/${day.date}/${item.path}`, size: Number(item.size) || 0, sha: item.sha }));
}
// An index this large is not parsed (0.17.1): reading, parsing and writing
// back the 1.6 MB index the branch held cost more CPU than a free Worker
// request may use, so every upload failed before the two-day trim could
// shrink it. The upload starts a fresh index instead, keeping the savings
// totals from the file's first bytes; only deduplication against the old
// index's content is lost.
const MAX_INDEX_PARSE_BYTES = 256 * 1024;
async function indexStatsFromStart(env, sha) {
  const repo = env.REPO || "trail-b1az3r/vivify-quest";
  try {
    const response = await fetch(`https://api.github.com/repos/${repo}/git/blobs/${sha}`, {
      method: "GET",
      headers: {
        ...(env.GITHUB_TOKEN ? { Authorization: `Bearer ${env.GITHUB_TOKEN}` } : {}),
        Accept: "application/vnd.github.raw+json",
        "X-GitHub-Api-Version": "2022-11-28",
        "User-Agent": "vivify-log-relay",
      },
    });
    if (response.status !== 200 || !response.body) return null;
    const reader = response.body.getReader();
    let head = "";
    const decoder = new TextDecoder();
    while (head.length < 4096) {
      const { value, done } = await reader.read();
      if (done) break;
      head += decoder.decode(value, { stream: true });
    }
    reader.cancel().catch(() => {});
    const match = head.match(/"stats":\{"savedBytes":(\d+),"savedFiles":(\d+)\}/);
    return match ? { savedBytes: Number(match[1]), savedFiles: Number(match[2]) } : null;
  } catch { return null; }
}
async function readIndex(env, rootItems) {
  const indexItem = rootItems.find(item => item.path === DEDUPE_INDEX_PATH && item.type === "blob");
  if (!indexItem) return null;
  if (Number(indexItem.size) > MAX_INDEX_PARSE_BYTES) {
    const stats = (await indexStatsFromStart(env, indexItem.sha)) || { savedBytes: 0, savedFiles: 0 };
    return { version: 1, algorithm: "sha256", stats, hashes: {}, lastSeen: {}, reset: true };
  }
  const result = await github(env, "GET", `/git/blobs/${indexItem.sha}`);
  if (result.status !== 200 || typeof result.data.content !== "string") throw new Error("reading the dedupe index failed");
  const parsed = JSON.parse(decodeBase64Text(result.data.content));
  if (parsed.version !== 1 || !parsed.hashes || typeof parsed.hashes !== "object") throw new Error("invalid dedupe index format");
  if (!parsed.lastSeen || typeof parsed.lastSeen !== "object") parsed.lastSeen = {};
  return parsed;
}
// The index is parsed and rewritten by every upload; it had grown to 1.6 MB.
// Duplicates come from the same game session uploading again soon after, so
// only content seen in the last two days is remembered.
const INDEX_KEEP_MS = 2 * 24 * 60 * 60 * 1000;
function trimIndex(index, now) {
  for (const hash of Object.keys(index.hashes)) {
    if (!(Number(index.lastSeen[hash]) >= now - INDEX_KEEP_MS)) { delete index.hashes[hash]; delete index.lastSeen[hash]; }
  }
  for (const hash of Object.keys(index.lastSeen)) if (!(hash in index.hashes)) delete index.lastSeen[hash];
}
function forgetPaths(index, removed) {
  if (!index) return;
  for (const [hash, storedPath] of Object.entries(index.hashes)) {
    if (removed(storedPath)) { delete index.hashes[hash]; delete index.lastSeen[hash]; }
  }
}

// One commit holding only new, content-unique blobs on the branch. Re-check
// after every branch race so concurrent identical uploads cannot both commit.
async function commit(env, entries, message) {
  const branch = env.BRANCH || "LOGS";
  for (let attempt = 0; attempt < 4; attempt++) {
    const head = await branchHead(env);
    const parent = head ? head.headSha : null;
    const baseTree = head ? head.rootTree : undefined;
    let index = head ? await readIndex(env, await treeItems(env, head.rootTree)) : null;
    const indexNeedsWrite = !index || Boolean(index.reset);
    if (!index) index = { version: 1, algorithm: "sha256", stats: { savedBytes: 0, savedFiles: 0 }, hashes: {}, lastSeen: {} };
    const stats = { savedBytes: Number(index.stats?.savedBytes) || 0, savedFiles: Number(index.stats?.savedFiles) || 0 };
    const now = Date.now();
    const uniqueEntries = [], incoming = new Set();
    let savedThisUpload = 0, savedFilesThisUpload = 0;
    for (const entry of entries) {
      const bytes = new TextEncoder().encode(entry.text);
      const hash = await contentHashBytes(bytes);
      const size = bytes.byteLength;
      index.lastSeen[hash] = now;
      if (index.hashes[hash] || incoming.has(hash)) { savedThisUpload += size; savedFilesThisUpload++; continue; }
      incoming.add(hash); index.hashes[hash] = entry.path; uniqueEntries.push(entry);
    }
    const deduplicated = entries.length - uniqueEntries.length;
    stats.savedBytes += savedThisUpload;
    stats.savedFiles += savedFilesThisUpload;
    if (!uniqueEntries.length && !indexNeedsWrite && !savedFilesThisUpload) return { sha: null, stored: 0, deduplicated, savedBytes: stats.savedBytes };
    trimIndex(index, now);
    const indexText = JSON.stringify({ version: 1, algorithm: "sha256", stats, hashes: index.hashes, lastSeen: index.lastSeen });
    const tree = await github(env, "POST", "/git/trees", {
      ...(baseTree ? { base_tree: baseTree } : {}),
      tree: [...uniqueEntries.map(entry => ({ path: entry.path, mode: "100644", type: "blob", content: entry.text })),
        { path: DEDUPE_INDEX_PATH, mode: "100644", type: "blob", content: indexText }],
    });
    if (tree.status !== 201) throw githubFailure("writing the files", tree);
    const made = await github(env, "POST", "/git/commits", { message, tree: tree.data.sha, parents: parent ? [parent] : [] });
    if (made.status !== 201) throw githubFailure("making the commit", made);
    const moved = parent
      ? await github(env, "PATCH", `/git/refs/heads/${branch}`, { sha: made.data.sha, force: false })
      : await github(env, "POST", "/git/refs", { ref: `refs/heads/${branch}`, sha: made.data.sha });
    if (moved.status === 200 || moved.status === 201) return { sha: made.data.sha, stored: uniqueEntries.length, deduplicated, savedBytes: stats.savedBytes };
    // Another upload moved the branch first: build on top of it and try again.
    if (moved.status !== 422) throw githubFailure("moving the branch", moved);
  }
  throw new Error("the branch kept moving; giving up");
}

// The dashboard listing. With a date, only that day's folder is read.
async function readLogs(env, onlyDate = null) {
  const head = await branchHead(env);
  if (!head) return { uploads: [], days: [], totalBytes: 0, dedupeSavedBytes: 0, dedupeSavedFiles: 0 };
  const rootItems = await treeItems(env, head.rootTree);
  let dedupeStats = { savedBytes: 0, savedFiles: 0 };
  try {
    const index = await readIndex(env, rootItems);
    if (index) dedupeStats = { savedBytes: Number(index.stats?.savedBytes) || 0, savedFiles: Number(index.stats?.savedFiles) || 0 };
  } catch { /* A malformed optional metric must not hide uploaded logs. */ }
  const groups = new Map();
  for (const day of await logDays(env, rootItems)) {
    if (onlyDate && day.date !== onlyDate) continue;
    for (const file of await dayFiles(env, day)) {
      const match = file.path.match(/^(logs\/\d{4}-\d{2}-\d{2}\/[^/]+)\/([^/]+)$/);
      if (!match) continue;
      const [folder, name] = [match[1], match[2]];
      if (!groups.has(folder)) groups.set(folder, { id: folder.split("/").pop(), date: folder.split("/")[1], path: folder, files: [], bytes: 0 });
      const group = groups.get(folder);
      group.files.push({ name, path: file.path, size: file.size, sha: file.sha });
      group.bytes += file.size;
    }
  }
  const uploads = [...groups.values()].sort((a, b) => b.path.localeCompare(a.path));
  const daysMap = new Map();
  for (const upload of uploads) {
    if (!daysMap.has(upload.date)) daysMap.set(upload.date, { date: upload.date, uploads: 0, bytes: 0 });
    const day = daysMap.get(upload.date); day.uploads++; day.bytes += upload.bytes;
  }
  return { uploads, days: [...daysMap.values()].sort((a, b) => a.date.localeCompare(b.date)), totalBytes: uploads.reduce((sum, item) => sum + item.bytes, 0), dedupeSavedBytes: dedupeStats.savedBytes, dedupeSavedFiles: dedupeStats.savedFiles };
}

// Commits removals on top of the branch head (never a forced rewrite).
async function commitRemovals(env, head, changes, index, message) {
  const branch = env.BRANCH || "LOGS";
  if (index) {
    const { reset, ...kept } = index;
    changes.push({ path: DEDUPE_INDEX_PATH, mode: "100644", type: "blob", content: JSON.stringify(kept) });
  }
  const tree = await github(env, "POST", "/git/trees", { base_tree: head.rootTree, tree: changes });
  if (tree.status !== 201) throw githubFailure("building the cleanup tree", tree);
  const made = await github(env, "POST", "/git/commits", { message, tree: tree.data.sha, parents: [head.headSha] });
  if (made.status !== 201) throw githubFailure("committing the cleanup", made);
  const moved = await github(env, "PATCH", "/git/refs/heads/" + branch, { sha: made.data.sha, force: false });
  if (moved.status === 200) { await invalidateLogIndexCache(env); return true; }
  if (moved.status !== 422) throw githubFailure("updating the branch after cleanup", moved);
  return false;  // the branch moved: the caller retries
}

// Retention: day folders older than 30 days go whole, without listing them.
async function pruneExpiredLogs(env, now = Date.now()) {
  const cutoffDate = new Date(now - 30 * 24 * 60 * 60 * 1000).toISOString().slice(0, 10);
  for (let attempt = 0; attempt < 4; attempt++) {
    const head = await branchHead(env);
    if (!head) return { deletedFiles: 0, deletedUploads: 0, deletedDays: 0 };
    const rootItems = await treeItems(env, head.rootTree);
    const expired = (await logDays(env, rootItems)).filter(day => day.date < cutoffDate);
    if (!expired.length) return { deletedFiles: 0, deletedUploads: 0, deletedDays: 0 };
    const index = await readIndex(env, rootItems);
    const prefixes = expired.map(day => `logs/${day.date}/`);
    forgetPaths(index, path => prefixes.some(prefix => path.startsWith(prefix)));
    const changes = expired.map(day => ({ path: `logs/${day.date}`, mode: "040000", type: "tree", sha: null }));
    if (await commitRemovals(env, head, changes, index, `Expire ${expired.length} day(s) of diagnostic logs older than 30 days`))
      return { deletedDays: expired.length };
  }
  throw new Error("the logs branch kept moving during retention; retry on the next scheduled run");
}

// Size budget: oldest uploads go first, whole days at a time where every
// upload in the day is older than two hours; the last two hours stay.
async function pruneLogsWhenOversized(env, now = Date.now()) {
  const limit = Math.max(1, Number(env.MAX_LOG_STORAGE_BYTES) || DEFAULT_MAX_LOG_STORAGE_BYTES);
  const cutoff = now - RECENT_LOG_WINDOW_MS;
  for (let attempt = 0; attempt < 4; attempt++) {
    const head = await branchHead(env);
    if (!head) return { triggered: false, deletedFiles: 0, bytesBefore: 0 };
    const rootItems = await treeItems(env, head.rootTree);
    const days = await logDays(env, rootItems);
    const files = new Map();
    let bytesBefore = 0;
    for (const day of days) {
      const list = await dayFiles(env, day);
      files.set(day.date, list);
      bytesBefore += list.reduce((sum, file) => sum + file.size, 0);
    }
    if (bytesBefore <= limit) return { triggered: false, deletedFiles: 0, bytesBefore };
    const index = await readIndex(env, rootItems);
    // A recent duplicate points at an older stored blob: keep that blob.
    const protectedPaths = new Set();
    if (index) for (const [hash, storedPath] of Object.entries(index.hashes)) if (Number(index.lastSeen[hash]) >= cutoff) protectedPaths.add(storedPath);
    const changes = [], removedPrefixes = [], removedPaths = new Set();
    let remaining = bytesBefore, deletedFiles = 0;
    for (const day of days) {
      if (remaining <= limit) break;
      const list = files.get(day.date);
      const old = list.filter(file => { const t = uploadTimestamp(file.path); return (!Number.isFinite(t) || t < cutoff) && !protectedPaths.has(file.path); });
      if (!old.length) continue;
      if (old.length === list.length) {
        changes.push({ path: `logs/${day.date}`, mode: "040000", type: "tree", sha: null });
        removedPrefixes.push(`logs/${day.date}/`);
      } else {
        for (const file of old) { changes.push({ path: file.path, mode: "100644", type: "blob", sha: null }); removedPaths.add(file.path); }
      }
      deletedFiles += old.length;
      remaining -= old.reduce((sum, file) => sum + file.size, 0);
    }
    if (!changes.length) return { triggered: true, deletedFiles: 0, bytesBefore, protectedRecentBytes: bytesBefore };
    forgetPaths(index, path => removedPaths.has(path) || removedPrefixes.some(prefix => path.startsWith(prefix)));
    if (await commitRemovals(env, head, changes, index, `Automatic storage cleanup: remove ${deletedFiles} old log file(s), preserve two hours`))
      return { triggered: true, deletedFiles, bytesBefore, protectedRecentBytes: remaining };
  }
  throw new Error("logs branch kept moving during size cleanup; retry on the next run");
}

function json(status, data) {
  return new Response(JSON.stringify(data), { status, headers: { "Content-Type": "application/json; charset=utf-8", "Cache-Control": "no-store" } });
}

export default {
  async scheduled(controller, env, ctx) {
    ctx.waitUntil((async () => {
      await pruneExpiredLogs(env);
      await pruneLogsWhenOversized(env);
    })().catch(error => console.error("scheduled log maintenance failed:", error)));
  },
  async fetch(request, env) {
    const url = new URL(request.url);
    if (request.method === "GET" && url.pathname === "/api/health") {
      // Cheap on purpose (0.16.8): the mod calls this before every manual
      // upload. Only the branch's top folder and day list are read.
      // status (0.17.1), which the mod's menu warning reads: "ok";
      // "starting" while the relay cannot save yet (no GitHub token);
      // "overloaded" when GitHub is rate limiting it or about to; "down"
      // when GitHub cannot be reached or refuses it.
      try {
        const head = await branchHead(env);
        const days = head ? await logDays(env, await treeItems(env, head.rootTree)) : [];
        // writeReady indicates that the upload secret is configured.
        const writeReady = Boolean(env.GITHUB_TOKEN);
        const lowOnCalls = lastRateLimitRemaining !== null && lastRateLimitRemaining < LOW_RATE_LIMIT;
        const status = !writeReady ? "starting" : lowOnCalls ? "overloaded" : "ok";
        return json(status === "overloaded" ? 503 : 200, { ok: status === "ok", status, writeReady, dayCount: days.length, latestDay: days.at(-1)?.date || null, updatedAt: new Date().toISOString() });
      } catch (error) {
        const overloaded = Boolean(error.overloaded);
        return json(overloaded ? 503 : 502, { ok: false, status: overloaded ? "overloaded" : "down", error: error.message });
      }
    }
    if (request.method === "GET" && url.pathname === "/api/logs") {
      try {
        const date = url.searchParams.get("date");
        const uploadId = url.searchParams.get("upload");
        if (date && !/^\d{4}-\d{2}-\d{2}$/.test(date)) return json(400, { error: "Invalid date filter" });
        const index = await readLogsCached(env, date || null);
        const uploads = index.uploads.filter(item => (!date || item.date === date) && (!uploadId || item.id === uploadId));
        return json(200, { ...index, uploads, totalBytes: uploads.reduce((sum, item) => sum + item.bytes, 0) });
      } catch (error) { return json(502, { error: error.message }); }
    }
    if (request.method === "GET" && url.pathname === "/api/log") {
      const path = url.searchParams.get("path") || "";
      if (!/^logs\/\d{4}-\d{2}-\d{2}\/[^/]+\/(?:VivifyCrash|VivifyReport|RecoveryMaps|PlayingLevel|VivifySession)(?:-part\d{3})?\.txt$|^logs\/\d{4}-\d{2}-\d{2}\/[^/]+\/vivify_global(?:-p\d{1,3})?(?:-part\d{3})?\.txt$/.test(path)) return json(400, { error: "Invalid log path" });
      try {
        const index = await readLogsCached(env, path.split("/")[1]);
        const file = index.uploads.flatMap((upload) => upload.files).find((entry) => entry.path === path);
        if (!file) return json(404, { error: "Log file unavailable" });
        // Use the Git blob endpoint: the Contents endpoint stops returning JSON
        // content for files larger than 1 MB, while Vivify permits larger logs.
        const blob = await github(env, "GET", `/git/blobs/${file.sha}`);
        if (blob.status !== 200 || typeof blob.data.content !== "string") return json(502, { error: "Log file unavailable" });
        const content = atob(blob.data.content.replace(/\n/g, ""));
        const bytes = Uint8Array.from(content, (c) => c.charCodeAt(0));
        const filename = path.split("/").pop();
        const headers = { "Content-Type": "text/plain; charset=utf-8", "Cache-Control": "no-store", "X-Content-Type-Options": "nosniff" };
        if (url.searchParams.get("download") === "1") headers["Content-Disposition"] = `attachment; filename="${filename}"`;
        return new Response(new TextDecoder().decode(bytes), { headers });
      } catch (error) { return json(502, { error: error.message }); }
    }
    // Uploads: POST /api/upload. The root serves the dashboard's static
    // files and refuses POST (405); only /api/* reaches this worker.
    if (request.method === "POST" && url.pathname !== "/api/upload" && !url.pathname.startsWith("/api/")) {
      return reply(404, "POST logs to /api/upload");
    }
    if (request.method === "POST") {
      if (!env.GITHUB_TOKEN) return reply(500, "relay has no GITHUB_TOKEN");
      const declared = Number(request.headers.get("Content-Length") || 0);
      if (declared > MAX_BODY) return reply(413, "too large");
      const raw = await request.text();
      if (raw.length > MAX_BODY) return reply(413, "too large");
      let body;
      try { body = JSON.parse(raw); } catch (error) { return reply(400, "not JSON: " + String(error.message).slice(0, 120)); }
      const version = String(body.version || "");
      const upload = String(body.upload || "");
      if (!VERSION.test(version) || !UPLOAD.test(upload)) return reply(400, "bad version or upload id");
      if (!Array.isArray(body.files) || body.files.length === 0 || body.files.length > MAX_FILES) return reply(400, "bad file list");
      let total = 0;
      for (const file of body.files) {
        if (!file || typeof file.name !== "string") return reply(400, "bad file: no name");
        if (!NAME.test(file.name)) return reply(400, "bad file name: " + file.name.slice(0, 80));
        if (typeof file.text !== "string") return reply(400, "bad file: no text for " + file.name);
        total += file.text.length;
      }
      if (total > MAX_TEXT) return reply(413, "too much text");
      const now = new Date();
      const date = now.toISOString().slice(0, 10);
      const time = now.toISOString().slice(11, 19).replace(/:/g, "");
      const folder = `logs/${date}/${time}_${version.replace(/ /g, "-")}${body.lite ? "-lite" : ""}_${upload}`;
      const entries = body.files.map((file) => ({ path: `${folder}/${file.name}`, text: file.text }));
      try {
        const result = await commit(env, entries, `Logs from Vivify ${version} (${upload})`);
        await invalidateLogIndexCache(env);
        // The size cleanup runs from the hourly scheduled task only (0.16.8):
        // run after every upload it put each upload over the Worker's limits.
        return reply(200, result.stored === 0
          ? `deduplicated ${result.deduplicated} file(s); ${result.savedBytes || 0} bytes saved cumulatively`
          : `${folder} ${result.sha.slice(0, 7)}; stored ${result.stored}, deduplicated ${result.deduplicated}; ${result.savedBytes || 0} bytes saved cumulatively`);
      } catch (error) { return reply(error.overloaded ? 503 : 502, `${error.overloaded ? "overloaded" : "could not commit"}: ${error.message}`); }
    }
    if (request.method === "GET" && env.ASSETS) return env.ASSETS.fetch(request);
    return reply(404, "not found");
  },
};

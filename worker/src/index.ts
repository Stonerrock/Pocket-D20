interface D1Prepared {
  bind(...values: (string | number | null)[]): D1Prepared;
  all<T = Record<string, unknown>>(): Promise<{ results: T[] }>;
  run(): Promise<{ success: boolean }>;
}

interface D1Like {
  prepare(query: string): D1Prepared;
}

interface WorkerEnv {
  DB: D1Like;
}

interface ScoreRow {
  game: string;
  name4: string;
  score: number;
  meta: number;
}

interface ScoreEntry {
  name: string;
  score: number;
  meta: number;
}

const MAX_BODY_BYTES = 512;
const MAX_SCORE = 9999999;
const MAX_META = 65535;
const TOP_LIMIT = 5;
const PRUNE_KEEP = 50;

const GAMES = [
  "pocket_maze",
  "pocket_lock",
  "pocket_kaiser",
  "pocket_puck",
  "pocket_duel",
  "pocket_goblin",
  "pocket_tpong",
  "pocket_forge",
  "pocket_alch",
  "pocket_arch",
  "pocket_dodge",
  "pocket_echo",
  "pocket_orbs",
  "pocket_dragon",
  "pocket_wyrm",
  "pocket_therem",
] as const;

const GAME_SET = new Set<string>(GAMES);
const NAME_RE = /^[A-Z0-9. ]{1,4}$/;

function allowedOrigin(origin: string | null): string | null {
  if (!origin) return null;
  if (origin === "https://stonerrock.github.io") return origin;
  if (/^http:\/\/(localhost|127\.0\.0\.1)(:\d+)?$/.test(origin)) return origin;
  return null;
}

function corsHeaders(request: Request): HeadersInit {
  const origin = allowedOrigin(request.headers.get("Origin"));
  const headers: Record<string, string> = {
    "Access-Control-Allow-Methods": "GET, POST, OPTIONS",
    "Access-Control-Allow-Headers": "Content-Type",
    "Access-Control-Max-Age": "86400",
    Vary: "Origin",
  };
  if (origin) {
    headers["Access-Control-Allow-Origin"] = origin;
  }
  return headers;
}

function jsonResponse(request: Request, body: unknown, status = 200): Response {
  return new Response(JSON.stringify(body), {
    status,
    headers: {
      "Content-Type": "application/json; charset=utf-8",
      "Cache-Control": "no-store",
      ...corsHeaders(request),
    },
  });
}

async function readBoundedText(
  request: Request,
  limitBytes: number,
): Promise<{ ok: true; text: string } | { ok: false; status: number; error: string }> {
  const contentLen = request.headers.get("Content-Length");
  if (contentLen !== null) {
    const parsed = Number.parseInt(contentLen, 10);
    if (Number.isFinite(parsed) && parsed > limitBytes) {
      return { ok: false, status: 413, error: "Payload too large" };
    }
  }
  if (!request.body) {
    return { ok: false, status: 400, error: "Empty request body" };
  }
  const reader = request.body.getReader();
  const chunks: Uint8Array[] = [];
  let total = 0;
  try {
    while (true) {
      const { done, value } = await reader.read();
      if (done) break;
      if (!value) continue;
      total += value.byteLength;
      if (total > limitBytes) {
        await reader.cancel();
        return { ok: false, status: 413, error: "Payload too large" };
      }
      chunks.push(value);
    }
  } catch {
    return { ok: false, status: 400, error: "Failed to read body" };
  }
  const merged = new Uint8Array(total);
  let offset = 0;
  for (const chunk of chunks) {
    merged.set(chunk, offset);
    offset += chunk.byteLength;
  }
  return { ok: true, text: new TextDecoder().decode(merged) };
}

async function fetchTopForGame(env: WorkerEnv, game: string): Promise<ScoreEntry[]> {
  const res = await env.DB.prepare(
    "SELECT name4, score, meta FROM scores WHERE game = ? ORDER BY score DESC, id ASC LIMIT ?",
  )
    .bind(game, TOP_LIMIT)
    .all<{ name4: string; score: number; meta: number }>();

  return (res.results ?? []).map((r) => ({
    name: String(r.name4 ?? "AAAA").slice(0, 4).padEnd(4, " "),
    score: Number(r.score) | 0,
    meta: Number(r.meta) | 0,
  }));
}

async function fetchAllScores(env: WorkerEnv): Promise<Record<string, ScoreEntry[]>> {
  const res = await env.DB.prepare(
    `SELECT game, name4, score, meta
     FROM (
       SELECT game, name4, score, meta,
              ROW_NUMBER() OVER (PARTITION BY game ORDER BY score DESC, id ASC) AS rn
       FROM scores
     )
     WHERE rn <= ?
     ORDER BY game ASC, rn ASC`,
  )
    .bind(TOP_LIMIT)
    .all<ScoreRow>();

  const out: Record<string, ScoreEntry[]> = {};
  for (const g of GAMES) {
    out[g] = [];
  }
  for (const row of res.results ?? []) {
    if (!GAME_SET.has(row.game)) continue;
    out[row.game].push({
      name: String(row.name4 ?? "AAAA").slice(0, 4).padEnd(4, " "),
      score: Number(row.score) | 0,
      meta: Number(row.meta) | 0,
    });
  }
  return out;
}

export default {
  async fetch(request: Request, env: WorkerEnv): Promise<Response> {
    const url = new URL(request.url);
    const path = url.pathname;

    if (request.method === "OPTIONS") {
      return new Response(null, { status: 204, headers: corsHeaders(request) });
    }

    try {
      if (request.method === "GET" && path === "/health") {
        return jsonResponse(request, { ok: true });
      }

      if (request.method === "GET" && path === "/scores") {
        const game = url.searchParams.get("game");
        if (game) {
          if (!GAME_SET.has(game)) {
            return jsonResponse(request, { error: "Unknown game" }, 400);
          }
          const entries = await fetchTopForGame(env, game);
          console.log(JSON.stringify({ event: "get_scores_one", game, count: entries.length }));
          return jsonResponse(request, { scores: { [game]: entries } });
        }
        const scores = await fetchAllScores(env);
        console.log(JSON.stringify({ event: "get_scores_all" }));
        return jsonResponse(request, { scores });
      }

      if (request.method === "POST" && path === "/scores") {
        const bodyRes = await readBoundedText(request, MAX_BODY_BYTES);
        if (!bodyRes.ok) {
          return jsonResponse(request, { error: bodyRes.error }, bodyRes.status);
        }

        let payload: unknown;
        try {
          payload = JSON.parse(bodyRes.text);
        } catch {
          return jsonResponse(request, { error: "Invalid JSON" }, 400);
        }

        if (!payload || typeof payload !== "object") {
          return jsonResponse(request, { error: "Invalid payload" }, 400);
        }

        const rec = payload as Record<string, unknown>;
        const game = typeof rec.game === "string" ? rec.game.trim() : "";
        const rawName = typeof rec.name === "string" ? rec.name.toUpperCase() : "";
        const score = typeof rec.score === "number" ? rec.score : Number.NaN;
        const meta = rec.meta === undefined ? 0 : typeof rec.meta === "number" ? rec.meta : Number.NaN;

        if (!GAME_SET.has(game)) {
          return jsonResponse(request, { error: "Unknown game" }, 400);
        }
        if (!NAME_RE.test(rawName)) {
          return jsonResponse(request, { error: "Invalid name" }, 400);
        }
        if (!Number.isInteger(score) || score < 1 || score > MAX_SCORE) {
          return jsonResponse(request, { error: "Invalid score" }, 400);
        }
        if (!Number.isInteger(meta) || meta < 0 || meta > MAX_META) {
          return jsonResponse(request, { error: "Invalid meta" }, 400);
        }

        const name4 = rawName.padEnd(4, " ").slice(0, 4);

        await env.DB.prepare(
          "INSERT INTO scores (game, name4, score, meta) VALUES (?, ?, ?, ?)",
        )
          .bind(game, name4, score, meta)
          .run();

        await env.DB.prepare(
          `DELETE FROM scores
           WHERE game = ?
             AND id NOT IN (
               SELECT id FROM scores WHERE game = ? ORDER BY score DESC, id ASC LIMIT ?
             )`,
        )
          .bind(game, game, PRUNE_KEEP)
          .run();

        const entries = await fetchTopForGame(env, game);
        console.log(JSON.stringify({ event: "submit_score", game, name4, score, meta }));
        return jsonResponse(request, { game, entries }, 201);
      }

      return jsonResponse(request, { error: "Not found" }, 404);
    } catch (err) {
      console.error(
        JSON.stringify({
          event: "worker_error",
          path,
          method: request.method,
          error: err instanceof Error ? err.message : String(err),
        }),
      );
      return jsonResponse(request, { error: "Internal error" }, 500);
    }
  },
};

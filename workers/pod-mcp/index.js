// pod-mcp: the Claude bridge (Pocket Assistant Phase 3; the assistant is now MiniMux, the design notes).
//
// A remote MCP server that lets Claude (claude.ai web, phone and Desktop apps,
// and Claude Code) read and write MiniMux's memory: the same D1 database
// `pod-memory` the pod's brain (workers/pod-assistant) uses, through the same
// code (../pod-assistant/memory.js).
//
//   /mcp          the MCP endpoint (Streamable HTTP), OAuth bearer token required
//   /authorize    consent page, then sign-in with GitHub
//   /callback     GitHub sends the user back here
//   /register     dynamic client registration (Claude Code); claude.ai can also
//                 use a Client ID Metadata Document
//   /oauth/token  tokens (handled by workers-oauth-provider)
//
// Only one person gets in: the GitHub account with id ALLOWED_GITHUB_ID (the owner,
// "your-github-name"), checked on sign-in and again on every request. The numeric
// id is used, not the name: a GitHub name can change hands, the id never does.
//
// From the owner's GitHub OAuth App "MiniMux memory": GITHUB_CLIENT_ID (public, a
// var in wrangler.toml) and GITHUB_CLIENT_SECRET (a secret the owner sets with
// `wrangler secret put`, never in a file).

import { OAuthProvider, AuthorizationError, CimdFetchError, authorizationErrorRedirect } from "@cloudflare/workers-oauth-provider";
import { createMcpHandler } from "@modelcontextprotocol/server";
import { buildServer } from "./tools.js";
import { setConfig, owner, possessive } from "../pod-assistant/config.js";

// This Worker's own address is the PUBLIC_BASE setting (wrangler.toml); here
// it is read per request through base(env).
let BASE = "";
const SCOPES = ["memory:read", "memory:write"];

// The MCP endpoint, after the token was checked by OAuthProvider.
const apiHandler = {
  async fetch(request, env, ctx) {
    setConfig(env);
    BASE = env.PUBLIC_BASE || BASE;
    // a second lock: only the owner's GitHub account, whatever the token says
    if (!env.ALLOWED_GITHUB_ID || String(ctx.props?.githubId) !== String(env.ALLOWED_GITHUB_ID)) {
      return new Response("forbidden", { status: 403 });
    }
    const origin = request.headers.get("origin");
    if (origin && new URL(origin).host !== new URL(BASE).host && !/^https:\/\/([a-z0-9-]+\.)*claude\.ai$/.test(origin)) {
      return new Response("bad origin", { status: 403 });
    }
    const handler = createMcpHandler(() => buildServer(env), { onerror: e => console.log("mcp error:", e?.message || e) });
    return handler.fetch(request);
  },
};

// ---------------------------------------------------------------- sign-in

const esc = v => String(v ?? "").replace(/[&<>"']/g, c => `&#${c.charCodeAt(0)};`);

function page(title, body, status = 200, headers = new Headers()) {
  headers.set("Content-Type", "text/html; charset=utf-8");
  headers.set("Cache-Control", "no-store");
  return new Response(`<!doctype html><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>${esc(title)}</title>
<style>body{font:16px/1.5 system-ui,sans-serif;background:#0a1218;color:#e8eef2;max-width:30em;margin:3em auto;padding:0 1.2em}
h1{color:#00d6ff;font-size:1.4em}.box{background:#11181e;border-radius:14px;padding:1em 1.2em;margin:1em 0}
button{font:inherit;padding:.7em 1.4em;border-radius:10px;border:0;margin-right:.6em;cursor:pointer}
.go{background:#00d6ff;color:#001018;font-weight:600}.no{background:#28323a;color:#e8eef2}.warn{color:#ffb020}</style>
${body}`, { status, headers });
}

function consentPage(d, handle) {
  const who = d.clientDomain
    ? `published by <strong>${esc(d.clientDomain)}</strong>`
    : "an app that registered itself (its name is not verified)";
  return `<h1>Connect ${esc(d.clientName || "an app")} to MiniMux's memory?</h1>
<div class="box"><p>This is ${who}. Access goes to <strong>${esc(d.redirectHost)}</strong>.</p>
${d.redirectIsLoopback ? `<p class="warn"><strong>This sends access to an app on this computer.</strong> Continue only if you just started connecting from it (for example Claude Code).</p>` : ""}
<p>It will be able to read your profile, facts and to-dos, add facts and to-dos, mark to-dos done, and ask to change facts (you approve those in MiniMux Link).</p></div>
<p>Next you sign in with GitHub. Only ${esc(possessive())} account is accepted.</p>
<form method="post"><input type="hidden" name="handle" value="${esc(handle)}">
<button class="go" name="decision" value="approve">Sign in with GitHub</button><button class="no" name="decision" value="deny">Cancel</button></form>`;
}

async function s256(v) {
  const h = await crypto.subtle.digest("SHA-256", new TextEncoder().encode(v));
  return btoa(String.fromCharCode(...new Uint8Array(h))).replace(/\+/g, "-").replace(/\//g, "_").replace(/=+$/, "");
}

const defaultHandler = {
  async fetch(req, env) {
    const url = new URL(req.url);
    const oauth = env.OAUTH_PROVIDER;
    try {
      if (url.pathname === "/authorize" && req.method === "GET") {
        const request = await oauth.parseAuthRequest(req);
        const details = await oauth.describeConsent(request);
        const consent = await oauth.beginConsent(request);
        return page("Connect to MiniMux", consentPage(details, consent.handle), 200, consent.headers);
      }
      if (url.pathname === "/authorize" && req.method === "POST") {
        const form = await req.formData();
        const handle = String(form.get("handle") || "");
        if (form.get("decision") !== "approve") {
          const denied = await oauth.denyConsent(req, handle);
          return new Response(null, { status: 302, headers: denied.headers });
        }
        if (!env.GITHUB_CLIENT_ID || !env.GITHUB_CLIENT_SECRET) {
          return page("Not set up", "<h1>Not set up yet</h1><p>The GitHub sign-in secrets are missing on the Worker.</p>", 503);
        }
        const approved = await oauth.approveConsent(req, handle, { scope: SCOPES });
        const verifier = crypto.randomUUID() + crypto.randomUUID();
        const { state, headers } = await oauth.beginUpstream(approved.request, { data: { verifier }, headers: approved.headers });
        const gh = new URL("https://github.com/login/oauth/authorize");
        gh.searchParams.set("client_id", env.GITHUB_CLIENT_ID);
        gh.searchParams.set("redirect_uri", `${BASE}/callback`);
        gh.searchParams.set("state", state);
        gh.searchParams.set("code_challenge", await s256(verifier));
        gh.searchParams.set("code_challenge_method", "S256");
        gh.searchParams.set("allow_signup", "false");
        headers.set("Location", gh.toString());  // no GitHub scope: only the public profile (who you are)
        return new Response(null, { status: 302, headers });
      }
      if (url.pathname === "/callback" && req.method === "GET") {
        const { request: original, data, headers } = await oauth.finishUpstream(req);
        if (url.searchParams.get("error") || !url.searchParams.get("code")) {
          headers.set("Location", authorizationErrorRedirect(original, "access_denied"));
          return new Response(null, { status: 302, headers });
        }
        const tok = await fetch("https://github.com/login/oauth/access_token", {
          method: "POST",
          headers: { accept: "application/json", "content-type": "application/json", "user-agent": "pod-mcp" },
          body: JSON.stringify({
            client_id: env.GITHUB_CLIENT_ID, client_secret: env.GITHUB_CLIENT_SECRET,
            code: url.searchParams.get("code"), redirect_uri: `${BASE}/callback`, code_verifier: data.verifier,
          }),
        }).then(r => r.json()).catch(() => ({}));
        if (!tok.access_token) return page("Sign-in failed", "<h1>GitHub sign-in failed</h1><p>Try again from Claude.</p>", 502);
        const user = await fetch("https://api.github.com/user", {
          headers: { authorization: `Bearer ${tok.access_token}`, accept: "application/vnd.github+json", "user-agent": "pod-mcp" },
        }).then(r => r.json()).catch(() => ({}));
        // the GitHub token is not kept: it was only needed to learn who signed in
        if (!user.id || String(user.id) !== String(env.ALLOWED_GITHUB_ID)) {
          console.log("refused sign-in", user.login, user.id);
          return page("Not allowed", `<h1>Not allowed</h1><p>This MiniMux memory belongs to someone else.</p>`, 403, headers);
        }
        const { redirectTo } = await oauth.completeAuthorization({
          request: original,
          userId: `github-${user.id}`,  // the library refuses ":" in a user id
          metadata: { login: user.login },
          scope: original.scope,
          props: { githubId: user.id, login: user.login },
        });
        headers.set("Location", redirectTo);
        return new Response(null, { status: 302, headers });
      }
      if (url.pathname === "/") {
        return page("MiniMux memory", `<h1>MiniMux memory</h1><p>The Claude connector for ${esc(possessive())} MiniMux assistant. Add <code>` +
          `${BASE}/mcp</code> as a custom connector in Claude.</p>`);
      }
      return new Response("not found", { status: 404 });
    } catch (e) {
      if (e instanceof AuthorizationError && e.redirectTo) return Response.redirect(e.redirectTo, 302);
      if (e instanceof AuthorizationError || e instanceof CimdFetchError) {
        const msg = e instanceof AuthorizationError ? e.description : "This app could not be verified.";
        return page("Could not connect", `<h1>Could not connect</h1><p>${esc(msg)}</p><p>Start again from Claude.</p>`, 400);
      }
      throw e;
    }
  },
};

// The sign-in provider is built on the first request, when the Worker's own
// address (PUBLIC_BASE) is known from its settings.
let provider = null;
export default {
  fetch(request, env, ctx) {
    setConfig(env);
    BASE = env.PUBLIC_BASE || BASE;
    provider ||= new OAuthProvider({
      apiRoute: "/mcp",
      apiHandler,
      defaultHandler,
      authorizeEndpoint: "/authorize",
      tokenEndpoint: "/oauth/token",
      clientRegistrationEndpoint: "/register",
      scopesSupported: [...SCOPES, "offline_access"],
      resourceMetadata: { resource: `${BASE}/mcp`, authorization_servers: [BASE] },
      requiredScopes: ["memory:read"],
      clientIdMetadataDocumentEnabled: true,
    });
    return provider.fetch(request, env, ctx);
  },
};
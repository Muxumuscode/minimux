// LOCAL TESTS ONLY (never deployed): the MCP tools without the sign-in, run
// with `npx wrangler dev test-entry.js --remote` and reached on localhost.
import { createMcpHandler } from "@modelcontextprotocol/server";
import { buildServer } from "./tools.js";
import { setConfig } from "../pod-assistant/config.js";

export default {
  fetch(request, env) {
    setConfig(env);
    if (new URL(request.url).pathname !== "/mcp") return new Response("not found", { status: 404 });
    return createMcpHandler(() => buildServer(env)).fetch(request);
  },
};
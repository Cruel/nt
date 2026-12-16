import assert from "node:assert/strict";
import { test } from "node:test";

import worker, {
  resolvePreviewUpstream,
  resolveRuntimePackageUpstream,
} from "../public/_worker.js";

const revision = "a".repeat(40);
const token = `pr-42/${revision}`;

function request(path, init = {}) {
  return new Request(`https://noveltea.pages.dev${path}`, init);
}

test("preview worker only maps strict immutable preview paths to R2", () => {
  assert.equal(
    resolvePreviewUpstream(
      `https://noveltea.pages.dev/examples/dev/preview-assets/${token}/preview.json`,
    ),
    `https://assets.noveltea.dev/development/example-previews/${token}/preview.json`,
  );
  assert.equal(
    resolvePreviewUpstream(
      `https://noveltea.dev/examples/dev/preview-assets/${token}/preview.json`,
    ),
    null,
  );
  assert.equal(
    resolvePreviewUpstream(
      `https://noveltea.pages.dev/examples/dev/preview-assets/pr-42/main/preview.json`,
    ),
    null,
  );
  assert.equal(
    resolvePreviewUpstream(
      `https://noveltea.pages.dev/examples/dev/preview-assets/${token}/../secret`,
    ),
    null,
  );
});

test("oversized runtime package routes preserve the exact package path and channel", () => {
  const relative = "playable/feature-lab/game.0123456789abcdef.ntpkg";
  const path = `/examples/dev/assets/${relative}`;
  const upstream = `https://assets.noveltea.dev/development/examples/${revision}/${revision}/${relative}`;
  assert.equal(resolveRuntimePackageUpstream(path, { [path]: upstream }), upstream);
  for (const wrong of [
    upstream.replace("assets.noveltea.dev", "other.example"),
    upstream.replace("development/examples", "releases/examples"),
    upstream.replace("feature-lab", "materials"),
    upstream + "?redirect=1",
  ])
    assert.equal(resolveRuntimePackageUpstream(path, { [path]: wrong }), null);
  assert.equal(resolveRuntimePackageUpstream(path, {}), null);
  const releasePath = `/examples/assets/${relative}`;
  const release = `https://assets.noveltea.dev/releases/examples/v1.0.0/${revision}/${relative}`;
  assert.equal(resolveRuntimePackageUpstream(releasePath, { [releasePath]: release }), release);
});

test("oversized runtime packages stream through their original same-origin URL", async () => {
  const relative = "playable/feature-lab/game.0123456789abcdef.ntpkg";
  const path = `/examples/dev/assets/${relative}`;
  const upstream = `https://assets.noveltea.dev/development/examples/${revision}/${revision}/${relative}`;
  const originalFetch = globalThis.fetch;
  globalThis.fetch = async (url, options) => {
    assert.equal(url, upstream);
    assert.equal(options.headers.get("Range"), "bytes=0-3");
    assert.equal(options.redirect, "error");
    return new Response("game", { status: 206, headers: { "Set-Cookie": "bad=1" } });
  };
  try {
    const env = {
      ASSETS: {
        fetch: async (req) => {
          if (new URL(req.url).pathname.endsWith("/runtime-package-routes.json"))
            return Response.json({ [path]: upstream });
          return new Response("local");
        },
      },
    };
    const response = await worker.fetch(request(path, { headers: { Range: "bytes=0-3" } }), env);
    assert.equal(response.status, 206);
    assert.equal(await response.text(), "game");
    assert.equal(response.headers.get("Set-Cookie"), null);
    assert.equal(response.headers.get("Cross-Origin-Resource-Policy"), "cross-origin");
    const local = await worker.fetch(
      request(path.replace("0123456789abcdef", "fedcba9876543210")),
      env,
    );
    assert.equal(await local.text(), "local");
  } finally {
    globalThis.fetch = originalFetch;
  }
});

test("preview worker injects isolation headers and otherwise falls through to Pages assets", async () => {
  const originalFetch = globalThis.fetch;
  const calls = [];
  globalThis.fetch = async (url, options) => {
    calls.push({ url: String(url), options });
    return new Response("preview", {
      status: 200,
      headers: { "Content-Type": "text/html; charset=utf-8", "Set-Cookie": "bad=1" },
    });
  };
  try {
    const response = await worker.fetch(
      request(`/examples/dev/preview-assets/${token}/playable/materials/index.html`),
      { ASSETS: { fetch: async () => new Response("asset") } },
    );
    assert.equal(
      calls[0].url,
      `https://assets.noveltea.dev/development/example-previews/${token}/playable/materials/index.html`,
    );
    assert.equal(response.headers.get("Cross-Origin-Opener-Policy"), "same-origin");
    assert.equal(response.headers.get("Cross-Origin-Embedder-Policy"), "require-corp");
    assert.equal(response.headers.get("Cross-Origin-Resource-Policy"), "cross-origin");
    assert.equal(response.headers.get("Access-Control-Allow-Origin"), "*");
    assert.equal(response.headers.get("Set-Cookie"), null);

    let assetCalled = false;
    const assetResponse = await worker.fetch(request("/docs/"), {
      ASSETS: {
        fetch: async () => {
          assetCalled = true;
          return new Response("docs");
        },
      },
    });
    assert.equal(assetCalled, true);
    assert.equal(await assetResponse.text(), "docs");
  } finally {
    globalThis.fetch = originalFetch;
  }
});

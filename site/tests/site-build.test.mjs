import assert from "node:assert/strict";
import { readFile, readdir } from "node:fs/promises";
import { test } from "node:test";

const routes = [
  ["index.html", "Build worlds that respond."],
  ["docs/index.html", "NovelTea documentation"],
  ["docs/dev/index.html", "NovelTea documentation"],
  ["docs/dev/concepts/overview/index.html", "NovelTea separates durable game meaning"],
  ["docs/dev/concepts/world-and-objects/index.html", "exact live object identity"],
  ["docs/dev/concepts/spatial-presentation/index.html", "Choose the presentation owner"],
  ["docs/dev/reference/index.html", "Project workspace manifest"],
  ["examples/dev/index.html", "See the project model in motion."],
  [
    "download/index.html",
    process.env.NOVELTEA_RELEASE_MANIFEST_PATH
      ? "Start building with NovelTea."
      : "NovelTea is under active development.",
  ],
];

for (const [path, marker] of routes) {
  test(`static build emits ${path}`, async () => {
    const html = await readFile(new URL(`../dist/${path}`, import.meta.url), "utf8");
    assert.match(html, new RegExp(marker.replace(/[.*+?^${}()|[\]\\]/g, "\\$&")));
  });
}

test("landing page is creator-first and exposes the primary product paths", async () => {
  const html = await readFile(new URL("../dist/index.html", import.meta.url), "utf8");
  assert.match(html, /Build worlds that respond\./);
  assert.match(html, /Shape the story\. Script the possibilities\./);
  assert.match(html, /Built for narrative creators/);
  assert.match(html, /Active development/);
  assert.match(html, /href="\/docs\//);
  assert.match(html, /href="\/examples\//);
  assert.match(html, /href="\/download\//);
});

test("marketing and Starlight share the NovelTea wordmark treatment", async () => {
  const home = await readFile(new URL("../dist/index.html", import.meta.url), "utf8");
  const docs = await readFile(new URL("../dist/docs/dev/index.html", import.meta.url), "utf8");
  assert.match(home, /nt-wordmark__mark/);
  assert.match(docs, /nt-wordmark__mark/);
});

test("landing page motion has a reduced-motion fallback in the emitted stylesheet", async () => {
  const html = await readFile(new URL("../dist/index.html", import.meta.url), "utf8");
  const stylesheetHref = html.match(/<link rel="stylesheet" href="([^\"]+\.css)"/)?.[1];
  assert.ok(stylesheetHref, "expected the landing page to emit a stylesheet");
  const css = await readFile(new URL(`../dist${stylesheetHref}`, import.meta.url), "utf8");
  assert.match(css, /prefers-reduced-motion:\s*reduce/);
});

test("unqualified docs resolve to the active public channel", async () => {
  const html = await readFile(new URL("../dist/docs/index.html", import.meta.url), "utf8");
  assert.match(html, /NovelTea documentation/);
  if (process.env.NOVELTEA_DOCS_RELEASE_VERSION) {
    assert.match(html, /Released/);
    assert.match(
      html,
      new RegExp(process.env.NOVELTEA_DOCS_RELEASE_VERSION.replace(/[.*+?^${}()|[\]\\]/g, "\\$&")),
    );
    assert.doesNotMatch(html, /Unreleased development channel/);
  } else {
    assert.match(html, /Unreleased/);
    assert.match(html, /href="\/docs\/dev\//);
  }
});

test("development docs expose persistent channel navigation", async () => {
  const html = await readFile(new URL("../dist/docs/dev/index.html", import.meta.url), "utf8");
  assert.match(html, /Docs channel/);
  assert.match(html, /Latest/);
  assert.match(html, /Dev/);
  assert.match(html, /Unreleased/);
});

test("generated development schema reference exposes human and raw canonical output", async () => {
  const html = await readFile(
    new URL("../dist/docs/dev/reference/index.html", import.meta.url),
    "utf8",
  );
  assert.match(html, /Unreleased development channel/);
  assert.match(html, /Raw JSON Schema/);
  assert.match(html, /Shape and constraints/);
  assert.match(html, /quantity: integer &gt;= 1/);
  assert.match(html, /aggregate creation of quantity N creates N distinct quantity-one Instances/);
  assert.match(html, /Unplaced key Instance/);
  assert.match(html, /Inline Canvas with background, camera and Interactable slot/);
  assert.match(html, /Bind a scenic door region to a Room Exit/);
  assert.match(html, /Shared 3D Stage with two camera poses/);
  assert.match(
    html,
    /beforeEnter\/beforeLeave run before the Room switch commits and therefore admit only immediate commands/,
  );
  assert.match(html, /\/docs\/dev\/reference\/raw\/project\.schema\.json/);

  const raw = JSON.parse(
    await readFile(
      new URL("../dist/docs/dev/reference/raw/project.schema.json", import.meta.url),
      "utf8",
    ),
  );
  assert.equal(raw.type, "object");
  assert.ok(raw.properties.project);
  assert.ok(raw.properties.schemaVersion);
  assert.ok(raw.properties.interactableInstances);
  assert.ok(raw.properties.inventories);
  assert.ok(raw.properties.export);
});

test("development concept pages render the canonical shared authoring source", async () => {
  const canonical = await readFile(
    new URL("../../docs/public/concepts/interactions.md", import.meta.url),
    "utf8",
  );
  const marker =
    "Hotspot owns pointer geometry, input ordering, highlight presentation, a Condition, and a semantic";
  assert.match(canonical, new RegExp(marker));

  const html = await readFile(
    new URL("../dist/docs/dev/concepts/interactions/index.html", import.meta.url),
    "utf8",
  );
  assert.match(html, new RegExp(marker));
  assert.match(html, /Project schema reference/);
});

if (process.env.NOVELTEA_DOCS_RELEASE_VERSION) {
  test("latest reference is composed from release-rendered output", async () => {
    const html = await readFile(
      new URL("../dist/docs/reference/index.html", import.meta.url),
      "utf8",
    );
    assert.match(html, /Latest release/);
    assert.match(html, /\/docs\/reference\/raw\/project\.schema\.json/);
    assert.doesNotMatch(html, /Unreleased development channel/);
  });

  test("latest concepts are composed from release-rendered canonical output", async () => {
    const html = await readFile(
      new URL("../dist/docs/concepts/overview/index.html", import.meta.url),
      "utf8",
    );
    assert.match(html, /NovelTea separates durable game meaning/);
    assert.doesNotMatch(html, /\/docs\/dev\/concepts\//);
  });
}

test("download page reflects the supported release state without exposing source-repository release URLs", async () => {
  const html = await readFile(new URL("../dist/download/index.html", import.meta.url), "utf8");
  assert.doesNotMatch(html, /github\.com\/Cruel\/nt\/releases\/download/);
  if (process.env.NOVELTEA_RELEASE_MANIFEST_PATH) {
    assert.match(html, /Latest release/);
    assert.match(html, /Desktop editor/);
    assert.match(html, /Standalone CLI/);
    assert.match(html, /data-platform="windows"/);
    assert.match(html, /data-platform="linux"/);
    assert.match(html, /github\.com\/Cruel\/noveltea-releases\/releases\/download/);
    assert.match(html, /data-detected-label/);
  } else {
    assert.match(html, /There is not a supported public release yet/);
    assert.match(html, /Development builds from/);
    assert.doesNotMatch(html, /github\.com\/Cruel\/noveltea-releases\/releases\/download/);
  }
});

test("unqualified examples resolve to the active public channel", async () => {
  const html = await readFile(new URL("../dist/examples/index.html", import.meta.url), "utf8");
  if (process.env.NOVELTEA_DOCS_RELEASE_VERSION) {
    assert.match(
      html,
      new RegExp(
        `Latest release · ${process.env.NOVELTEA_DOCS_RELEASE_VERSION.replace(/[.*+?^${}()|[\\]\\]/g, "\\$&")}`,
      ),
    );
    assert.match(html, /data-example-showcase/);
    const releaseCatalog = JSON.parse(
      await readFile(new URL("../dist/examples/catalog.json", import.meta.url), "utf8"),
    );
    assert.equal(releaseCatalog.channel, "release");
    assert.equal(releaseCatalog.release.tag, process.env.NOVELTEA_DOCS_RELEASE_VERSION);
    assert.equal(
      releaseCatalog.toolchain.player.engineVersion,
      process.env.NOVELTEA_DOCS_RELEASE_VERSION,
    );
    if (process.env.NOVELTEA_RELEASE_MANIFEST_PATH) {
      const releaseManifest = JSON.parse(
        await readFile(process.env.NOVELTEA_RELEASE_MANIFEST_PATH, "utf8"),
      );
      assert.equal(releaseManifest.release.tag, process.env.NOVELTEA_DOCS_RELEASE_VERSION);
      assert.equal(releaseManifest.examples.sourceRevision, releaseCatalog.source.revision);
      assert.equal(releaseManifest.examples.playerBuildId, releaseCatalog.toolchain.player.buildId);
    }
    const devCatalog = JSON.parse(
      await readFile(new URL("../dist/examples/dev/catalog.json", import.meta.url), "utf8"),
    );
    assert.equal(devCatalog.channel, "dev");
    assert.notEqual(
      devCatalog.toolchain.player.engineVersion,
      releaseCatalog.toolchain.player.engineVersion,
    );
  } else {
    assert.match(html, /\/examples\/dev\//);
  }
});

test("development showcase exposes the pinned examples and handoff actions", async () => {
  const html = await readFile(new URL("../dist/examples/dev/index.html", import.meta.url), "utf8");
  assert.match(html, /Materials/);
  assert.match(html, /Verbs/);
  assert.match(html, /Feature Lab/);
  assert.doesNotMatch(html, /github\.com\/Cruel\/nt(?:\/|\")|tests\/projects\/feature-lab/);
  assert.match(html, /Open in NovelTea/);
  assert.match(html, /Download Project/);
  assert.match(html, /View Source/);
  assert.match(html, /noveltea:\/\/import/);
  assert.match(html, /data-example-player/);

  const catalog = JSON.parse(
    await readFile(new URL("../dist/examples/dev/catalog.json", import.meta.url), "utf8"),
  );
  assert.equal(catalog.format, "noveltea.site-example-catalog");
  assert.deepEqual(
    catalog.examples.map((example) => example.id),
    ["materials", "verbs", "feature-lab"],
  );
  assert.match(catalog.examples[0].projectUrl, /\.ntproject$/);
  assert.match(catalog.examples[0].projectSha256, /^[0-9a-f]{64}$/);
  assert.equal(Object.hasOwn(catalog.examples[2], "sourceUrl"), false);
  assert.doesNotMatch(JSON.stringify(catalog), /Cruel\/nt|tests\/projects|\.ntpkg/);
});

test("development showcase stages one shared Web player for all examples", async () => {
  const root = new URL("../dist/examples/dev/assets/", import.meta.url);
  const files = await readdir(root, { recursive: true });
  const wasmFiles = files.filter((path) => path.endsWith(".wasm"));
  assert.equal(wasmFiles.length, 1);
  assert.match(wasmFiles[0], /^player\//);
  assert.equal(
    files.some((path) => /^playable\/.+\/player\..+\.(?:wasm|js|data)$/.test(path)),
    false,
  );

  for (const id of ["materials", "verbs", "feature-lab"]) {
    const launcher = await readFile(new URL(`playable/${id}/index.html`, root), "utf8");
    assert.match(launcher, /\.\.\/\.\.\/player\/player\..+\.wasm/);
    assert.match(launcher, /\.\.\/\.\.\/player\/player\..+\.js/);
  }
});

test("development showcase exposes only explicit immutable PR preview mode", async () => {
  const html = await readFile(new URL("../dist/examples/dev/index.html", import.meta.url), "utf8");
  assert.match(html, /\.get\('preview'\)/);
  assert.match(html, /examples\/dev\/preview-assets/);
  assert.match(html, /\^pr-\(\[1-9\]\[0-9\]\*\)\\\/\(\[0-9a-f\]\{40\}\)\$/);
  assert.match(html, /preview\.examples\.some/);
  assert.match(html, /projectUrl\?\.startsWith\(prefix\)/);
  assert.match(html, /playerUrl\?\.startsWith\(prefix\)/);
});

test("Cloudflare Pages headers isolate the examples surfaces", async () => {
  const headers = await readFile(new URL("../dist/_headers", import.meta.url), "utf8");
  assert.match(headers, /^\/examples$/m);
  assert.match(headers, /^\/examples\/\*$/m);
  assert.match(headers, /Cross-Origin-Opener-Policy: same-origin/);
  assert.match(headers, /Cross-Origin-Embedder-Policy: require-corp/);
  assert.match(headers, /Cross-Origin-Resource-Policy: same-origin/);
  assert.match(
    headers,
    /Permissions-Policy: cross-origin-isolated=\(self "https:\/\/noveltea\.pages\.dev"\)/,
  );
  assert.doesNotMatch(headers, /^\/\*$/m);
});

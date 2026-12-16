const previewHost = "noveltea.pages.dev";
const storageOrigin = "https://assets.noveltea.dev";
const previewPathPattern =
  /^\/examples\/dev\/preview-assets\/(pr-[1-9][0-9]*\/[0-9a-f]{40})\/([A-Za-z0-9._/-]+)$/;
const runtimePackagePattern =
  /^(\/examples(?:\/dev)?\/assets)\/(playable\/[a-z0-9-]+\/game\.[0-9a-f]{16}\.ntpkg)$/;

export function resolveRuntimePackageUpstream(path, routes) {
  const match = runtimePackagePattern.exec(path);
  if (!match || !routes || !Object.hasOwn(routes, path) || typeof routes[path] !== "string")
    return null;
  try {
    const url = new URL(routes[path]);
    const prefix =
      match[1] === "/examples/dev/assets"
        ? /^\/development\/examples\/[0-9a-f]{40}\/[0-9a-f]{40}\//
        : /^\/releases\/examples\/[A-Za-z0-9._-]+\/[0-9a-f]{40}\//;
    if (
      url.origin !== storageOrigin ||
      url.username ||
      url.password ||
      url.search ||
      url.hash ||
      !prefix.test(url.pathname) ||
      url.pathname.replace(prefix, "") !== match[2]
    )
      return null;
    return url.href;
  } catch {
    return null;
  }
}

export function resolvePreviewUpstream(requestUrl) {
  const url = new URL(requestUrl);
  if (url.hostname !== previewHost) return null;
  const match = previewPathPattern.exec(url.pathname);
  if (!match) return null;
  const relativePath = match[2];
  const segments = relativePath.split("/");
  if (segments.some((segment) => !segment || segment === "." || segment === "..")) return null;
  return `${storageOrigin}/development/example-previews/${match[1]}/${relativePath}`;
}

function upstreamHeaders(request) {
  const headers = new Headers();
  for (const name of ["Range", "If-None-Match", "If-Modified-Since"]) {
    const value = request.headers.get(name);
    if (value) headers.set(name, value);
  }
  return headers;
}

function isolatedResponse(response) {
  const headers = new Headers(response.headers);
  headers.delete("Set-Cookie");
  headers.set("Access-Control-Allow-Origin", "*");
  headers.set("Cross-Origin-Opener-Policy", "same-origin");
  headers.set("Cross-Origin-Embedder-Policy", "require-corp");
  headers.set("Cross-Origin-Resource-Policy", "cross-origin");
  headers.set("Permissions-Policy", "cross-origin-isolated=(self)");
  return new Response(response.body, {
    status: response.status,
    statusText: response.statusText,
    headers,
  });
}

export default {
  async fetch(request, env) {
    const url = new URL(request.url);
    const previewPath = url.pathname.startsWith("/examples/dev/preview-assets/");
    const upstream = resolvePreviewUpstream(request.url);
    if (previewPath) {
      if (!upstream) return new Response("Not found", { status: 404 });
      if (request.method !== "GET" && request.method !== "HEAD") {
        return new Response("Method not allowed", { status: 405, headers: { Allow: "GET, HEAD" } });
      }
      const response = await fetch(upstream, {
        method: request.method,
        headers: upstreamHeaders(request),
        redirect: "error",
      });
      return isolatedResponse(response);
    }
    // A published player must keep its checksum-bound relative package path.
    // Stream only exact, generated oversized-package routes from our R2 origin.
    const runtimePackage = runtimePackagePattern.exec(url.pathname);
    if (runtimePackage && (request.method === "GET" || request.method === "HEAD")) {
      const routesUrl = new URL(`${runtimePackage[1]}/runtime-package-routes.json`, url.origin);
      const routes = await env.ASSETS.fetch(new Request(routesUrl));
      if (routes.ok && routes.headers.get("Content-Type")?.includes("application/json")) {
        const packageUpstream = resolveRuntimePackageUpstream(url.pathname, await routes.json());
        if (packageUpstream) {
          return isolatedResponse(
            await fetch(packageUpstream, {
              method: request.method,
              headers: upstreamHeaders(request),
              redirect: "error",
            }),
          );
        }
      }
    }
    return env.ASSETS.fetch(request);
  },
};

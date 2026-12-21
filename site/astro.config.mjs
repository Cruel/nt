import { defineConfig } from "astro/config";
import starlight from "@astrojs/starlight";

const docsRenderChannel = process.env.NOVELTEA_DOCS_RENDER_CHANNEL === "latest" ? "latest" : "dev";
const docsRoot = docsRenderChannel === "latest" ? "/docs" : "/docs/dev";
const docsItem = (label, path = "") =>
  docsRenderChannel === "latest"
    ? { label, link: `/docs/${path ? `${path}/` : ""}` }
    : { label, slug: `docs/dev${path ? `/${path}` : ""}` };
const refLink = (label, path) => ({
  label,
  link: `${docsRoot}/reference/${path ? `${path}/` : ""}`,
});

const docsSidebarItems = [
  docsItem("Overview"),
  {
    label: "Guides",
    items: [
      docsItem("How NovelTea works", "guides/overview"),
      docsItem("Project structure & state", "guides/project-model"),
      docsItem("Rooms, objects & maps", "guides/world-and-objects"),
      docsItem("Stages, 2D/3D & characters", "guides/spatial-and-3d"),
      docsItem("Stage Controllers & activities", "guides/stage-controllers"),
      docsItem("Verbs, Offers & Interactions", "guides/interactions"),
      docsItem("Characters, Dialogues & Scenes", "guides/story-and-vn"),
      docsItem("Audio, speech & video", "guides/audio-and-video"),
      docsItem("Layouts, typography & localization", "guides/presentation-and-localization"),
      docsItem("Authored Tests", "guides/authored-tests"),
    ],
  },
  {
    label: "Reference",
    items: [
      docsItem("All reference topics", "reference"),
      {
        label: "Workspace files",
        collapsed: true,
        items: [
          refLink("Project manifest", "project"),
          refLink("Traits", "traits"),
          refLink("Typography", "typography"),
          refLink("Localization", "localization"),
          refLink("Tracked editor metadata", "editor"),
          refLink("Shared authoring types", "common"),
        ],
      },
      {
        label: "Record families",
        collapsed: true,
        items: [
          refLink("Assets", "records/assets"),
          refLink("Animations", "records/animations"),
          refLink("Variables", "records/variables"),
          refLink("Materials", "records/materials"),
          refLink("Layouts", "records/layouts"),
          refLink("Archetypes", "records/archetypes"),
          refLink("Characters", "records/characters"),
          refLink("Rooms", "records/rooms"),
          refLink("Stages", "records/stages"),
          refLink("Compositions", "records/compositions"),
          refLink("Motion tracks", "records/motion-tracks"),
          refLink("Interactables", "records/interactables"),
          refLink("Verbs", "records/verbs"),
          refLink("Interactions", "records/interactions"),
          refLink("Dialogues", "records/dialogues"),
          refLink("Scenes", "records/scenes"),
          refLink("Maps", "records/maps"),
          refLink("Scripts", "records/scripts"),
          refLink("Tests", "records/tests"),
        ],
      },
      {
        label: "Contracts & APIs",
        items: [
          refLink("Materials", "materials"),
          refLink("Stage Node attachments", "stage-attachments"),
          refLink("RmlUi data model", "rmlui-data-model"),
          refLink("Runtime Lua API", "lua-api"),
          refLink("Stage Controller API", "stage-controller-api"),
          refLink("CLI commands", "cli"),
        ],
      },
    ],
  },
];

const isolationHeaders = {
  "Cross-Origin-Opener-Policy": "same-origin",
  "Cross-Origin-Embedder-Policy": "require-corp",
  "Cross-Origin-Resource-Policy": "same-origin",
  "Permissions-Policy": 'cross-origin-isolated=(self "https://noveltea.pages.dev")',
};

function exampleIsolation() {
  return {
    name: "noveltea-example-isolation",
    hooks: {
      "astro:server:setup": ({ server }) => {
        server.middlewares.use((request, response, next) => {
          const pathname = new URL(request.url ?? "/", "http://localhost").pathname;
          if (pathname === "/examples" || pathname.startsWith("/examples/")) {
            for (const [name, value] of Object.entries(isolationHeaders)) {
              response.setHeader(name, value);
            }
          }
          next();
        });
      },
    },
  };
}

export default defineConfig({
  site: "https://noveltea.dev",
  output: "static",
  integrations: [
    exampleIsolation(),
    starlight({
      title: "NovelTea",
      description: "Build expressive narrative games with NovelTea.",
      customCss: ["./src/styles/tokens.css", "./src/styles/starlight.css"],
      components: {
        PageTitle: "./src/components/DocsChannelPageTitle.astro",
        SiteTitle: "./src/components/DocsSiteTitle.astro",
      },
      sidebar: [
        {
          label: docsRenderChannel === "latest" ? "Latest" : "Development",
          items: docsSidebarItems,
        },
      ],
      social: [
        {
          icon: "github",
          label: "GitHub",
          href: "https://github.com/Cruel/nt",
        },
      ],
    }),
  ],
});

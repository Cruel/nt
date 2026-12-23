# Public examples

How the Projects in the public [noveltea-examples](https://github.com/Cruel/noveltea-examples) repository,
together with Feature Lab, are checked against the current CLI and Web player and handed to the Website.
How the site shows and stores them is in [`site/README.md`](../../site/README.md).

## How it works

1. `examples/noveltea-examples.revision` holds the one public commit that this checkout accepts.
2. `scripts/qualify-examples.mjs` takes a clean checkout of exactly that commit, plus the CLI and threaded Web
   player from the same Build.
3. It runs the public repository's `scripts/build-examples.mjs` twice: for the public examples, and for a
   temporary copy of Feature Lab. Each Project is validated, exported, imported and validated again, then
   exported for the Web.
4. It checks every file size and hash, and that both runs used the same tools. It then writes one folder with
   a `noveltea.publication-catalog`, one shared player, and the files of each example.

| Used by | How |
| --- | --- |
| Build, job `examples` | Runs on every Build and uploads `noveltea-development-examples`, which the site uses for `/examples/dev` |
| Release | Runs again with the files being released and the pin from the tagged commit. Publishes `noveltea-examples-<tag>.zip` for `/examples` |
| Pull request previews in the public repository | That repository's own workflows, with a published [development snapshot](DEVELOPMENT_SNAPSHOTS.md). They do not use this pin |

## Common tasks

### Run it locally

```sh
bash scripts/qualify-examples-local.sh
```

It builds the host CLI and the release Web player of the current checkout, then writes `build/site-examples`.
It needs `VCPKG_ROOT`, the Emscripten SDK, and a clean public checkout at the pinned commit in
`~/dev/noveltea-examples`. Set `NOVELTEA_EXAMPLES_ROOT` or `NOVELTEA_EXAMPLES_OUTPUT_ROOT` to use other
folders, or `NOVELTEA_CLI` to reuse a CLI. `scripts/run-site.sh` runs it before starting the site.

For changes to the script alone, run `node --test tests/ci/examples_qualification_tests.mjs`. That checks the
catalog rules, not real exports.

### Move the pin

`examples-pin.yml` checks the public `main` branch every day. When it moved, the workflow opens or updates one
pull request that changes only the pin, and starts a Build on it. By hand:

1. Fix and push the public repository first.
2. Change `examples/noveltea-examples.revision`.
3. Run the local check above.

A failed `examples` job means that the pin must not merge. If a Project format change breaks the public
examples, update them and move the pin. Do not add a reader for the old format.

### Change the Feature Lab entry

Feature Lab is one entry, whatever stations it contains. It is exported with its own `web-threaded` profile.
Its GLB, VRM and VRMA models are downloaded into the temporary copy from the pins in
`tests/assets/models.lock.json`. The player must support `spatial-3d`, `model-3d`, `model-3d-ozz` and
`model-3d-vrm`.

## Rules

- Keep the commit only in the pin file. Never build from the public `main` branch directly.
- `nt` runs code from the public repository, so its checkout must hold no credentials. The public repository
  never needs access to `nt`.
- The site must use the catalog from Build. It must not build the examples again.
- The site never publishes Feature Lab's private repository path, and never offers `.ntpkg` files as
  downloads. Players download the `.ntproject`.
- A successful export does not prove that the game starts. The site's browser tests check that.
- Uncommitted Feature Lab edits are fine locally. Only a clean CI checkout proves which revision was published.

<!-- not-in-repo: build/ scripts/build-examples.mjs -->

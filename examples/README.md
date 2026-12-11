# External example Project integration

The standalone [noveltea-examples](https://github.com/Cruel/noveltea-examples)
repository is intentionally versioned independently. This tree contains only
the exact commit pin in `noveltea-examples.revision`; do not copy its projects
into `nt` or silently change the pin to an unqualified commit.

The commit recorded in `noveltea-examples.revision` is the single source of
truth for the pinned external examples revision (do not duplicate the hash
here). The pinned checkout must contain canonical YAML example Projects that
validate, compile, and export cleanly with the current NovelTea CLI and
canonical threaded Web player.

When advancing `noveltea-examples.revision`, update and test upstream first,
then update the revision file and run `scripts/qualify-examples-local.sh` with
the exact current NovelTea toolchain and a clean examples checkout. Keep
independently authored Lua, RML, RCSS, shaders, assets (including data JSON),
and machine formats such as `examples.json` unchanged.

`scripts/qualify-examples.mjs` rejects a pinned checkout with missing YAML
owners or residual JSON authoring files before invoking its builder.

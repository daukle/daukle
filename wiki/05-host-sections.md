# 5. Settings for one system

**A setting that holds on one operating system only stands in a section named after it**, inside
the table it changes. The rest of `daukle.toml` stays true everywhere, and one file builds the
project on every machine.

**Sections need daukle `0.27.0`.** An older one takes a section for a setting of that name. Plugins
that refuse a key they do not know, such as `cmake` and `node`, stop and name it, and so does
`tasks`. `java` ignores it without a word, and the build lacks the setting. So move the wrapper's pin
to `0.27.0` or later in the commit that writes the first section.

```toml
[[toolchains.cmake.targets]]
name = "app"
kind = "executable"
sources = ["src/app.c"]
"on windows".compileOptions = ["/W4", "/WX"]
"on linux, macos".compileOptions = ["-Wall", "-Wextra", "-Werror"]
"on linux".systemLinks = ["dl"]
```

A section with several keys can have a header of its own. It is the same section:

```toml
[toolchains.cmake.targets."on linux"]
systemLinks = ["dl"]
defines = ["_GNU_SOURCE"]
```

The key is quoted because it holds a space. daukle reserves every key that starts with `on` and a
space, so a misspelled one is refused and never passed on as a setting. So are `"On windows"` and the
unquoted `on.windows`. A table called `on-windows` may be a name of your own, so it is kept, and
daukle tells you how a section is written.

**A key of your own cannot start with `on` and a space**, not even a script's name: `"on start"` needs
another one. `daukle migrate` ends with exit code 4 on a project that has such a script, and leaves
the old build as it was. Rename the script first.

## What a section can name

| part | names |
| --- | --- |
| system | `windows`, `linux`, `macos` |
| architecture | `x86_64`, `aarch64`, `x86` |

A host is a system, an architecture, or a system and then an architecture: `on linux aarch64`.
Several are separated by a comma and a space, and the section applies when any of them does:
`on windows, macos aarch64`. There is no `not`: name the hosts it applies on.

**A compiler cannot be named.** Which compiler builds is known only after the build was configured,
and daukle merges sections before that. So `"on windows"` gives `/W4` to EVERY Windows build, and a
MinGW or clang build on Windows fails on it. An option that belongs to a compiler belongs to a key
of the plugin that runs it.

**The architecture is that of the daukle that runs**, not of the processor. No Windows ARM binary is
released, so an x86_64 daukle running on ARM Windows reads the sections for `x86_64`.

**The host is the machine that builds.** Building for another machine is not served by a section.

A C library (`gnu`, `musl`) is not served yet, and `on linux musl` is refused saying so.

## How a section is merged

| the table and the section hold | the result |
| --- | --- |
| two lists | the section's entries after the table's |
| two tables | merged key by key by these same rules |
| two plain values, or nothing in the table | the section's |
| two different kinds | refused |

**Nothing removes an entry from a list**, so write in the table only what is true on every host. A
list that shares nothing stands whole in each section, with no such key in the table.

Where several sections apply, the ones naming fewer facts are merged first: `on linux`, then
`on linux aarch64`. Sections naming equally many are merged in the order of the file, and are
refused where they set one plain value differently, because neither is the more exact one.

**Between two such sections, that of an outer table comes before that of a table inside it**, wherever
they stand in the file: `[toolchains."on linux".cmake]` adds its entries ahead of `[toolchains.cmake."on linux"]`. This
matters for lists whose order counts, such as include directories. Write both in one table to choose.

A `daukle.lua` runs after the merge, so it sees the settings of this host and still has the last
word. It writes no sections itself: it asks `daukle.host`.

## Where a section may stand

In `toolchains`, `publish`, `tasks` and `modules`, and in any table below them. So a toolchain that
exists on one system only is `[toolchains."on windows".signer]`.

These are refused:

- **a section at the root**: a project has one name and one version on every host;
- **a section in `plugins`, `resolvers` or `sources`**: a pin that differs by host is checked only on
  the host that uses it;
- **`toolchain` and `dir` that differ by host**: they decide which plugin owns a toolchain and where
  its files are;
- **a section inside a section**: name both facts in one key.

All of this is checked for every host on every run, so a mistake in the Windows part is found on
Linux. **A plugin's own keys are not**: a misspelled `compileOptoins` in `"on windows"` is refused
by the plugin, and only on Windows. Build on every system you support in CI.

## Seeing what applies

`daukle config print` prints the merged manifest, then what applied and what did not:

```
daukle: sections, for linux x86_64
  toolchains.cmake.targets "app": on linux, macos; on linux (not: on windows)
```

`daukle config print --on windows` prints what a Windows machine reads. A part left out is this
machine's, and `--on "windows x86_64"` names both. It is a view: nothing is built for that host.

## A toolchain that resolves dependencies

What `--resolve` finds is committed in `daukle/<toolchain>/`, one answer for every host. A toolchain
that holds a section could resolve differently on each, and the last machine to resolve would
overwrite the others, so **a resolve refuses to write the committed file of a toolchain that holds a
section**, whatever that section sets.

This concerns the toolchains that write their own pins: `gradle`, `npm`, `pnpm` and `maven`. **They can
hardly use sections today.** With a section on one of them an ordinary build works, and only
`--resolve` is refused, so the section has to be taken out for the resolve and put back after it. The
toolchains that write no pins, such as `cmake`, `java` and `node`, are free to use sections, also in a
project that has one of the four.

## Next

Back to [[daukle/01-first-project]].

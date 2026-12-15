# daukle: design brief

**What it is:** a build tool where every language is a plugin, pinned by its hash.

**For:** a developer with a project in more than one language. After one look they know they can run it without
installing it, and where the guide is.

**Tone:** precise, confident, plain. Never grand, never academic, never defensive.

**References**

- [uv](https://github.com/astral-sh/uv): one sentence, then proof, then highlights, then the install.
- [just](https://github.com/casey/just): a small tool whose README shows real commands early.
- [Earthly](https://github.com/earthly/earthly): says "It's like Docker for builds", one comparison that explains the tool.

**Its own:** nothing to install. The wrapper in the repo fetches the exact pinned version and checks it first.

**Must not look like:** a build tool page that opens with a comparison table against every competitor.

**Accent:** `#9a3412`, rust red. **Interfaces:** command line, docs site, generated README.

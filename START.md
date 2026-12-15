A release ships three platform binaries plus a **wrapper**, so a project never needs an installed
daukle. Commit the wrapper and its pin and the first run fetches the exact version the pin names,
verifying it against a sha256 before running it:

```sh
./daukle sync
```

That closes the bootstrap daukle otherwise has: before it, a project using daukle to avoid
installing CMake had to install CMake to build daukle.

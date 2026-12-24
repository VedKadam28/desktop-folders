# Contributing

- **Bugs:** open an issue with your Windows version, display scaling, number of screens, and the steps that cause it.
- **Code:** everything is in `src/main.cpp`. Run `clang-format -i src/main.cpp` before you commit, and make sure the self-test ends with `RESULT: ALL PASSED`.
- **Never lose a file.** Code that moves files must go through `moveItems`, and must never overwrite or delete anything a person put in a folder.
- **Stay idle when idle.** No polling and no repeating timers.

## Making a release

1. Change both version numbers in `src/version.h` and add an entry to `CHANGELOG.md`.
2. Commit, then create a release on GitHub with a new matching tag, such as `v1.0.0`.
3. GitHub Actions builds the installer and attaches it to the release within a few minutes.

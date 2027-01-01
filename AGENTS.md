This is a Blood package (`package.blood` + `.blood` files).
Run `blood guide` for syntax/laws, `blood guide std` for typed stdlib signatures, and `blood guide list` for all topics.
Run `blood check` and `blood test` after edits (both auto-sync disk).
The package is at the root, the sources in `src/`, the C files in `src/native/`. Build, tests and rules are in `CONTRIBUTING.md`.
A change in `src/` needs the programs in `bin/` rebuilt with `bash scripts/build.sh`, on Linux.

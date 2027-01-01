# Contributing

Everyone is welcome to report bugs, suggest ideas and send pull requests. Please follow the [code of conduct](CODE_OF_CONDUCT.md).

## Report a bug or suggest an idea

[Open an issue](https://github.com/Maraco91/bloodsocket/issues/new/choose) and fill in the form. Leave the secret out of the settings you paste. Security problems go through [SECURITY.md](SECURITY.md), never through an issue.

## Send a pull request

1. For anything bigger than a small fix, open an issue first, so that no work is wasted.
2. Fork the repository and make a branch from `main`.
3. Make one change at a time, with its test. [Build](#build) and [test](#test) it.
4. Open the pull request and fill in the template. The tests run by themselves. If it is your first one, the maintainer has to start them.
5. [@Maraco91](https://github.com/Maraco91) reviews it and merges it.

`main` is protected: changes get in only through a pull request with all the tests green, and only the maintainer can merge. Each pull request becomes one commit, and its title becomes the message: write it in English, start with a verb and say what changes.

What you send is published under the [MIT license](LICENSE) of the project.

## Build

You need x86-64 Linux, [Blood](https://github.com/anomalyco/blood) 0.0.30, a C compiler, the Linux headers and the OpenSSL 3 development files (`libssl-dev`):

```bash
bash scripts/build.sh
```

It checks the Blood code, runs the unit tests and writes `bin/bloodsocket`, `bin/launcher` and their checksums. If you change `src/`, commit all three.

The two programs are in the repository so that the server starts without the Blood compiler, a 136 MB download. You do not have to trust them: at every change GitHub builds them again from the source and compares them. On Ubuntu 24.04, with Blood 0.0.30, LLVM 20 (`libllvm20`), Clang 18.1.3, GCC 13.3.0 and the headers of OpenSSL 3.0.13, a rebuild gives the same bytes. Only the compiler's own version stamp may differ.

`up.sh` starts the published image. To try your own programs with it, run `docker compose build` first.

## Test

The tests need Node.js 22, the OpenSSL command line tool and a hard limit of at least 300,000 open files (`ulimit -Hn`):

```bash
npm ci --ignore-scripts
npm run test:protocol     # handshake, certificates, signatures, ordering
npm run test:stability    # overload, frozen and killed workers, limits, atomic publishing, restarts
npm run test:native       # the C files on their own: shared ring, partial and failed sends
npm run test:docker       # the image: privileges, delivery, restart, stop. Needs kernel TLS
LARAVEL_APP=/path/to/laravel npm run test:laravel   # needs PHP and a Laravel 12 test app
```

- One stability test: `bash tests/run.sh stability flood`. Each name is a function in `tests/stability.mjs`.
- On the compact profile with io_uring: `bash scripts/with-ktls.sh bash tests/run.sh protocol`. It needs [kernel TLS](docs/deployment.md#kernel-tls).
- The `renew` test needs kernel TLS too.
- The `restart` test uses a systemd user service and is skipped where there is none.
- `tests/laravel-app.php` logs in test users without a password. Never deploy it.

## Find your way

```
bin/          the server, ready to run
src/          its source: Blood, and C in src/native/
laravel/      installer and files for a Laravel app
docs/         documentation
deploy/       systemd unit
scripts/      build
tests/        protocol, stability, Docker and Laravel tests
benchmarks/   comparison with other servers, with the raw data
website/      landing page and guide
brand/        logo, colours and figures
trailer/      the film, written in Blood too
```

[How it works](docs/architecture.md) explains the design and what each source file does. A few rules keep it simple:

- The logic goes in Blood. C is only for OpenSSL and the kernel.
- A fix comes with a test that fails without it.
- A new setting comes with a line in [configuration](docs/configuration.md), and any visible change with one in the [changelog](CHANGELOG.md).
- `clang-format -i src/native/*.[ch]` formats the C files.

## Releases

Versions follow [Semantic Versioning](https://semver.org). Before 1.0.0 a minor version may break something, and the [changelog](CHANGELOG.md) says what.

The number is in `package.blood`, `package.json`, `package-lock.json`, `compose.yaml` and `src/native/launcher.c`. The maintainer updates it with the changelog, rebuilds `bin/`, and tags the merged commit with it, for example `v0.1.0`.

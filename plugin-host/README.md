# WanMusicPluginHost

Each process runs one source plugin in a dedicated QuickJS-NG runtime and
communicates with Core over a local channel. The host supports the mygo-music
plugin API, including the JavaScript standard library, timers, `fetch` and
related web APIs, `console` and `host`.

## Run

```
WanMusicPluginHost --plugin <dir> --data <dir> --socket <name> [--challenge]
                   [--broker-port N] [--erased <file>] [--language en|zh-CN]
WanMusicPluginHost --erase <in.ts> --erase-out <out.js>
```

| | |
| --- | --- |
| `--plugin <dir>` | absolute path of the verified package folder |
| `--data <dir>` | absolute path of the plugin's own data folder, made 0700 |
| `--socket <name>` | the private local socket Core is listening on |
| `--challenge` | read 32 bytes of one-use nonce from stdin; echoed back in the hello |
| `--broker-port N` | Linux: app-wide SOCKS5 proxy `127.0.0.1:N`, user `wanmusic`, password `LinuxNetwork::password(nonce)` |
| `--erased <file>` | a TypeScript entry Core erased in its own turn, to compile under the `.ts` name |
| `--language` | what `host.language()` and `host.t()` answer, `en` or `zh-CN` |
| `--erase` | one-shot mode: erase one TypeScript file, write the JavaScript, exit |

Exit codes: `0` on shutdown or disconnect, `2` when the package or engine
couldn't start (a hello failure), `3` when a frame couldn't be read or written,
`4` when a one-shot erase failed (one line on stderr).

## The channel

Every frame is a CBOR map behind a 4-byte big-endian length (8 MiB at most, 32
requests in flight at most). Ids of requests are Core's; ids of service
requests the host's. A frame of an unknown type is ignored; a frame that can't
be read ends the host with exit 3. The shapes are in
[`Channel.h`](Channel.h); protocol version 2:

| Host → Core | Core answers |
| --- | --- |
| `hello {protocol, nonce, id, exports, playback}` once the module is loaded | |
| `request` answered with `result {id, ok:true, value}` / `{id, ok:false, error, message}` | |
| `log {id, requestId, level}` — what was logged stays in the host | |
| `openURL {id, url}` | `urlResult {id, ok, message?}` |
| `webSignIn {id, url, cookiesOf, until, userAgent}` | `webSignInResult {id, cookie}` or `{id, error}` |
| `waitForRedirect {id, port, path, timeout, page}` | `redirectResult {id, query}` or `{id, error}` |
| `spawn {id, command, args}` | `spawnResult {id, ok:true, pid}` or `{id, ok:false, message}` |
| `signInPrompt {prompt:{qr, text}}`, `spawnWrite/Close/Kill {pid}` | no reply |

| Core → Host | |
| --- | --- |
| `configure {settings, language, granted}` | first, before the hello; again whenever the listener changes something |
| `request {id, method, args?, timeoutMs?}` | the default timeout is 30 s |
| `cancel {id}`, `shutdown` | |
| the four results above, and `spawnLine {pid, line}` (the last with `line` null), `spawnExit {pid, code}`, `spawnStderr {pid, tail}` | |

An error's `code` is the plugin's own (`signIn`, `setup`, `unavailable`,
`unsupported`, or "" for anything else) or one of the host's (`unsupported`,
`timeout`, `interrupt`, `engine`, `cancel`).

## The runtime

One module, evaluated once; its exports (all but `default`) are what it does.
Top-level `await` may hold the hello until it settles. The engine holds 256
MiB and a 1 MiB stack, cannot block, and has no `eval` or `Function`; imports
are refused — a plugin is a single file. Each synchronous run carries a 1 s
deadline: when it trips, every request in flight ends as `interrupt` and the
engine stays for the next one. An out-of-memory or stack failure ends the one
request as `engine` and the engine stays too; an unhandled rejection is
discarded.

A `.ts` entry is type-erased to the JavaScript it already holds, as Node's
strip-only loader does: nothing moves, so a stack trace names the TypeScript.
What would lose code that runs — an enum, a namespace with values, a parameter
property — is refused, with the name of what and where it is. The eraser runs
ts-blank-space and TypeScript from resources inside the binary, in a runtime
of its own that is freed before the plugin's exists.

The plugin's data folder holds `storage.json`, written whole under a
temporary name and renamed, so a crash leaves the last one. On Linux the host
runs inside Landlock (writes only under the data folder) and seccomp (no
process start, no sockets but the broker's); the macOS and Windows process
boundaries are Core's to draw.

## Tests

```
cmake -S plugin-host -B build/dev-host -G Ninja -DCMAKE_PREFIX_PATH="$QT"
cmake --build build/dev-host
ctest --test-dir build/dev-host --output-on-failure
```

`wan_test_sourceruntime` runs a fake Core against the real host binary: the
handshake, the calls, the errors, the storage, the settings and translations,
the crypto against OpenSSL-derived vectors, the sign-in services, the spawn
matrix, the turn discipline (interrupt, timeout, cancel, shutdown), the memory
limit, and the TypeScript paths, erased in the host and in the one-shot mode.

## Third parties

QuickJS-NG v0.18.0, pinned by digest in `vendor/`, engines four C files only.
The type eraser embeds [ts-blank-space](https://github.com/bloomberg/ts-blank-space)
and [TypeScript](https://www.typescriptlang.org/) (Apache 2.0), whose licenses
ship with the installed host under `share/WanMusic/licenses`.

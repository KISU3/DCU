# launchd

`launchd` is a Linux daemon for starting and supervising configured child processes. It runs in the foreground under `systemd`; `systemd` supervises the daemon, while `launchd` supervises the processes it starts.

## Current implementation

- Linux `epoll` event loop and `signalfd` handling for `SIGTERM` and `SIGINT`.
- Child process monitoring with `pidfd_open()` and `epoll`.
- Process startup through `fork()` and `execve()` with a close-on-exec error pipe.
- Child signal-state, standard-I/O, working-directory, credentials, and file-descriptor setup.
- Automatic restart after a child exits and graceful daemon shutdown.
- A C-based application registry; no application is enabled by default.

## Configure a managed process

Add an application configuration and register it in `app_registry` in `src/main.c`. Configure its executable path, arguments, optional environment, working directory, standard-I/O paths, and optional group/user credentials.

A `NULL` standard-I/O path inherits the corresponding daemon stream. The standard input can be redirected to `/dev/null` when interactive input is not required.

## Build

```sh
cmake -S . -B build
cmake --build build
```

The daemon requires Linux 5.3 or newer with `pidfd_open()` support.

## Run

```sh
./build/launchd
```

The daemon starts each registered process. If a managed process exits, `launchd` schedules it for automatic restart using the current provisional fixed 5-second delay. With the default empty registry, the daemon starts without launching child processes.

## Implementation notes

- The restart timer currently uses a **provisional fixed 5-second delay** (`RESTART_DELAY_MS`); the final restart policy remains open for design discussion.
- The child setup supports direct `setgid()` and `setuid()` transitions when configured. Supplementary-group initialization and non-root privilege policy remain future work.
- IPC and runtime configuration-file parsing are not implemented.

See [ARCHITECTURE.md](ARCHITECTURE.md) for the design and remaining decisions.

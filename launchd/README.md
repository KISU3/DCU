# launchd

`launchd` is a Linux daemon for starting and supervising configured child processes. It runs in the foreground under `systemd`; `systemd` supervises the daemon, while `launchd` supervises the processes it starts.

## Current implementation

- Linux `epoll` event loop and `signalfd` handling for `SIGTERM` and `SIGINT`.
- Child process monitoring with `pidfd_open()` and `epoll`.
- Process startup through `fork()` and `execve()` with a close-on-exec error pipe.
- Child signal-state, standard-I/O, working-directory, credentials, and file-descriptor setup.
- 100ms process monitoring, duplicate-instance recovery, and graceful daemon shutdown.
- A C-based static application registry; diagd is currently registered.
- Internal implementation split across `child.c`, `proc_scan.c`, and `supervisor.c`; shared internal contracts are in `launchd_internal.h`.
- CTest lifecycle coverage for startup, duplicate-instance recovery, and graceful shutdown.

## Configure a managed process

Add an application configuration and register it in `app_registry` in `src/main.c`. Configure its executable path, arguments, optional environment, working directory, standard-I/O paths, and optional group/user credentials.

A `NULL` standard-I/O path inherits the corresponding daemon stream. The standard input can be redirected to `/dev/null` when interactive input is not required.

## Build

```sh
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
```

The daemon requires Linux 5.3 or newer with `pidfd_open()` support.

## Run

```sh
./build/launchd
```

The daemon checks registered applications every 100ms and starts an application when no matching process exists. Duplicate instances are terminated together; after their exit is confirmed, one instance is started on a subsequent monitor cycle. With the default empty registry, the daemon starts without launching child processes.

## Implementation notes

- Restart decisions are centralized in the 100ms process monitor; startup failures and tracked-child exits apply a per-app 1000ms retry backoff.
- The child setup supports direct `setgid()` and `setuid()` transitions when configured. Supplementary-group initialization and non-root privilege policy remain future work.
- IPC and runtime configuration-file parsing are not implemented.

See [SPEC.md](SPEC.md) for the source-aligned implementation specification.

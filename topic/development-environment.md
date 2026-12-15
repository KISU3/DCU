# DCU persistent Ubuntu development workspace

## Purpose

Keep the DCU development checkout and build outputs outside /tmp, and run a bounded build/self-check through systemd at every Ubuntu boot. This workspace is separate from the installed production launchd/diagd service.

## Persistent layout

- /opt/dcu-dev/source: Git checkout, owned by the selected development login.
- /opt/dcu-dev/build/diagd: diagd CMake build tree.
- /opt/dcu-dev/build/launchd: launchd CMake build tree.
- /opt/dcu-dev/bin: persistent development binaries.
- /var/lib/dcu-test: test-only state and fixtures; never the production resetreason directory.
- /var/log/dcu-test: reserved for test logs. The boot check currently writes to the systemd journal.

All paths above survive ordinary system reboots. /tmp is not used for persistent source or build artifacts.

## Boot service

The installer creates and enables dcu-dev-boot-check.service from systemd/dcu-dev-boot-check.service.in.

- Unit type: oneshot, with RemainAfterExit=yes.
- Runs as the selected non-root development user and primary group.
- At boot it configures and builds diagd and launchd, then runs diagd --self-test.
- DIAGD_ENABLE_REAL_REBOOT=OFF and DIAGD_HELPER_ENABLE_REAL_REBOOT=OFF are forced by the boot-check script.
- Writes are limited by systemd to /opt/dcu-dev/build and /opt/dcu-dev/bin.
- Output is collected by the systemd journal.
- It does not fetch from the network at boot, modify the production service, start a network listener, or issue a reboot request.
- A failed build/self-test causes the oneshot unit to fail visibly; it does not claim the development daemon is running.

The diagd CMake output directory is configurable through DIAGD_OUTPUT_DIRECTORY, preserving the existing default output path while allowing persistent binaries under /opt/dcu-dev/bin.

## Installation

Run the installer as root and provide an existing non-root Linux login. Optionally pass the Git ref to clone; the default is main.

    sudo bash devops/install-dcu-dev-env.sh <LINUX_USER> [GIT_REF]

The installer:
1. Creates the persistent directories with separate ownership.
2. Clones the requested repository ref only when the checkout does not already exist.
3. Refuses to overwrite a non-Git path or recursively change ownership of an existing checkout.
4. Renders and installs the systemd unit.
5. Reloads systemd, enables the unit for future boots, and starts it immediately for verification.

To inspect the service:

    systemctl status dcu-dev-boot-check.service
    journalctl -u dcu-dev-boot-check.service -b --no-pager

## Separation from production

- Existing dcu-launchd.service and its production binary paths remain unchanged.
- Do not enable the existing dcu-diagd-test.service as a substitute: the currently installed unit is a legacy test unit pointing at /usr/local/libexec/dcu/diagd, not the persistent development build.
- A continuously running development diagd requires a separately compiled test helper, isolated helper authorization, isolated marker storage, and a dedicated port. This boot-check service deliberately does not start that daemon.
- Actual reboot remains unavailable in the development build and is not part of boot-time verification.
- CTest integration tests that require root remain an explicit manual verification step; the boot service runs the unprivileged protocol self-test only.

## Verification criteria

- Source and build directories exist under /opt/dcu-dev and remain after reboot.
- dcu-dev-boot-check.service is enabled.
- After a boot, service state is active (exited) and journal contains the source commit, successful CMake builds, and diagd: protocol self-test passed.
- Production dcu-launchd.service remains active and unchanged.

# systemd SPEC

> 기준: `systemd/` 아래 저장소 추적 unit 및 drop-in 파일
> 갱신일: 2026-12-16

## 1. 목적과 책임

이 모듈은 Linux systemd가 DCU 런타임의 시작, 부팅 연동, 재시작 및 종료를 관리하는 unit 정의를 제공한다. systemd는 launchd를 실행·감독하며, 개별 diagd 프로세스의 중복 탐지와 복구는 launchd가 담당한다.

## 2. 저장소 파일 목록

| 파일 | 저장소상 역할 |
|---|---|
| `dcu.service` | /opt/dcu 통합 런타임을 실행하는 현재 운영 기준 unit |
| `dcu-launchd.service` | 이전 /usr/local/libexec 배치 및 제한 권한 모델의 legacy unit |
| `dcu.service.d/20-opt-state.conf` | 저장소에 남아 있는 과거 writable path drop-in |
| `dcu.service.d/30-helper-capabilities.conf` | 저장소에 남아 있는 과거 capability drop-in |

저장소에는 `dcu.service`, legacy `dcu-launchd.service`, 과거 drop-in 파일이 남아 있다. 그러나 `topic/opt-dcu-runtime.md`의 2026-12-16 운영 전환 기록은 drop-in 없는 단일 `/etc/systemd/system/dcu.service` 구성을 확인했다. 저장소에 legacy 파일이 존재한다는 사실을 운영 활성 상태로 해석하지 않는다. 이 문서 갱신 시점의 운영 상태를 새로 조회한 것은 아니다.

## 3. 현재 통합 unit: dcu.service

### Unit

- Description: DCU unified runtime (launchd and diagd)
- network-online.target 이후 시작하고 해당 target을 Wants로 요청한다.
- Documentation은 GitHub DCU 저장소를 가리킨다.

### Service

| 설정 | 값 | 의미 |
|---|---|---|
| Type | simple | ExecStart 프로세스를 주 서비스로 취급 |
| User/Group | dcu-diagd | 전용 서비스 계정 |
| WorkingDirectory | /opt/dcu/bin | 런타임 바이너리 디렉터리 |
| ExecStart | /opt/dcu/bin/launchd | supervisor 실행 |
| Restart | on-failure | 실패 종료 시 재시작 |
| RestartSec | 2 | 재시작 대기 |
| TimeoutStopSec | 10s | systemd stop 제한 |
| KillMode | mixed | main process 및 cgroup 종료 정책 |
| UMask | 0077 | 새 파일 기본 권한 제한 |
| EnvironmentFile | -/opt/dcu/config/diagd.env | 선택적 런타임 환경 설정 |
| StandardOutput/Error | journal | journald 수집 |
| PrivateTmp/PrivateDevices | true | 전용 tmp 및 device namespace |
| ProtectSystem/Home/KernelTunables/KernelModules/ControlGroups | strict/true | filesystem 및 kernel 영역 보호 |
| LockPersonality/RestrictRealtime | true | 실행 환경 제한 |
| RestrictAddressFamilies | AF_UNIX AF_INET AF_INET6 | 허용 주소 계열 |
| NoNewPrivileges | no | setuid helper privilege transition 허용 |
| CapabilityBoundingSet | CAP_SYS_BOOT CAP_SETUID CAP_SETGID CAP_CHOWN | 필요한 capability 제한 |
| AmbientCapabilities | empty | ambient capability 미부여 |
| ReadWritePaths | /opt/dcu/state | 쓰기 허용 상태 디렉터리 |

Install target은 multi-user.target이다.

## 4. drop-in 정의

### 4.1 20-opt-state.conf

`ReadWritePaths=`로 기존 목록을 초기화한 뒤 `/opt/dcu/state`만 다시 지정한다. unit 본문과 중복될 수 있으므로 운영 호스트에서 적용한다면 `systemctl cat dcu.service` 및 `systemctl show`로 effective property를 확인한다.

### 4.2 30-helper-capabilities.conf

CapabilityBoundingSet을 `CAP_SYS_BOOT CAP_SETUID CAP_SETGID CAP_CHOWN`으로 지정한다. 현재 unit 본문에도 같은 capability set이 있다. drop-in은 중복 정의이므로 최종 구성에서 필요한지 검토 대상이다.

## 5. legacy unit: dcu-launchd.service

이 파일은 이전 배포 경로 `/usr/local/libexec/dcu-launchd/launchd`를 실행한다.

- User/Group은 dcu-diagd
- Environment는 loopback bind/allow-list, TCP 47000, `DIAGD_DRY_RUN=1`
- NoNewPrivileges=true
- CapabilityBoundingSet empty
- Restart=on-failure, RestartSec=2
- PrivateTmp/PrivateDevices 및 보호 설정 활성화

이 권한 모델은 setuid reboot helper의 privilege transition을 허용하는 현재 `dcu.service` 모델과 다르다. 두 unit을 동시에 enable하여 같은 런타임을 중복 실행하지 않는다. 현재 운영 이력은 `dcu.service` 단일 실행을 기준으로 한다.

## 6. 런타임 배치 아키텍처

### 6.1 프로세스 토폴로지

```text
systemd: dcu.service
  └─ /opt/dcu/bin/launchd
       └─ /opt/dcu/bin/diagd
            └─ /opt/dcu/bin/dcu-diagd-reboot-helper (요청 시)
```

이 토폴로지는 운영 배치의 경계 설명이다. systemd는 launchd만 주 프로세스로 실행·감독한다. launchd는 정적 registry의 diagd 프로세스 생명주기를 관리한다. diagd는 TCP/DCU1 요청을 처리하고 고정 action이 필요한 경우에만 privileged helper를 실행한다. helper는 인증·replay·보호 상태 파일 및 reboot syscall을 담당한다. 각 실행 모듈의 내부 알고리즘과 IPC 계약은 각 모듈 SPEC에서 정의한다.

### 6.2 파일시스템 배치 계약

| 경로 | 운영 역할 |
|---|---|
| `/opt/dcu/bin/` | launchd, diagd, dcu-diagd-reboot-helper |
| `/opt/dcu/src/` | Git 작업 트리 |
| `/opt/dcu/build/` | CMake build trees |
| `/opt/dcu/config/` | root 전용 환경 설정 및 HMAC secret |
| `/opt/dcu/state/` | root 전용 replay 및 resetreason 상태 |
| `/opt/dcu/logs/` | 선택적 파일 로그; 기본 로그는 journald |

launchd는 `/proc/self/exe`로 자신의 실제 경로를 확인해 sibling `diagd`를 찾으므로 두 실행 파일은 같은 bin 디렉터리에 있어야 한다. helper 경로 및 secret/replay/resetreason 경로는 CMake compile definition과 운영 빌드 설정이 일치해야 한다.

### 6.3 모듈 간 권한 경계

- systemd는 전용 `dcu-diagd` 계정으로 launchd를 실행하고 필요한 capability bounding set을 적용한다.
- launchd는 자식 프로세스 생명주기만 관리하며 privileged helper action을 호출하지 않는다.
- diagd는 root 소유·전용 그룹 실행 권한의 setuid helper를 절대 경로로 실행한다.
- helper는 고정 action만 허용하며 임의 셸 또는 임의 경로를 실행하지 않는다.
- secret과 상태 파일의 권한 검증은 helper가 수행한다. diagd는 resetreason marker 파일을 직접 읽거나 삭제하지 않는다.

이 배치 및 운영 구조는 `topic/opt-dcu-runtime.md`의 아키텍처를 본 SPEC에 통합한 현재 기준이다. 해당 토픽은 전환 이력과 운영 작업 기록을 보존하는 참고 자료로 유지한다.

## 7. 운영 계약 및 배포 불변조건

운영 기준은 `topic/opt-dcu-runtime.md`에 기록된 2026-12-16 전환 결과다. 이는 해당 시점의 확인 기록이며 현재 호스트 상태를 실시간 보증하지 않는다.

- 운영 unit은 `/etc/systemd/system/dcu.service` 하나이며 `ExecStart=/opt/dcu/bin/launchd`다. `dcu-launchd.service`와 과거 drop-in은 저장소에 남아 있지만 운영에서는 제거된 것으로 기록되어 있다.
- `User=Group=dcu-diagd`, `WorkingDirectory=/opt/dcu/bin`, `EnvironmentFile=-/opt/dcu/config/diagd.env`를 사용한다. host별 bind/allow-list 값은 해당 로컬 환경 파일에만 둔다.
- 운영 로그는 journald를 기본으로 사용한다. writable state 경로는 `/opt/dcu/state`로 제한한다.
- helper의 setuid privilege transition을 위해 `NoNewPrivileges=no`를 유지한다. `CapabilityBoundingSet`은 `CAP_SYS_BOOT CAP_SETUID CAP_SETGID CAP_CHOWN`으로 제한하고 `AmbientCapabilities`는 비운다. 이 권한은 helper 소유권·mode와 함께 검증해야 한다.
- `PrivateTmp`, `PrivateDevices`, `ProtectSystem`, `ProtectHome`, kernel/control-group 보호, `RestrictAddressFamilies` 등 unit sandbox 설정을 임의로 완화하지 않는다. 변경 시 실제 helper 동작과 필요한 경로 접근을 함께 검증한다.
- `Restart=on-failure`, `RestartSec=2`, `TimeoutStopSec=10s`, `KillMode=mixed`, `UMask=0077`을 현재 unit 계약으로 유지한다.
- 배포 시 새 unit과 legacy unit을 동시에 enable/start하지 않는다. 교체 전 rollback을 확보하고 `systemd-analyze verify`, `systemctl cat/show`, `is-enabled`, `is-active` 및 실제 process tree를 별도로 확인한다.
- 운영 서비스 정지·재시작, capability/ownership 변경 및 실제 reboot는 사용자의 승인 범위에 따라 수행한다. unit 문서 갱신만으로 운영 변경을 수행한 것으로 간주하지 않는다.

## 8. 경로 및 운영 상태

저장소의 현재 통합 unit은 /opt 경로를 사용한다. `topic/opt-dcu-runtime.md`의 운영 전환 기록에 따르면 바이너리는 `/opt/dcu/bin`, 설정은 `/opt/dcu/config`, 상태는 `/opt/dcu/state`, 소스 및 빌드는 `/opt/dcu/src`, `/opt/dcu/build`에 배치한다.

unit 파일은 systemd의 표준 위치에 설치되며, 운영 설정의 실제 상태는 다음을 통해 확인한다.

```sh
systemctl cat dcu.service
systemctl show dcu.service
systemctl is-enabled dcu.service
systemctl is-active dcu.service
systemd-analyze verify /etc/systemd/system/dcu.service
```

저장소 unit 내용만으로 현재 운영 호스트의 active/enabled 상태, drop-in 유무, 실행 프로세스 또는 helper capability를 단정하지 않는다.

## 9. 보안 및 운영 원칙

- 실제 host별 bind/allow-list 주소 및 secret은 저장소 unit에 넣지 않고 로컬 EnvironmentFile 또는 보호된 설정에 둔다.
- secret, key, 개인 접속 정보 및 host 고유 식별값을 unit 문서/로그에 기록하지 않는다.
- `NoNewPrivileges=no`는 보안 완화이므로 privileged helper의 setuid 동작에 필요한 경우에만 유지한다. 변경 시 helper 설치 mode/owner와 capability를 함께 검증한다.
- CapabilityBoundingSet은 helper가 요구하는 최소 집합으로 제한한다.
- 실제 reboot 테스트는 명시적 승인 후에만 수행한다.
- 운영 unit 교체 시 기존 서비스와 새 서비스를 동시에 실행하지 않으며, rollback 경로를 확보한다.
- 서비스 정지, 삭제, 권한 변경은 영향 범위를 확인하고 승인받는다.

## 10. 저장소 정합성 및 후속 정리

현재 저장소에는 legacy `dcu-launchd.service`와 drop-in 파일이 남아 있다. 운영 토픽은 단일 `dcu.service` 및 drop-in 제거를 기록하므로 저장소와 운영 기록 사이에 정합성 차이가 있다. 이 SPEC은 그 차이를 숨기지 않는다. 별도 정리 작업에서 다음을 확인한다.

1. 실제 운영 호스트의 `systemctl cat/show` 결과와 저장소 unit 비교
2. dcu.service에 필요한 설정을 본문에 일원화했는지 확인
3. legacy dcu-launchd.service와 중복 drop-in의 참조/사용 여부 확인
4. 불필요 파일 삭제 전 운영 rollback 필요성 확인
5. 최종 저장소 unit과 운영 effective unit 일치 검증

## 11. 변경 규칙

systemd unit, drop-in, 실행 경로, 계정, capability, sandbox 또는 환경 설정이 바뀌면 이 SPEC을 같은 변경에서 갱신한다. 저장소 정의와 운영 호스트의 effective 설정을 구분하고, systemd syntax 검증과 실제 서비스 상태 확인 결과를 별도로 기록한다.

## 12. 2026-12-17 운영 상태 재확인

- DeskMCP를 통한 Ubuntu 읽기 전용 점검에서 `/etc/systemd/system/dcu.service`가 enabled/active이고 drop-in은 없음을 확인했다. effective `ExecStart=/opt/dcu/bin/launchd`, User/Group `dcu-diagd`, capability bounding set `CAP_SYS_BOOT CAP_SETUID CAP_SETGID CAP_CHOWN`, AmbientCapabilities 비움, `NoNewPrivileges=no`였다.
- 운영 프로세스 트리는 launchd → diagd 두 프로세스였으며, 실행 파일과 helper는 `/opt/dcu/bin`에 배치되어 있었다. helper는 `root:dcu-diagd 4750`, diagd/launchd는 `root:root 0755`였다.
- `/opt/dcu/config/diagd.env`와 `diagd.key`는 각각 `root:root 0640`, `root:root 0600`; replay 디렉터리는 `root:root 0700`, resetreason 디렉터리는 `root:root`이며 group/other 쓰기가 없었다. 설정 값과 secret 내용은 조회·기록하지 않았다.
- 기존 운영 CMake cache는 `RelWithDebInfo`, `DIAGD_HELPER_ENABLE_REAL_REBOOT=ON`, helper/secret/replay/resetreason compile-time 경로 모두 `/opt/dcu` 아래로 지정되어 있었다.
- `/opt/dcu/src`는 이전 main 커밋의 root 소유 checkout이므로 이번 작업의 개발 소스 반영 대상으로 사용하지 않는다. 운영 설정·상태 파일과 기존 빌드/rollback 자료를 보존하고, 최신 소스는 격리 checkout에서 별도 빌드한다.


## 13. 2026-12-17 full-source rewrite 운영 배포 확인

- main merge commit `d2a4b2cd7780aea1c935d668f80fefe279dfcf02`의 소스 기준으로 운영 바이너리를 갱신했다.
- 운영 CMake cache는 `RelWithDebInfo`, `DIAGD_HELPER_ENABLE_REAL_REBOOT=ON`을 유지했다. helper/secret/replay/resetreason의 운영 경로는 기존 `/opt/dcu` 배치 설정을 보존했다. secret 내용과 상태 파일 내용은 조회·기록하지 않았다.
- 배포된 바이너리 권한은 launchd/diagd `root:root 0755`, privileged helper `root:dcu-diagd 4750`이다. 기존 바이너리 백업은 root 전용 상태 디렉터리에 보존했다. 상세 백업·해시는 날짜별 로그를 참조한다.
- 배포 후 `systemd-analyze verify` 성공, `dcu.service` 재시작 후 active/enabled, launchd → diagd 프로세스 트리, TCP 47000 listener LISTEN, journal의 resetreason startup 및 authenticated listener 로그를 확인했다.
- 이 운영 확인은 바이너리 배포와 서비스 시작 상태 검증이다. 실제 reboot 동작 검증이나 Windows 클라이언트의 end-to-end 인증 조회를 이번 배포에서 수행한 것은 아니다.


## 14. 2026-12-18 main 단일 루트 커밋 운영 배포

- GitHub main `808775b4e6ce670279351a17c5dfe1267648065d` 기준으로 운영 바이너리 세 개를 재빌드·교체했다. 소스 및 운영 checkout 정합성은 날짜별 로그를 참조한다.
- 기존 운영 CMake cache의 `RelWithDebInfo`, helper real reboot compile option ON, /opt/dcu helper/secret/replay/resetreason 경로를 유지했다.
- 기존 바이너리 백업은 root 전용 `/opt/dcu/state/deploy-backup-20261218-main`에 보존했다. 실행 파일 권한은 launchd/diagd `root:root 0755`, helper `root:dcu-diagd 4750`.
- 배포 후 `dcu.service` active/enabled, launchd → diagd 프로세스, TCP 47000 listener, startup journal 및 인증 Reset Reason 조회 0을 확인했다.
- systemd unit, drop-in, EnvironmentFile, secret, replay/resetreason 상태 및 capability 정책은 변경하지 않았다. 실제 reboot는 수행하지 않았다.
- 세부 바이너리 SHA-256, 빌드·CTest 결과와 인증 조회 결과는 `logs/2026-12-18.md`에 기록한다.

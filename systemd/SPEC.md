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
| `dcu.service.d/20-opt-state.conf` | /opt/dcu/state writable path 설정 |
| `dcu.service.d/30-helper-capabilities.conf` | helper에 필요한 capability bounding set 설정 |

저장소에는 현재 `dcu.service`와 legacy `dcu-launchd.service`가 동시에 존재한다. 운영 이력 `topic/opt-dcu-runtime.md`에는 실제 호스트를 단일 `dcu.service`로 전환했다고 기록되어 있다. 저장소 파일의 존재와 운영 호스트의 설치/활성화 상태는 서로 다른 사실이다. legacy 파일 제거 여부는 별도 정리 작업으로 다룬다.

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

## 6. 런타임 책임 연계

```text
systemd dcu.service
  └─ /opt/dcu/bin/launchd
       └─ /opt/dcu/bin/diagd
            └─ /opt/dcu/bin/dcu-diagd-reboot-helper (요청 시)
```

- systemd는 launchd 데몬의 생명주기를 감독한다.
- launchd는 정적 registry에 등록된 diagd를 감시하고 복구한다.
- diagd는 네트워크 요청과 인증 helper 중계를 담당한다.
- helper는 고정된 인증·resetreason·reboot action을 수행한다.
- systemd unit의 capability와 NoNewPrivileges 설정은 helper가 실제 reboot를 수행할 수 있는 privilege chain의 일부다.

## 7. 경로 및 운영 상태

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

## 8. 보안 및 운영 원칙

- 실제 host별 bind/allow-list 주소 및 secret은 저장소 unit에 넣지 않고 로컬 EnvironmentFile 또는 보호된 설정에 둔다.
- secret, key, 개인 접속 정보 및 host 고유 식별값을 unit 문서/로그에 기록하지 않는다.
- `NoNewPrivileges=no`는 보안 완화이므로 privileged helper의 setuid 동작에 필요한 경우에만 유지한다. 변경 시 helper 설치 mode/owner와 capability를 함께 검증한다.
- CapabilityBoundingSet은 helper가 요구하는 최소 집합으로 제한한다.
- 실제 reboot 테스트는 명시적 승인 후에만 수행한다.
- 운영 unit 교체 시 기존 서비스와 새 서비스를 동시에 실행하지 않으며, rollback 경로를 확보한다.
- 서비스 정지, 삭제, 권한 변경은 영향 범위를 확인하고 승인받는다.

## 9. 저장소 정합성 및 후속 정리

현재 저장소에는 legacy `dcu-launchd.service`와 drop-in 파일이 남아 있다. 운영 토픽은 단일 `dcu.service` 및 drop-in 제거를 기록하므로 저장소와 운영 기록 사이에 정합성 차이가 있다. 이 SPEC은 그 차이를 숨기지 않는다. 별도 정리 작업에서 다음을 확인한다.

1. 실제 운영 호스트의 `systemctl cat/show` 결과와 저장소 unit 비교
2. dcu.service에 필요한 설정을 본문에 일원화했는지 확인
3. legacy dcu-launchd.service와 중복 drop-in의 참조/사용 여부 확인
4. 불필요 파일 삭제 전 운영 rollback 필요성 확인
5. 최종 저장소 unit과 운영 effective unit 일치 검증

## 10. 변경 규칙

systemd unit, drop-in, 실행 경로, 계정, capability, sandbox 또는 환경 설정이 바뀌면 이 SPEC을 같은 변경에서 갱신한다. 저장소 정의와 운영 호스트의 effective 설정을 구분하고, systemd syntax 검증과 실제 서비스 상태 확인 결과를 별도로 기록한다.

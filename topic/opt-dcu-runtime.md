# 통합 DCU 런타임: /opt/dcu

## 목표

Ubuntu의 DCU 실행·설정·상태·빌드 파일을 `/opt/dcu`로 단일화하고, systemd 서비스는 `dcu.service` 하나만 유지한다. Docker는 사용하지 않는다.

## 디렉터리 기준

- `/opt/dcu/bin/`: launchd, diagd, dcu-diagd-reboot-helper
- `/opt/dcu/src/`: Git 작업 트리
- `/opt/dcu/build/`: CMake 빌드 디렉터리
- `/opt/dcu/config/`: root 전용 설정 및 HMAC secret
- `/opt/dcu/state/`: root 전용 replay 및 resetreason 상태
- `/opt/dcu/logs/`: 파일 로그가 필요할 때만 사용. 기본 로그는 journald

실행 파일은 서로 같은 `bin` 디렉터리에 둔다. launchd는 `/proc/self/exe`를 기준으로 sibling `diagd`를 찾으므로 별도 경로 설정 없이 `/opt/dcu/bin/diagd`를 실행한다.

## 런타임 아키텍처

```text
systemd (dcu.service)
  └─ launchd
       └─ diagd
            └─ dcu-diagd-reboot-helper (요청 시)
```

이 전체 프로세스 토폴로지는 이 토픽에서 한 번만 정의한다. 각 모듈의 `SPEC.md`는 해당 모듈 내부 책임과 동작만 설명하고, 다른 모듈의 역할이나 전체 실행 트리를 반복하지 않는다.

## 프로세스 및 권한

- systemd의 단일 `dcu.service`가 `/opt/dcu/bin/launchd`를 실행한다.
- launchd 정적 registry는 diagd 한 개만 관리하며, 중복 실행 방지와 프로세스 복구만 담당한다.
- 서비스 계정은 기존 전용 계정 `dcu-diagd`를 사용한다.
- diagd는 root 소유·전용 그룹 실행 권한의 setuid helper를 절대 경로로 직접 실행한다. helper는 고정 action만 제공하고 임의 셸 실행 인터페이스는 없다.
- systemd `NoNewPrivileges=no`와 helper에 필요한 `CAP_SYS_BOOT`, `CAP_SETUID`, `CAP_SETGID`, `CAP_CHOWN`만 포함한 CapabilityBoundingSet을 사용한다. setuid helper는 root: dcu-diagd, mode 4750으로 설치한다. `dcu-diagd` 그룹 외에는 helper를 실행할 수 없다.
- helper는 root 소유 실행 파일이며 secret/replay/resetreason 경로는 CMake compile definition으로 지정한다. 설치 모드는 `root:dcu-diagd 4750`이며 sudoers 파일은 필요하지 않다.
- secret은 `/opt/dcu/config/diagd.key`, replay 상태는 `/opt/dcu/state/replay`, resetreason marker는 `/opt/dcu/state/resetreason`에 둔다. secret은 root:root 0600, 상태 디렉터리는 root 소유·비그룹/월드쓰기여야 한다.
- helper의 실제 reboot syscall은 빌드 옵션으로만 활성화한다. 실제 reboot 요청 테스트는 별도 명시적 승인 후 수행한다.

## 빌드

- launchd와 diagd/helper의 runtime output directory를 `/opt/dcu/bin`으로 지정한다.
- CMake build directories는 `/opt/dcu/build/launchd`, `/opt/dcu/build/diagd`다.
- diagd CMake cache는 `DIAGD_OUTPUT_DIRECTORY`, `DIAGD_HELPER_PATH`, `DIAGD_SECRET_FILE`, `DIAGD_REPLAY_DIR`, `DIAGD_RESET_REASON_DIR`를 제공한다.
- 단위 테스트는 별도 build directory와 테스트 전용 resetreason 경로를 사용한다. 운영 secret/replay/state를 참조하지 않는다.

## systemd

유일하게 유지할 유닛은 `/etc/systemd/system/dcu.service`다. ExecStart는 `/opt/dcu/bin/launchd`다. 운영 로그는 journald를 기본으로 사용한다. writable path는 `/opt/dcu/state`만 허용한다. 호스트별 bind/allow-list 주소는 공개 저장소에 넣지 않고 해당 단일 유닛의 로컬 drop-in에 보관한다.

## 전환 및 정리 순서

1. main 최신 소스와 RULES/스펙을 확인한다.
2. 소스 및 CMake를 변경하고 GitHub에 커밋한다.
3. 기존 운영 서비스는 유지한 채 `/opt/dcu/src`에서 새 빌드를 수행하고 CTest/self-test를 통과시킨다.
4. `/opt/dcu/config/diagd.key`로 기존 secret을 안전하게 이전하고 소유권·모드를 검증한다. secret 원문은 출력하거나 로그에 남기지 않는다.
5. `/opt/dcu/config/diagd.env`에 기존 bind/allow-list 설정을 보존하고, 신규 `dcu.service`를 설치한다. 기존 서비스 정지 후 새 unit을 시작한다. 새 서비스가 실패하면 임시 백업에서 즉시 rollback한다.
6. 새 서비스의 process tree, listener, resetreason startup, journal을 검증한다.
7. 검증이 완료된 뒤에만 기존 `/usr/local/libexec/dcu*`, `/usr/libexec/dcu-diagd-reboot-helper`, `/etc/dcu`, `/var/lib/dcu*`, legacy systemd unit/drop-in/symlink 및 DCU 임시 디렉터리를 정리한다. 최종 systemd 구성은 `/etc/systemd/system/dcu.service` 하나이며 호스트별 drop-in은 없다.
8. 최종적으로 `dcu.service` 하나만 enabled/running인지, `/opt/dcu` 외부에 DCU 관련 실행 파일·상태·설정·서비스가 남지 않았는지 확인한다.

## 보존 및 삭제 기준

- 기존 secret은 신규 위치에서 동일성 검증 후 기존 위치를 삭제한다. secret을 출력·복사해 로그에 남기지 않는다.
- 운영 상태 파일과 replay nonce는 새 경로로 이전하거나, 해당 기능 특성상 이전 불필요함을 확인한 후 제거한다.
- 백업은 전환/rollback 동안 root 전용 임시 보관만 허용하고 성공 검증 뒤 제거한다.
- DCU와 무관한 시스템 파일, 사용자 데이터, SSH 설정 및 인증키는 삭제하지 않는다.
- Docker 이미지/컨테이너 정리는 범위가 아니다.

## 검증 완료 조건

- CMake configure/build 성공
- CTest 및 diagd protocol self-test 통과
- systemd unit syntax 및 daemon-reload 성공
- `dcu.service` active/enabled
- launchd → diagd process tree가 /opt/dcu/bin 실행 파일만 가리킴
- diagd가 localhost:47000에서 예상대로 listen
- helper가 /opt/dcu/config 및 /opt/dcu/state 경로만 참조
- resetreason 시작 시 메모리 적재 및 일회성 소비 테스트 통과
- legacy DCU services/files/directories가 정리되고 dcu.service 외 unit이 남지 않음
- 실제 reboot 동작은 이 체크리스트에 포함하지 않으며 별도 승인 필요

## 2026-12-16 운영 런타임 교체 완료

- main 커밋 `cefa00a0b37a930c6c86a5542a03360a3f11df2f` 기준으로 Ubuntu 운영 빌드 및 배포를 완료했다.
- `/opt/dcu/bin/launchd`, `diagd`, `dcu-diagd-reboot-helper`를 최신 빌드로 원자 교체했다. helper는 `root:dcu-diagd 4750`, 실행 파일 두 개는 `root:root 0755`다.
- CMake compile definition은 helper, secret, replay, resetreason 경로를 모두 `/opt/dcu` 하위로 고정했다. 실제 reboot 지원 빌드 옵션은 기존 운영 기능과 동일하게 ON으로 유지했으며 reboot action은 실행하지 않았다.
- `/etc/systemd/system/dcu.service`를 저장소 기준 unit으로 교체했다. 호스트별 bind/allow-list 값은 `/opt/dcu/config/diagd.env` (root:root 0640)로 이전했다.
- 기존 `dcu.service.d/10-network.conf`, `30-helper-capabilities.conf`를 제거해 drop-in 없는 단일 `dcu.service`로 정리했다. capability bounding set은 unit 본문에 `CAP_SYS_BOOT CAP_SETUID CAP_SETGID CAP_CHOWN`으로 명시했다.
- `dcu.service`는 enabled/active 상태이며 launchd와 diagd 실행 파일 경로는 각각 `/opt/dcu/bin/launchd`, `/opt/dcu/bin/diagd`다. listener 및 authenticated Reset Reason 조회를 확인했다.
- 시작 journal에서 `resetreason loaded`가 `authenticated listener`보다 먼저 기록됨을 확인했다. Windows DPAPI CurrentUser 클라이언트의 인증 조회 결과는 `RESET_REASON 0`이었다.
- launchd/diagd/helper CMake 빌드, diagd protocol self-test, root CTest 2/2, systemd unit syntax 검증이 통과했다. launchd 빌드에서 timerfd read 반환값 무시 관련 기존 compiler warning 두 건은 남았으나 빌드는 성공했다.
- `/opt` 바로 아래에는 `dcu`만 존재한다. DCU 실행 파일·소스·빌드·설정·상태는 모두 `/opt/dcu`에 있고, systemd가 요구하는 unit 파일 및 enable symlink만 표준 systemd 경로에 남긴다. 기존 helper 경로, sudoers, 별도 `/etc/dcu`, `/var/lib/dcu*` 구성은 존재하지 않는다.
- 전환 백업은 검증 완료 후 삭제했다. secret, replay 상태, resetreason 상태는 보존했다.
- 실제 reboot는 수행하지 않았다.


## 2026-12-17 full-source rewrite 운영 바이너리 반영

- 사용자의 명시적 승인으로 main merge commit `d2a4b2cd7780aea1c935d668f80fefe279dfcf02`에 해당하는 새 launchd, diagd, privileged helper를 운영 `/opt/dcu/bin`에 반영했다.
- 기존 production CMake cache의 `RelWithDebInfo`와 `DIAGD_HELPER_ENABLE_REAL_REBOOT=ON` 및 기존 helper/secret/replay/resetreason 경로를 유지했다.
- 교체 전 세 바이너리를 `/opt/dcu/state/deploy-backup-20261217-full-rewrite`에 보존했다.
- 설치 권한은 launchd/diagd `root:root 0755`, helper `root:dcu-diagd 4750`로 기존 운영 권한 모델을 유지했다.
- `dcu.service` 재시작 후 active/enabled, launchd → diagd 프로세스, TCP 47000 listener를 확인했다. diagd는 resetreason 0을 로드하고 authenticated listener를 시작했다.
- 이 배포에서 실제 Ubuntu reboot는 실행하지 않았다. 재부팅 syscall의 실제 동작은 별도 승인·테스트 대상으로 남긴다.


## 2026-12-17 실제 reboot 및 Reset Reason 검증

- Windows DPAPI CurrentUser reboot BAT로 실제 운영 reboot를 요청하고, 별도 Reset Reason BAT로 재부팅 전후 값을 확인했다.
- 재부팅 전 인증 조회는 `RESET_REASON 0`, 재부팅 후 인증 조회는 `RESET_REASON 1`이었다.
- diagd는 운영 Tailscale bind 주소에서 TCP 47000을 listen한다. SSH LAN 주소와 diagd 서비스 bind 주소는 동일하다고 가정하지 않는다.
- 부팅 초기에 Tailscale 주소가 아직 준비되지 않아 diagd bind가 일시 실패할 수 있다. launchd가 1초 간격으로 재시작해 주소 준비 후 listener를 복구했고, resetreason marker는 listener 준비가 완료된 뒤에 소비되어 `1`로 적재됐다.
- marker 파일 `/opt/dcu/state/resetreason/resetreason`의 소비 후 부재, service active, listener LISTEN 및 journal의 `resetreason loaded: 1`을 확인했다.
- reboot BAT는 요청 직후 TCP ReadLine 연결 종료 예외를 출력했지만 실제 호스트 재부팅은 uptime/boot time으로 확인됐다. BAT가 reboot로 인한 예상 연결 종료를 명확한 성공 메시지로 처리하도록 개선하는 것은 후속 작업이다.


## 2026-12-17 reboot 응답 종료 및 네트워크 준비 지연의 운영 관찰

- 실제 reboot 검증에서 Windows 클라이언트는 인증 요청을 전송한 뒤 응답 `ReadLine` 단계에서 연결 종료 예외를 받았다. Ubuntu는 실제 재부팅됐고, 재기동 후 인증 조회에서 `RESET_REASON 1`을 확인했다.
- helper는 reboot marker를 기록하고 `REBOOTING`을 flush한 뒤 reboot syscall을 수행한다. 시스템 종료가 TCP 응답 수신과 경합하면 클라이언트는 EOF/socket 예외를 볼 수 있다. 연결 종료만으로 reboot 성공을 확정하지 않고, 재접속 및 Reset Reason 조회로 완료 여부를 검증한다.
- 부팅 직후 Tailscale bind 주소가 준비되지 않아 diagd bind가 일시 실패했다. diagd는 시작 실패로 종료되고 launchd가 앱별 1000ms backoff로 재실행하는 기존 정책을 통해 주소 준비 후 listener가 복구됐다.
- diagd는 Tailscale 준비 상태를 직접 감지하지 않으며 launchd 재시도는 횟수 제한 없는 일반 자식 시작 복구다. listener 준비 전 resetreason marker를 소비하지 않는 현재 순서는 유지한다.
- 이 기록은 운영에서 관찰된 동작이다. Windows BAT의 사용자 안내 개선은 후속 항목이며, 이번 문서 변경에서는 BAT 코드나 운영 서비스를 변경하지 않았다.


## Reboot 요청 후 후속 명령 대기 정책

- Windows 관리 클라이언트는 reboot 요청을 한 번만 전송하고, 응답 종료 또는 TCP EOF/socket 예외 이후 기존 연결에서 후속 명령을 보내지 않는다.
- 요청 전송 후 기본 90초(허용 범위 60~120초)를 대기한 뒤 새 TCP 연결과 새 인증 세션으로 `GET_RESET_REASON`을 수행한다.
- `RESET_REASON 1`만 reboot 완료 검증으로 인정한다. `RESET_REASON 0`이나 조회 실패는 미확정으로 취급한다. 재부팅 요청을 자동 반복하지 않는다.
- 90초는 기본 대기값이며 부팅 및 네트워크 준비가 더 오래 걸릴 수 있으므로 조회 실패 시 추가 대기 후 조회할 수 있다. 현재 BAT는 90초 후 15초 간격으로 최대 9회 조회하고, 끝내 `RESET_REASON 1`을 확인하지 못하면 미확정으로 종료한다.


## 2026-12-17 Windows BAT reboot 후속 조회 종단 간 검증

- 사용자의 명시적 요청에 따라 Windows Desktop의 최신 `diagd-reboot-authenticated.bat`를 실제 실행했다. 운영 diagd listener 주소와 TCP 47000을 지정하고 `REBOOT`를 입력해 인증 reboot 요청을 전송했다.
- BAT는 요청 후 기존 TCP 연결을 닫고 90초 대기한 뒤 새 TCP 연결과 새 HMAC challenge-response 세션으로 Reset Reason을 조회했다.
- Ubuntu SSH 읽기 전용 확인에서 부팅 시각이 작업 전 `07:54:25`에서 재부팅 후 `10:41:44`로 변경된 것을 확인했다. `dcu.service=active`, TCP 47000 listener 복구도 확인했다.
- Windows BAT 최종 출력은 `Ubuntu RESET_REASON 1`, `Reboot verified successfully.`였으며 종료 코드 0으로 완료됐다.
- Ubuntu journal에서 `resetreason loaded: 1` 및 authenticated listener 시작을 확인했고, one-shot marker 파일은 소비 후 부재했다.
- 실제 reboot 요청은 한 번만 전송됐으며 BAT의 90초 대기·새 연결·재인증·Reset Reason 검증 경로가 운영 환경에서 종단 간 성공했다. 운영 바이너리나 서비스 설정을 별도로 변경하지 않았다.


## 2026-12-17 Windows reboot BAT 운영본 동기화

- reboot 후 Reset Reason 검증은 Windows 관리 클라이언트의 동작이므로 Ubuntu의 launchd/diagd/helper 바이너리나 systemd unit 변경은 필요하지 않다. 서버 프로토콜 및 운영 런타임은 직전 실제 종단 간 테스트에서 이미 정상 동작을 확인했다.
- GitHub main의 `diagd/tools/diagd-reboot.bat` 최신 내용을 Windows Desktop 운영 BAT와 Downloads 작업 트리의 BAT에 다시 기록해 동기화했다.
- 두 Windows 사본의 SHA-256이 서로 일치하고, 내장 PowerShell 구문 분석 오류가 0건임을 확인했다.
- Ubuntu 운영은 읽기 전용으로 재확인했다. `dcu.service` active/enabled, `/opt/dcu/bin/launchd` 실행, TCP 47000 listener LISTEN, launchd/diagd/helper 배치와 권한이 유지되어 있었다.
- 이 작업에서는 운영 Ubuntu 바이너리, 설정, 상태 파일, systemd unit을 변경하거나 서비스를 재시작하지 않았다. 실제 reboot도 재실행하지 않았다.


## 2026-12-17 Windows 운영 BAT 재실행 및 Reset Reason 검증

- 사용자의 명시적 요청에 따라 Windows Desktop 운영본 `diagd-reboot-authenticated.bat`를 실제 실행했다. 운영 대상과 TCP 47000을 입력하고 `REBOOT`를 명시적으로 확인했다.
- BAT는 reboot 요청을 1회 전송한 뒤 기존 연결을 종료하고 90초 대기했으며, 새 TCP 연결 및 새 HMAC challenge-response 세션으로 Reset Reason을 조회했다.
- BAT 출력은 `Ubuntu RESET_REASON 1`, `Reboot verified successfully.`였고 프로세스 종료 코드는 0, 전체 실행 시간은 약 133초였다.
- 별도 DeskMCP SSH 검증에서 Ubuntu boot time이 `2026-12-17 11:56:16`, `dcu.service=active`, TCP 47000 LISTEN, 현재 부팅 journal의 `resetreason loaded: 1`, resetreason one-shot marker 부재를 확인했다. SSH 명령 종료 코드 0.
- 결론: 실제 운영 reboot, BAT 후속 재접속/재인증, Reset Reason 1 확인 및 marker 소비까지 성공했다. 이 검증에서는 서버 바이너리·설정·서비스 파일을 변경하지 않았다.


## 2026-12-17 Windows BAT 재실행: 실제 reboot 및 Reset Reason 확인

- 사용자의 요청에 따라 Windows Desktop 운영 BAT를 다시 실행하고 운영 대상에 `REBOOT`를 명시해 reboot 요청을 1회 전송했다.
- 요청 직후 TCP 연결이 종료되어 BAT는 결과 미확정으로 처리하고 90초 대기한 뒤 새 TCP 연결·새 HMAC 인증 세션으로 Reset Reason을 조회했다.
- BAT 결과: `Ubuntu RESET_REASON 1`, `Reboot verified successfully.`; 종료 코드 0, 실행 시간 약 102초.
- 독립 SSH 확인에서 부팅 시각 `2026-12-17 13:03:21`, `dcu.service=active`, 운영 TCP 47000 LISTEN, journal의 `diagd: resetreason loaded: 1` 및 authenticated listener 시작을 확인했다. one-shot resetreason marker는 부재했다.
- 실제 운영 reboot와 Reset Reason 1 검증을 성공으로 판정한다. 운영 바이너리·설정·systemd unit은 변경하지 않았다.


## 2026-12-18 main 단일 루트 커밋 운영 배포

- GitHub main `808775b4e6ce670279351a17c5dfe1267648065d`를 운영 배포 기준으로 사용했다. 이전 TC 대상과 비교해 소스·빌드·테스트·systemd 파일은 동일하고 날짜별 로그만 변경된 것을 확인했다.
- `/opt/dcu/src`를 최신 main으로 동기화하고 clean working tree 및 HEAD 일치를 확인했다.
- 기존 운영 CMake cache와 `RelWithDebInfo`, `DIAGD_HELPER_ENABLE_REAL_REBOOT=ON`, 기존 /opt/dcu helper/secret/replay/resetreason 경로를 유지해 세 실행 파일을 다시 빌드했다.
- launchd CTest 1/1, diagd root CTest 4/4, diagd protocol self-test, systemd unit 검증이 통과했다.
- 기존 운영 바이너리 3개를 root 전용 `/opt/dcu/state/deploy-backup-20261218-main`에 보존한 뒤 새 바이너리를 원자 교체했다. 권한은 launchd/diagd `root:root 0755`, helper `root:dcu-diagd 4750`.
- 배포 후 `dcu.service` active/enabled, launchd → diagd 실행, TCP 47000 listener, startup journal의 Reset Reason 0 및 authenticated listener, Windows DPAPI 인증 조회 `RESET_REASON 0`을 확인했다.
- 설정·secret·replay/resetreason 상태·systemd unit은 변경하지 않았다. 실제 reboot는 수행하지 않았으며 롤백 백업을 보존한다. 상세 SHA-256 및 테스트 결과는 `logs/2026-12-18.md`를 참조한다.

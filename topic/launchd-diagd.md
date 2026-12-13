# launchd / diagd 아키텍처 및 현재 운영 기준

## 1. 역할과 실행 구조

- `launchd`: Linux 포그라운드 감독 프로세스. 등록된 애플리케이션의 중복을 감지하고 단일 인스턴스 복구를 수행한다.
- `diagd`: 진단 및 제한된 원격 관리 요청을 처리하는 별도 Linux 데몬.
- 두 실행 파일은 같은 디렉터리에 배치한다. launchd는 `/proc/self/exe`에서 자신의 경로를 구해 sibling `diagd`를 실행한다.
- 두 프로그램 모두 자체 daemonize 하지 않고 launchd가 감독한다.

빌드 산출물 배치:

```
launchd/build/launchd
launchd/build/diagd
diagd/build/dcu-diagd-reboot-helper
```

## 2. 빌드 방법

저장소 루트에서 Linux Ubuntu 개발 환경에 실행한다.

```sh
cmake -S diagd -B diagd/build
cmake --build diagd/build --parallel 2
cmake -S launchd -B launchd/build
cmake --build launchd/build --parallel 2
```

기능 브랜치의 별도 검증 clone에서는 `diagd/build-auth`, `launchd/build-auth`를 사용해 운영 및 기존 작업 산출물과 분리했다.

## 3. diagd 현재 인증 프로토콜

기존 ASCII `0` 단일 바이트 방식은 이전 프로토타입이다. 현재 기능 브랜치의 Windows 클라이언트와 diagd 구현 기준은 HMAC-SHA-256 challenge-response다.

1. 클라이언트가 `DCU1 HELLO\n`을 보낸다.
2. 서버 helper가 CSPRNG 기반 256-bit nonce 및 timestamp를 포함한 `DCU1 CHALLENGE <issued_at> <nonce_hex>\n`을 반환한다.
3. Windows 클라이언트는 DPAPI CurrentUser로 보호한 32-byte secret을 복호화한다.
4. canonical payload `DCU1\n<client_id>\n<issued_at>\n<nonce_hex>\nreboot\n`의 HMAC-SHA-256을 계산해 `DCU1 AUTH <client_id> <mac_hex>\n`을 보낸다.
5. helper는 30초 challenge 유효기간, MAC 형식, constant-time MAC 비교 및 root 소유 replay 상태를 검사한다.
6. 기본 helper는 인증 성공 후에도 `DRY-RUN`만 반환한다. 실제 reboot 활성화 define은 기본 CMake 구성에 없다.

IP allow-list는 보조 네트워크 필터일 뿐 인증 수단이 아니다. TLS/서버 인증, rate limiting, 다중 credential 관리 및 키 교체 자동화는 아직 별도 과제다.

## 4. 최소 권한 경계

- diagd는 일반 전용 서비스 계정으로 실행한다.
- diagd는 HMAC secret 파일을 직접 읽지 않는다.
- helper는 고정 경로에서 인수 없이 호출한다. diagd의 sudo 권한은 이 helper 단일 명령으로 제한한다.
- secret은 Ubuntu root 소유 mode 0600 파일에 둔다.
- replay 상태는 root 소유 제한 디렉터리에서 관리한다.
- secret setter는 관리자 전용이며 diagd 계정에 권한을 주지 않는다.
- 기본값은 DRY-RUN/fail-closed다. 인증 및 권한 경계 검증 전 실제 reboot를 활성화하지 않는다.

설치 스크립트는 서비스 계정명과 root 계정 여부를 확인하고, sudoers 임시 파일을 `visudo -cf`로 검사한 뒤 설치한다. 기존 sudoers 파일이 다르면 자동 덮어쓰지 않는다. secret setter는 정확히 32-byte 입력 뒤 EOF를 요구한다.

## 5. Windows 단일 BAT 기준

정식 실행 파일은 `diagd/tools/diagd-reboot.bat`다.

- 별도 PS1 파일 없이 Windows PowerShell 5.1 인라인 코드를 사용한다.
- Ubuntu 호스트와 TCP 포트를 입력받는다.
- `%LOCALAPPDATA%\DCU\diagd.key.dpapi`의 DPAPI CurrentUser 자격 증명을 읽는다.
- challenge-response를 수행하고 서버 응답 `DRY-RUN` / `REBOOTING` / 거부·오류를 구분한다.
- 전송 전에 `REBOOT` 명시 확인을 요구한다.
- 확인 문구는 오발송 방지용이며 인증을 대체하지 않는다.

최초 등록은 `diagd/tools/diagd-register.bat`를 사용하도록 작성되어 있다. 등록 BAT는 CSPRNG secret 생성, SSH/SCP 전송, Ubuntu 관리자 setter 호출 및 DPAPI 저장을 시도한다. 이 최초 등록 흐름은 실제 Windows PowerShell 5.1 환경에서 아직 실행 검증되지 않았으므로 운영 credential 등록에 사용하기 전에 별도 테스트가 필요하다.

## 6. 현재 검증 결과 (2026-12-13)

Ubuntu 별도 작업 clone에서 다음을 확인했다.

- diagd 및 HMAC helper CMake 빌드 성공
- launchd CMake 빌드 성공
- diagd protocol self-test 통과
- secret 파일이 없는 조건에서 helper가 `AUTH-FAILED`, 종료 코드 2로 fail-closed 종료
- 기본 helper 바이너리에 실제 `reboot` 심볼이 없음
- installer 및 secret setter의 `bash -n` 통과
- `git diff --check` 통과
- 설치 스크립트 서비스 계정 검사, sudoers 임시 파일 검증, secret setter trailing-input 거부 로직 반영

검증은 `feat/diagd-hmac-auth-reboot-helper`의 별도 clone에서 수행했다. 기존 `~/DCU`와 운영 서비스는 변경하지 않았다.

## 7. 아직 미완료인 검증 및 운영 작업

- Windows PowerShell 5.1에서 최신 등록 BAT 및 요청 BAT 실행
- Windows DPAPI 자격 증명 등록·복구 및 실패 시 정리 확인
- Windows BAT와 Ubuntu helper 간 실제 challenge-response end-to-end
- 만료, nonce 재사용, 잘못된 MAC, 잘못된 client ID, 동시 요청 및 IP 거부 테스트
- Ubuntu helper 설치, 실제 전용 서비스 계정과 sudoers 권한 확인, secret provisioning
- TLS/서버 인증, rate limiting, 다중 credential 및 키 교체/폐기 절차
- 실제 reboot 활성화 및 실제 재부팅 시험

위 항목이 끝나기 전에는 운영 설치 또는 실제 reboot 준비 완료로 간주하지 않는다. 운영 launchd/diagd, sudoers, secret 파일, 부팅 설정은 별도 승인 없이 변경하지 않는다.

## 8. 검증·배포 원칙

- Windows BAT 실행과 Ubuntu helper 설치를 분리한다.
- BAT의 취소/입력 검증, 로컬 PowerShell 구문, 안전한 loopback 오류 경로, 실제 Ubuntu DRY-RUN 통합을 각각 구분해 기록한다.
- 실제 Ubuntu 대상에 요청을 보내기 전 서버의 DRY-RUN 상태와 대상 identity를 확인한다.
- 인증 성공 및 `DRY-RUN` 응답만으로 실제 재부팅 기능이 검증되었다고 표현하지 않는다.
- 실제 reboot는 별도 승인 및 개발 장비의 안전 조건 확인 후에만 수행한다.
- 날짜별 진행 과정은 `logs/YYYY-MM-DD.md`, 누적 설계·운영 기준은 이 문서에 반영한다.

## 9. 관련 파일

- `launchd/src/main.c`: diagd 감독 및 중복 복구
- `launchd/SPEC.md`: launchd 상세 명세
- `diagd/src/main.c`: TCP listener 및 helper relay
- `diagd/src/reboot_helper.c`: HMAC challenge 검증, nonce replay 방지 및 기본 DRY-RUN
- `diagd/CMakeLists.txt`: diagd/helper 빌드
- `diagd/tools/diagd-register.bat`: 최초 credential 등록 초안
- `diagd/tools/diagd-reboot.bat`: Windows 단일 BAT 클라이언트
- `diagd/tools/install-diagd-security.sh`: helper 및 제한 sudoers 설치
- `diagd/tools/dcu-diagd-set-secret`: 관리자 전용 secret setter
- `diagd/spec.md`: diagd 프로토콜 및 요구사항
- `logs/YYYY-MM-DD.md`: 날짜별 구현·테스트 이력


## 10. Windows BAT 실행 점검 결과 (2026-12-13)

- 현재 기능 브랜치의 최신 `diagd/tools/diagd-reboot.bat`를 임시 위치에서 Windows CMD로 실행했다. SHA-256: `0c071e2defbadeb412c0dd1fef6e8bf7265f4728cdab9072ef668da967890824`.
- 기존 Windows 폴더에 있던 BAT 사본은 현재 HMAC 기능 브랜치보다 오래된 프로토콜이므로 실행하지 않았다.
- credential 파일이 없는 조건에서 최신 BAT는 안내 메시지를 출력하고 exit code 2로 fail-closed 종료했다. 이 경로는 네트워크 요청을 보내지 않았다.
- 임시 credential 존재 조건에서 사용자 확인에 `NO`를 입력했을 때 `Cancelled.` 및 exit code 0을 확인했다. 네트워크 요청은 보내지 않았다.
- 임시 테스트 credential과 폴더는 정리했고, 사후 확인에서 테스트 디렉터리 잔여물이 없었다.
- Windows PowerShell inline HMAC network 경로와 DPAPI unprotect는 Local Commander supervisor가 `WIN32_5`로 PowerShell 테스트 실행을 거부해 검증되지 않았다. unknown 작업은 재전송하지 않았다.
- 최초 등록 BAT는 Ubuntu secret provisioning을 수행할 수 있으므로 실행하지 않았다.

**현재 판정:** Windows BAT의 CMD 진입, credential 누락 보호, 사용자 취소 흐름만 검증됨. PowerShell 5.1/DPAPI/HMAC handshake, Ubuntu 통합 및 실제 reboot는 미검증.


## 11. launchd 프로세스 탐색 오류 분리 및 diagd 인증 브랜치 정리 (2026-12-13)

- launchd의 관리 대상은 정적 `app_registry`에 등록된 앱으로 한정한다. 현재 기본 등록 앱은 같은 디렉터리의 `diagd`다.
- 개별 PID의 `pidfd_open` 또는 `/proc/<pid>/exe` 접근이 `EACCES/EPERM`이면 해당 PID만 후보에서 제외하고 나머지를 계속 검사한다.
- PID 소멸(`ESRCH/ENOENT`)은 탐색 중 경쟁 상태로 건너뛴다. 반면 앱 실행 파일 자체의 `stat` 실패, `/proc` 열거 실패, 예상하지 못한 프로세스 조회 오류는 불완전한 탐색으로 취급해 해당 앱의 시작·복구를 보류한다.
- 오류가 발생한 경우 열린 pidfd와 검색 결과를 정리하고 원래 errno를 보존한다. 이름(comm/argv)으로 판정하거나 미등록 프로세스에 신호를 보내지 않는다.
- 구현 커밋: `957349000a5348a6ec3a4a4bdddce8c0370cc5b2`; 명세 동기화 커밋: `6c61c1bfc063a5d71e94663bbea04f75006b42ff`.
- diagd는 이 기능 브랜치에 HMAC-SHA-256 challenge-response, nonce replay 방지, root 전용 helper relay 및 기본 DRY-RUN 코드가 이미 포함되어 있다. 이는 기존 운영 바이너리에 설치·적용되었다는 뜻은 아니다.
- Windows SSH 경유 Ubuntu 접속은 이번 확인에서 banner exchange timeout으로 실패했다. 따라서 Ubuntu의 기존 launchd/diagd 프로세스·서비스를 교체하거나 재시작하지 않았고, helper 설치·sudoers 변경·secret provisioning도 수행하지 않았다.
- 다음 배포 전에는 Ubuntu 접속을 복구한 뒤 새 브랜치에서 CMake 빌드, launchd 프로세스 스캔 테스트, diagd/helper self-test 및 loopback DRY-RUN 통합을 수행한다. 실제 reboot 모드는 계속 비활성 상태로 둔다.


## PR 통합 및 HMAC 구현 검증 게이트 (2026-12-13)

- PR #3/#4는 현재 main보다 3개 커밋 뒤처져 있고, PR #5는 23개 커밋 뒤처져 있다. 세 PR이 공통 로그·토픽 파일을 수정하므로 최신 main 기준 문서 통합과 충돌 해소가 필요하다.
- PR #5 기능 브랜치의 Windows BAT는 자격 증명 파일이 없으면 종료 코드 2로 fail-closed 종료한다. 이는 CMD 진입 및 credential 누락 보호 확인이며 PowerShell DPAPI/HMAC 네트워크 경로 검증을 의미하지 않는다.
- Ubuntu SSH 접속이 시간 초과되어 PR #5 최신 소스의 Linux 빌드, self-test, HMAC/DRY-RUN 통합 및 launchd 런타임 검증은 아직 수행되지 않았다. WSL도 사용할 수 없는 상태다.
- helper의 replay 상태 파일 갱신은 현재 truncate 후 in-place write 방식이며, 잘못된 상태 레코드는 파서가 무시한다. 상태 갱신의 원자성 및 손상 감지·fail-closed 처리를 보강하고 테스트하기 전에는 실제 reboot 경로를 활성화하지 않는다.
- PR #5의 현재 기본 helper 빌드는 `DCU_ENABLE_REAL_REBOOT`를 정의하지 않으므로 DRY-RUN만 수행한다. helper 설치, sudoers 변경, secret provisioning, 운영 서비스 교체 및 실제 재부팅은 검증·승인 전까지 별도 단계로 유지한다.


### 추가 문서·런타임 검토 항목

- `diagd/spec.md`의 앞부분(목적, 현재 구현 범위, 통신 초안 및 초기 TCP 규약)은 ASCII 단일 바이트 `0` 프로토콜을 현재 동작처럼 설명하지만, PR #5의 소스는 `DCU1 HELLO/CHALLENGE/AUTH`를 사용한다. 이전 프로토콜을 역사적 설명으로 명확히 표시하고 현재 구현 절을 단일 기준으로 정리해야 한다.
- `diagd/src/main.c`는 helper pipe 응답과 `waitpid`를 동기적으로 기다리며 helper 실행 제한 시간이 없다. helper 또는 replay lock이 멈추면 단일 accept loop가 새 연결 처리를 중단할 수 있으므로, bounded timeout·helper 종료·자식 회수 경로를 추가하고 DRY-RUN에서 검증해야 한다.


## diagd helper 보안 상태 저장 및 실행 제한 요구사항 (2026-12-13)

- Nonce replay DB는 DB 파일 자체가 아닌 별도 고정 lock inode를 잠가야 한다. DB 교체는 동일 디렉터리 내 임시 파일 생성 → 엄격한 소유자·모드 설정 → 전체 쓰기 → fsync(file) → renameat → fsync(directory) 순서로 원자적으로 반영한다.
- 기존 replay DB는 regular file, 기대 소유자, 제한된 mode, 단일 hard link, 크기 상한을 검증한다. 기록 한 줄이라도 형식이 잘못되거나 잘린 경우 조용히 건너뛰지 않고 인증을 fail-closed 처리한다. 유효한 TTL 이내 nonce만 유지하고 동일 nonce 재사용은 거부한다.
- diagd의 helper subprocess는 별도 process group에서 실행하고, challenge/result pipe read 및 child exit를 monotonic deadline으로 제한한다. timeout 시 process group을 종료하고 child를 회수하며, 단일 accept loop가 helper 정지로 무기한 멈추지 않도록 한다.
- 위 항목은 검토 및 구현 요구사항이다. Local Commander 코드 변경 요청의 결과가 unknown으로 끝나 실제 파일 반영 여부가 확인되지 않았으므로 현재 구현 완료로 간주하지 않는다. 새 작업 복제본의 diff 확인 후 구현·빌드·DRY-RUN 검증을 진행한다.


## 12. Replay 상태 원자성 및 helper 실행 시간 제한 보강 (2026-12-13)

- 기존 replay DB 갱신은 파일을 먼저 truncate한 뒤 다시 기록하는 방식이어서 기록 도중 프로세스 종료·전원 장애가 발생하면 replay 상태가 손상될 수 있었다.
- replay DB와 별개인 root 전용 안정 잠금 파일을 사용하고, 잠금 하에서 기존 DB를 엄격히 파싱한 뒤 같은 디렉터리의 임시 파일에 기록·fsync하고 원자적 rename으로 교체하도록 변경했다. 디렉터리도 fsync한다.
- replay DB의 잘못된 행, 불완전한 마지막 행, 잘못된 hex, 미래 timestamp, 비정규 파일, 소유자/권한 오류 및 크기 초과는 무시하지 않고 인증 실패로 처리한다. 만료된 정상 행만 정리한다.
- diagd의 helper pipe 응답 대기와 클라이언트 프레임 읽기에 monotonic deadline 기반 제한 시간을 적용했다. helper 종료도 bounded wait 후 필요하면 해당 child만 종료·회수한다. 결과 문자열만으로 성공을 응답하지 않고 helper의 정상 종료 코드까지 확인한다.
- 이 변경은 기능 브랜치의 소스에 반영되었지만, 현재 Windows Local Commander 연결이 다시 offline으로 전환되어 Ubuntu pull/build 및 runtime 검증은 아직 수행하지 못했다. 기존 운영 서비스, helper 설치, sudoers, secret 및 DRY-RUN 설정은 변경하지 않았다.
- 다음 검증은 별도 worktree/build 디렉터리에서 diagd/helper/launchd 빌드, protocol self-test, secret 미설치 fail-closed, 기본 helper에 reboot 심볼이 없는지 확인하는 것이다. 이후 replay DB malformed/duplicate/atomic recovery 및 helper timeout 경로를 별도 검증한다.


## 2026-12-13 helper child timeout cleanup 보강

- helper 응답/종료 timeout 후 기존 blocking `waitpid(..., 0)` cleanup은 SIGKILL 이후에도 무기한 대기할 수 있어 bounded cleanup으로 변경했다.
- cleanup은 해당 helper PID에만 SIGKILL을 보내고 `waitpid(WNOHANG)`을 monotonic deadline 동안 polling한다.
- 기한 내 회수되지 않은 단일 child PID는 pending 상태로 보관한다. pending child가 살아 있는 동안 새 helper 실행 요청은 `UNAVAILABLE`로 거부해 child가 중첩되지 않도록 한다.
- listener loop에서 pending child를 주기적으로 회수한다. ECHILD는 이미 child가 회수되었거나 더 이상 wait 대상이 아님을 의미하므로 해당 PID에 추가 kill을 보내지 않는다.
- 이 코드는 기능 브랜치에 반영되었으나 Ubuntu build/runtime 검증 전이다.

## 2026-12-13 Ubuntu SSH 재접속 상태

- Windows Local Commander는 online이며 실행 세션을 열 수 있었다.
- 기존에 확인된 LAN 및 overlay SSH endpoint로 접속을 재시도했으나 각각 TCP connect timeout과 SSH banner exchange timeout으로 실패했다.
- Windows 측 LAN subnet route와 로컬 neighbor cache는 확인했지만 원격 SSH 접속 성공으로 간주하지 않는다.
- 접속 대상 주소를 추측하거나 네트워크 scan을 하지 않는다. Ubuntu SSH 접근이 복구된 뒤 별도 worktree/build 디렉터리에서 최신 소스 검증을 이어간다.

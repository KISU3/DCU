# diagd SPEC

> 기준: `diagd/src/`, `diagd/CMakeLists.txt`, `diagd/tools/`, `diagd/tests/`
> 문서 원칙: 현재 코드 및 저장소의 배포 파일이 기준이다. 운영 호스트에서 확인한 값은 검증 이력으로 구분하며, 코드 기본값과 운영 override를 혼동하지 않는다.
> 갱신일: 2026-12-17

## 1. 목적과 책임

`diagd`는 Linux에서 TCP 기반의 인증된 관리 요청을 처리하는 데몬이다. 현재 지원 명령은 시스템 재부팅 요청과 reset reason 조회다. diagd는 TCP 연결·allow-list·프레임 중계·helper 프로세스 수명 관리를 담당하고, HMAC 인증·nonce 재전송 방지·resetreason 상태 파일 접근·실제 reboot syscall은 별도 privileged helper에 위임한다.

- Windows BAT 도구는 DPAPI(CurrentUser)로 보호한 32바이트 secret을 사용한다.

diagd는 자체적으로 systemd나 launchd의 책임을 대체하지 않으며, 임의 셸 명령을 실행하는 범용 원격 관리 인터페이스를 제공하지 않는다.

## 2. 저장소 구성

| 경로 | 역할 |
|---|---|
| `src/main.c` | diagd 환경 설정, listener 초기화, signal 및 accept loop |
| `src/diagd_internal.h` | 서버 모듈 간 공통 상수, 상태 및 함수 계약 |
| `src/io.c` | socket/pipe line I/O, timeout 및 완전 전송 |
| `src/protocol.c` | IPv4 allow-list, HELLO 판정, 포트 파싱 |
| `src/helper_client.c` | helper fork/exec, challenge/auth 중계, bounded wait, resetreason 시작 적재 |
| `src/helper_internal.h` | privileged helper 내부 함수 및 컴파일 옵션 계약 |
| `src/reboot_helper.c` | helper action dispatch만 수행 |
| `src/auth.c` | secret challenge, HMAC-SHA-256, TTL/replay 인증 및 action 결과 |
| `src/secure_io.c` | secret 파일 검증, hex codec, 완전 쓰기 |
| `src/replay.c` | replay record parsing 및 원자적 nonce DB 갱신 |
| `src/reset_reason.c` | resetreason marker 소비 및 reboot 전 원자적 기록 |
| `CMakeLists.txt` | Linux/C11 빌드, OpenSSL Crypto 연결, helper 및 테스트 타깃 |
| `tests/test_resetreason_helper.sh` | helper의 resetreason 파일 소비·검증 테스트 |
| `tests/test_resetreason_startup.sh` | listener 준비 전후 resetreason 소비 순서 및 오류 fallback 테스트 |
| `tools/diagd-register.bat` | 32바이트 secret 생성·원격 설치·Windows DPAPI 보호 |
| `tools/diagd-reboot.bat` | 사용자 확인 후 인증된 reboot 요청 |
| `tools/diagd-get-resetreason.bat` | 인증된 resetreason 조회 |
| `tools/install-diagd-security.sh` | legacy helper/security 설치 경로 |
| `tools/dcu-diagd-set-secret` | root 권한으로 secret을 설치하는 전용 도구 |
| `tools/.gitignore` | 로컬 secret 및 생성물의 추적 방지 |
| `deploy/dcu-diagd-test.service` | legacy DCU-REBOOT-V1 시험용 diagd unit; 현재 배포에 사용하지 않음 |
| `deploy/dcu-reboot.service` | legacy DCU-REBOOT-V1 systemd reboot helper unit; 현재 helper 구조에서 사용하지 않음 |
| `deploy/sudoers.dcu-reboot.template` | legacy DCU-REBOOT-V1 sudoers 예시; 설치 금지, 현재 고정 helper 권한 모델과 무관 |

`deploy/` 아래 세 파일과 `AUTHENTICATED-REBOOT.md`는 폐기된 DCU-REBOOT-V1 대안의 이력 보존 자료다. 현재 DCU1 helper 배포에 설치하거나 활성화하지 않는다.

서버 처리, privileged helper 인증, 상태 파일 처리를 별도 컴파일 단위로 분리한다. 분리는 내부 책임만 바꾸며 DCU1 wire protocol, helper action 이름, Windows BAT 입력/응답 계약은 유지한다.

## 3. 실행 및 빌드 모델

- Linux 전용 C11 프로그램이며 CMake 최소 버전은 3.16이다.
- `diagd`와 `dcu-diagd-reboot-helper`는 동일한 runtime output directory에 생성한다.
- OpenSSL Crypto가 필요하다.
- 컴파일 경고 옵션은 `-Wall -Wextra -Wpedantic`이다.
- 모든 C 소스는 저장소 `RULES.md`의 K&R 중괄호 배치 규칙을 따른다.
- diagd의 기본 helper 경로는 `/usr/libexec/dcu-diagd-reboot-helper`이며 CMake의 `DIAGD_HELPER_PATH`로 변경한다.
- CMake cache 설정은 `DIAGD_OUTPUT_DIRECTORY`, `DIAGD_HELPER_PATH`, `DIAGD_SECRET_FILE`, `DIAGD_REPLAY_DIR`, `DIAGD_RESET_REASON_DIR`이다.
- `DIAGD_ENABLE_REAL_REBOOT`은 deprecated 호환 옵션이며 실제 효과가 없다. 실제 reboot syscall은 helper 타깃의 `DIAGD_HELPER_ENABLE_REAL_REBOOT` 및 `DCU_ENABLE_REAL_REBOOT`으로만 제어한다. 배포 시 helper 옵션을 반드시 확인한다.
- CMake 소스 기본값은 helper의 실제 reboot 비활성(OFF), 반면 저장소의 `topic/opt-dcu-runtime.md`에 기록된 2026-12-16 운영 빌드는 실제 reboot 지원 ON이었다. 빌드 디렉터리의 cache와 운영 바이너리를 확인하지 않고 기본값만으로 운영 상태를 단정하지 않는다.
- CTest는 `diagd_resetreason_helper`, `diagd_resetreason_startup`, `diagd_protocol_self_test` 세 테스트를 등록한다. resetreason 두 테스트는 root가 아니면 exit 77로 skip될 수 있다. startup 테스트는 helper 테스트 뒤 실행되며 resource lock을 공유한다. protocol self-test는 root 권한이 필요하지 않다.

일반 빌드 예:

```sh
cmake -S diagd -B build/diagd
cmake --build build/diagd --parallel
ctest --test-dir build/diagd --output-on-failure
```

운영 경로 및 compile definitions는 실제 배포 설정에 맞춰 명시한다. 운영 reboot 동작 테스트는 별도 명시적 승인 없이는 수행하지 않는다.

## 4. diagd 프로세스 초기화와 종료

### 4.1 환경 설정

`main()`은 다음 환경 변수를 읽는다.

- `DIAGD_BIND_ADDRESS`: bind IPv4 주소. 미설정/빈 값이면 `0.0.0.0`.
- `DIAGD_ALLOWED_CLIENT`: 허용할 단일 IPv4 주소. 미설정/빈 값이면 `127.0.0.1`로 제한하고 경고를 기록한다.
- `DIAGD_PORT`: TCP 포트. 미설정이면 47000.

주소는 IPv4 `inet_pton`으로 검증한다. 포트는 숫자 문자열만 허용하며 1~65535 범위 외 값, 공백, 후행 문자는 거부한다. 잘못된 설정이면 listener 생성 전에 종료한다.

### 4.2 listener

- `socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0)`로 IPv4 TCP socket을 생성한다.
- `SO_REUSEADDR` 설정 후 지정 주소/포트에 bind하고 backlog 8로 listen한다.
- `SIGTERM` 및 `SIGINT`는 handler에서 종료 플래그를 설정한다. SIGPIPE는 무시한다.
- accept 루프는 select를 사용하고 최대 500ms 간격으로 종료 상태를 확인한다.
- 수락한 연결은 순차적으로 처리한 뒤 닫는다. 현재 구현은 다중 worker/thread 기반 병렬 요청 처리를 하지 않는다.

### 4.3 연결 및 I/O 제한

- line buffer 최대 크기는 512바이트다.
- socket 및 helper pipe의 line read는 monotonic deadline 기반 poll을 사용하며 기본 timeout은 8000ms다.
- socket send timeout도 8초로 설정한다.
- CR 등 제어문자와 ASCII printable 범위를 벗어난 문자는 거부한다.
- send/write는 EINTR 및 부분 쓰기를 처리한다.
- helper 자식 종료 대기는 1000ms 제한이며, timeout 시 SIGKILL 및 bounded reap을 시도한다. 아직 종료되지 않은 자식은 pending 상태로 보관하고 다음 요청을 UNAVAILABLE로 거부한다.


### 4.4 Bind 실패와 재기동 책임

- diagd는 설정된 IPv4 주소에 bind/listen을 시도한다. 주소가 아직 로컬 인터페이스에 할당되지 않은 경우(예: 부팅 중 Tailscale 주소 준비 전) bind는 `EADDRNOTAVAIL`(`Cannot assign requested address`)로 실패할 수 있다.
- 현재 diagd 자체에는 주소가 준비될 때까지 대기하는 별도 retry loop가 없다. listener 초기화 실패는 시작 실패로 처리되어 프로세스가 종료된다.
- 재시작 책임은 상위 launchd에 있다. launchd는 자식 시작 실패 후 앱별 1000ms backoff를 적용하고 diagd를 다시 실행한다. 따라서 주소가 준비되면 후속 실행에서 bind/listen이 성공한다.
- 이 재시도는 launchd의 일반적인 자식 시작 실패 정책을 이용한 복구이며, Tailscale 준비 완료를 직접 감지하거나 특정 횟수 안에 성공을 보장하지 않는다. 재시도 횟수 제한은 없고, 계속 실패하면 반복 재시작과 로그가 발생할 수 있다.
- listener bind/listen 성공 뒤에만 resetreason marker를 소비한다. 따라서 bind 실패로 diagd가 재시작되는 동안 marker는 소비되지 않는다.

### 4.5 Reboot 응답과 TCP 연결 종료

- helper는 reboot marker 기록 후 `REBOOTING` 응답을 flush하고 reboot syscall을 호출한다. 실제 시스템 종료가 시작되면 TCP 연결이 응답 전달 직후 또는 클라이언트가 결과 줄을 읽기 전에 끊길 수 있다.
- Windows reboot 도구에서 인증 프레임 전송 뒤 `ReadLine`이 EOF 또는 socket 예외를 반환하는 것은 reboot로 인한 연결 종료와 양립 가능한 결과다. 단, 연결 종료만으로 서버가 reboot 요청을 수락했다고 확정할 수는 없다.
- 클라이언트는 이 상황을 일반적인 인증 실패와 구분해 “요청 전송 후 연결이 종료됨; 재접속하여 상태 확인 필요”로 안내해야 한다. 재접속 후 인증된 Reset Reason 조회에서 `RESET_REASON 1`을 확인하는 것이 marker 기반 reboot 완료 검증 절차다.
- `DRY-RUN`은 명시적 서버 응답을 받은 경우에만 reboot 미수행으로 판정한다. `REBOOTING`은 명시적 응답을 받은 경우 요청 수락 응답으로 판정한다. EOF/예외는 결과 미확정 상태이며 성공 또는 실패로 단정하지 않는다.

## 5. 네트워크 프로토콜: DCU1

모든 프레임은 ASCII 한 줄이며 LF로 끝난다. 프로토콜은 HMAC 인증을 제공하지만 전송 내용을 암호화하지 않는다. 신뢰된 LAN/VPN에서만 사용하고 공용 인터넷에 직접 노출하지 않는다.

### 5.1 최초 인사말

일반 reboot 요청:

```text
DCU1 HELLO
```

resetreason 조회:

```text
DCU1 HELLO GET_RESET_REASON
```

다른 문자열은 INVALID로 거부한다. 허용 여부를 검사하기 전에 peer IPv4 주소가 `DIAGD_ALLOWED_CLIENT`와 정확히 일치해야 한다. 불일치 시 REJECTED를 반환한다.

### 5.2 challenge 및 인증

diagd는 action에 맞는 helper를 fork/exec하고 helper의 stdout challenge를 클라이언트로 중계한다.

```text
DCU1 CHALLENGE <issued_unix_seconds> <nonce_hex>
```

- nonce는 helper가 `getrandom()`으로 생성하는 32바이트 난수이며 64자리 소문자 hex다.
- 발급 시각은 Unix epoch 초 단위다.
- 고정 client ID는 `windows-admin`이다.
- 클라이언트는 다음 payload의 HMAC-SHA-256을 계산한다.

```text
DCU1
windows-admin
<issued_unix_seconds>
<nonce_hex>
<action>
```

마지막 줄바꿈 LF도 HMAC 입력에 포함한다. action은 reboot 또는 get_reset_reason이다.

클라이언트 응답:

```text
DCU1 AUTH windows-admin <64-lowercase-hex-mac>
```

helper는 secret 파일, client ID, MAC 형식, HMAC 값, timestamp(발급 후 30초 이내), nonce 중복 여부를 확인한다. MAC 비교는 `CRYPTO_memcmp`를 사용한다. 인증 후 secret, nonce, MAC buffer 및 payload를 cleanse한다.

### 5.3 결과 프레임

| 상황 | helper/diagd 응답 |
|---|---|
| helper 인증 실패 또는 프로토콜 오류 | `AUTH-FAILED` |
| helper 실행/pipe 생성 불가 또는 이전 helper 종료 대기 | `UNAVAILABLE` |
| 잘못된 HELLO | `INVALID` |
| allow-list 불일치 | `REJECTED` |
| 인증된 dry-run reboot | `DRY-RUN` |
| 실제 reboot 요청 직전 | `REBOOTING` |
| reboot marker 기록 또는 syscall 실패 | `REBOOT-FAILED` |
| 인증된 resetreason 조회 | `RESET_REASON 0` 또는 `RESET_REASON 1` |

diagd는 reboot action에서 helper의 정상 종료와 DRY-RUN/REBOOTING 응답을 확인한다. 조회 action에서는 helper AUTH-OK를 확인한 뒤 시작 시 메모리에 적재한 resetreason 값을 반환한다. 인증 실패나 helper 오류는 성공 응답으로 바꾸지 않는다.

## 6. privileged helper

### 6.1 허용 action

helper는 인자 하나만 받으며 다음 action 외에는 AUTH-FAILED와 종료 코드 2를 반환한다.

- `reboot`: challenge-response 인증 후 dry-run 또는 실제 reboot
- `get_reset_reason`: challenge-response 인증 후 AUTH-OK
- `consume_reset_reason`: 내부 시작 초기화용 one-shot marker 소비. 이 action은 네트워크 인증 action이 아니다.

helper는 shell을 실행하지 않는다. diagd는 helper 경로를 절대 경로로 실행하고 action을 고정 문자열로 전달한다.

### 6.2 secret 검증

- secret은 32 raw bytes다.
- `O_NOFOLLOW | O_CLOEXEC`로 열고 regular file, root 소유, group/other 권한 없음, 정확히 32바이트인지 확인한다.
- 기본 소스 경로는 `/etc/dcu/diagd.key`; CMake compile definition으로 배포 경로를 바꿀 수 있다.
- Windows 등록 도구는 별도 로컬 DPAPI CurrentUser 보호 파일을 사용한다. 평문 secret은 저장소에 커밋하지 않는다.

### 6.3 replay 방지

- replay 상태 기본 디렉터리는 `/var/lib/dcu-diagd`, 파일은 `nonces`, lock 파일은 `nonces.lock`이다.
- 고정 lock을 사용해 동시 기록을 직렬화한다.
- 기존 레코드를 검증·정리하고 새 nonce를 기록하며, 임시 파일 작성 후 rename/fsync 방식으로 갱신한다.
- TTL은 30초이며 replay 파일 최대 크기는 1MiB다.
- 디렉터리·파일 소유권, mode, symlink 및 파일 종류를 검증한다. 안전하지 않은 상태는 fail-closed 한다.

### 6.4 실제 reboot 및 marker

helper가 `DCU_ENABLE_REAL_REBOOT` 없이 빌드되면 인증 성공 후 DRY-RUN을 반환하고 재부팅하지 않는다.

활성 빌드에서는 reboot 전에 resetreason marker를 안전한 임시 파일로 작성하고 fsync/rename 및 디렉터리 fsync를 수행한다. marker 기록에 실패하면 reboot를 취소한다. 이후 REBOOTING 응답을 flush하고 sync 후 `reboot(RB_AUTOBOOT)`을 호출한다. syscall 실패 시 REBOOT-FAILED를 반환한다.

## 7. resetreason one-shot 상태

### 7.1 시작 시 적재

listener가 bind/listen에 성공한 다음 `load_reset_reason()`이 helper의 `consume_reset_reason` action을 실행한다. listener 준비 전에 marker를 소비하지 않는 이유는 네트워크 초기화 실패로 diagd가 재시작될 때 one-shot marker가 사라지는 것을 방지하기 위해서다.

- helper 출력은 `RESET_REASON 1` 또는 `RESET_REASON 0`이어야 한다.
- 성공하면 값을 전역 메모리 `reset_reason`에 저장하고 `reset_reason_valid`를 true로 설정한다.
- helper 실행, pipe, timeout, 종료 코드 또는 출력 검증 실패 시 메모리 기본값 0을 유지하고 unavailable 경고를 기록한다. 데몬은 listener를 유지한다.
- 현재 구현은 시작 시점의 값을 메모리에 보관한다. 이후 조회 요청은 파일을 다시 읽지 않고 해당 값을 반환한다.

### 7.2 소비 규칙

helper는 `DCU_RESET_REASON_DIR/resetreason`을 dirfd/openat 및 O_NOFOLLOW로 접근한다. 디렉터리와 파일의 소유권·권한·형식, marker 내용 0 또는 1을 검사한다. 유효한 marker는 소비 후 삭제하며, marker가 없으면 RESET_REASON 0을 반환한다. 손상되거나 안전하지 않은 marker는 보존하고 helper를 비정상 종료하며 stdout에 RESET_REASON 프레임을 쓰지 않는다. 이 경우 diagd는 helper 실패로 판정해 기본값 0을 사용하되 `reset_reason_valid=false`를 유지한다.

### 7.3 저장 위치 주의

CMake 소스 기본값은 `/var/lib/dcu-resetreason`이지만 운영 통합 런타임은 compile definition으로 `/opt/dcu/state/resetreason`을 사용하도록 구성된 이력이 있다. 저장소의 소스 기본값, CMake cache, 실제 운영 바이너리 compile definition을 각각 확인한다.

## 8. Windows 관리 도구

- `diagd-register.bat`: 관리자 승인이 필요한 1회 등록 흐름. 32바이트 random key를 생성하고 임시 파일을 SCP로 업로드, 원격 전용 setter를 통해 설치한 다음 DPAPI CurrentUser로 보호해 `%LOCALAPPDATA%\DCU\diagd.key.dpapi`에 저장한다. 임시 평문 파일과 메모리 key buffer를 정리한다.
- `diagd-reboot.bat`: 대상 host/port를 입력받고 REBOOT 문자열을 입력해야 진행한다. DPAPI secret을 복호화하고 HMAC challenge-response를 수행한다. DRY-RUN과 REBOOTING을 구분한다.
- `diagd-get-resetreason.bat`: 동일 인증을 사용하되 HELLO action을 GET_RESET_REASON으로 지정하고 RESET_REASON 0/1 응답만 성공으로 인정한다.
- BAT는 inline PowerShell을 사용하며 별도 PS1 sidecar를 두지 않는다.
- secret 원문, DPAPI blob, 실제 host/account 값은 공개 로그나 문서에 포함하지 않는다.


### Reboot 요청 후 후속 조회 시점

- Windows 관리 클라이언트는 reboot 요청을 한 번만 전송한다. `REBOOTING` 응답을 받았거나 요청 전송 후 EOF/socket 예외로 연결이 종료되면, 기존 TCP 연결에서 후속 명령을 보내지 않는다.
- reboot 요청 전송 이후 기본 90초(운영 허용 범위 60~120초)를 대기한 다음 새 TCP 연결을 만들고 인증을 다시 수행한다. 이후 `DCU1 HELLO GET_RESET_REASON`으로 Reset Reason 조회를 전송한다.
- 후속 조회는 reboot 요청과 별도 연결·별도 인증 세션이어야 한다. 연결 종료 직후 즉시 재접속하거나 동일 연결에서 명령을 이어 보내지 않는다.
- `RESET_REASON 1`을 받으면 reboot 완료를 검증한다. `RESET_REASON 0` 또는 재접속·인증·조회 실패는 reboot 성공으로 판정하지 않고 미확정으로 보고한다. reboot 요청 자체를 자동 재전송하지 않는다.
- 90초 대기는 클라이언트 기본 운용 정책이다. 호스트 부팅·네트워크 준비 시간이 더 길 수 있으므로 후속 조회 실패만으로 실제 reboot 실패를 단정하지 않는다. 필요하면 추가 대기 후 조회를 재시도하되 reboot 요청은 반복하지 않는다.
- 현재 `diagd-reboot.bat` 구현은 90초 대기 후 최대 9회 조회한다. 조회 사이 간격은 15초이며, `RESET_REASON 0`과 연결/인증/조회 오류는 미확정으로 취급하고 다음 조회를 시도한다. 9회 모두 `RESET_REASON 1`을 확인하지 못하면 실패가 아닌 미확정 안내로 종료하며 reboot 요청은 재전송하지 않는다.

## 9. 테스트와 검증

### 자동 테스트

- `diagd_resetreason_helper`: marker 없음, 1 소비, 이후 기본 0, 0 소비, 잘못된 값/길이의 marker 실패 및 보존, symlink 거부, group-writable directory 거부 등을 검증한다. root 권한이 없으면 skip(77)한다.
- `diagd_resetreason_startup`: listener bind 실패 시 marker를 소비하지 않는지, listener 성공 뒤 소비되는지, helper 오류 시 기본 0으로 계속 서비스하는지 검증한다. root 권한이 없으면 skip(77)한다.

CTest `diagd_auth_replay_integration`은 테스트 전용 helper의 실제 challenge-response 경계에서 정상 HMAC, 변조 MAC 거부, replay nonce 재사용 거부 및 reboot DRY-RUN을 검증한다. TCP listener, IPv4 allow-list, Windows BAT까지 포함한 네트워크 종단 간 검증은 아직 별도 후속 항목이다.
- diagd 실행 파일의 `--self-test`: HELLO 허용/거부, port parser 경계 및 잘못된 문자열을 검증한다.

### 운영 검증과 안전 경계

운영 이력은 `topic/opt-dcu-runtime.md` 및 날짜별 `logs/`를 참조한다. 저장소 문서만으로 현재 호스트의 서비스 상태를 추정하지 않는다. 실제 reboot, 서비스 중단, secret 교체 및 운영 상태 삭제는 명시적 승인 후 수행한다. DRY-RUN 빌드 테스트와 실제 reboot 검증을 구분한다.

## 10. 현재 구현의 제한 및 불일치 점검

- IPv4 단일 주소 allow-list만 지원한다. IPv6 listener/allow-list, TLS 암호화, 복수 client identity, 다중 helper worker는 구현되어 있지 않다.
- HMAC은 인증과 무결성만 제공하며 통신 암호화를 제공하지 않는다.
- 연결 처리는 순차적이며 helper의 I/O 및 종료 대기에 제한 시간을 둔다.
- 조회 응답은 diagd 시작 시 적재한 값이므로 실행 중 외부에서 marker를 변경해도 즉시 반영되지 않는다.
- CMake 기본 경로와 `/opt/dcu` 운영 경로는 다를 수 있다. 운영 설정을 문서 기본값으로 일반화하지 않는다.
- 저장소에 있는 legacy 보안 설치 스크립트의 sudoers 기반 배포 방식과 현재 `/opt/dcu` 운영 통합 방식은 별개다. 실제 설치된 helper 경로·권한·unit을 확인한 뒤 한 가지 모델만 운영 기준으로 취급한다.
- `systemd/dcu-launchd.service` 및 `systemd/dcu.service`가 함께 저장소에 존재한다. 현재 운영 단일 서비스가 dcu.service라는 기록과 저장소 내 legacy unit 존재 사실을 구분한다.

## 11. 소스 모듈 및 함수 인벤토리

| 파일 | 함수 | 책임 |
|---|---|---|
| `src/main.c` | `on_signal`, `main` | 종료 플래그, 설정 검증, listener 및 accept loop |
| `src/io.c` | `send_all`, `write_all` | 부분 전송/쓰기 및 EINTR 처리 |
| `src/io.c` | `remaining_ms`, `read_line_timeout` | monotonic deadline 기반 bounded line read |
| `src/protocol.c` | `allowed_peer`, `valid_hello`, `parse_port` | IPv4 allow-list, DCU1 HELLO 및 포트 입력 검증 |
| `src/helper_client.c` | `reap_pending_child`, `terminate_child_bounded`, `wait_child_bounded` | helper 자식 회수 및 제한 종료. `reap_pending_child`는 main loop가 호출하는 모듈 공개 함수 |
| `src/helper_client.c` | `load_reset_reason`, `process_client` | listener-ready resetreason 적재, helper 실행 및 인증 프레임 중계 |
| `src/reboot_helper.c` | `main` | 고정 action allow-list와 action dispatcher |
| `src/auth.c` | `helper_run_authenticated_action` | challenge 생성, HMAC/TTL/replay 인증, DRY-RUN 또는 reboot action |
| `src/secure_io.c` | `load_secret`, `to_hex`, `hex_nibble`, `from_hex_32`, `write_all` | root secret 검증, hex 변환 및 완전 쓰기 |
| `src/replay.c` | `parse_replay_record`, `record_nonce` | replay DB 레코드 검증 및 lock/atomic replace |
| `src/reset_reason.c` | `consume_reset_reason`, `write_reset_reason` | one-shot marker 검증·소비 및 reboot marker 기록 |

## 11.1 인증 reboot 및 Reset Reason 아키텍처

현재 구현의 인증 reboot 흐름은 다음과 같다.

1. Windows 관리 도구는 DPAPI CurrentUser로 보호한 32바이트 secret을 복호화하고 TCP 연결 후 `DCU1 HELLO` 또는 `DCU1 HELLO GET_RESET_REASON`을 보낸다.
2. diagd는 peer IPv4 allow-list를 검사하고 고정 action에 해당하는 privileged helper를 실행한다. diagd는 challenge와 인증 프레임을 중계하며 secret이나 HMAC을 직접 처리하지 않는다.
3. helper는 연결별 256-bit nonce와 발급 시각을 생성하고 HMAC-SHA-256 응답, 30초 TTL, replay 저장소를 검증한다. MAC 비교는 constant-time으로 수행한다.
4. reboot action은 실제 reboot 활성화 빌드에서 marker를 안전하게 기록하고 응답을 flush한 뒤 reboot syscall을 수행한다. 비활성 빌드는 DRY-RUN으로 종료한다.
5. resetreason 조회는 diagd 시작 시 listener 준비가 완료된 뒤 helper가 marker를 한 번 소비해 메모리에 적재한 값을 반환한다. 조회 요청마다 marker 파일을 다시 읽지 않는다.

helper는 `reboot`, `get_reset_reason`, `consume_reset_reason`의 고정 action만 허용한다. 임의 명령, 셸, 사용자 지정 경로 인자는 제공하지 않는다. 상세 프레임 형식, 파일 검증, 실패 응답 및 테스트는 이 SPEC의 5~9절을 단일 기준으로 한다.

과거 `diagd/AUTHENTICATED-REBOOT.md`는 DCU-REBOOT-V1 및 sudoers/systemd helper unit 기반의 폐기된 설계다. 현재 구현의 설계 근거로 사용하지 않는다. 과거 통합 설계 기록은 `topic/launchd-diagd.md`에 남아 있지만 현재 동작 기준은 본 SPEC과 소스다.

## 12. 운영 계약 및 배포 불변조건

이 절은 현재 운영 전환 이력에서 확인된 계약을 정리한다. 코드 기본값과 다를 수 있으므로 운영 배포 시 실제 CMake cache, compile definitions, 파일 메타데이터 및 systemd effective 설정을 확인한다.

- 배포 실행 파일은 `/opt/dcu/bin/diagd`, `/opt/dcu/bin/dcu-diagd-reboot-helper`이며 helper 경로는 compile definition과 일치해야 한다.
- 운영 helper는 `root:dcu-diagd`, mode `4750`으로 설치한다. diagd는 전용 `dcu-diagd` 계정으로 실행하며 helper 실행 권한은 해당 그룹에 한정한다.
- 운영 secret은 `/opt/dcu/config/diagd.key`에 두고 `root:root 0600`을 요구한다. replay 상태는 `/opt/dcu/state/replay`, resetreason marker는 `/opt/dcu/state/resetreason`을 사용한다. 두 상태 경로는 root 소유이며 group/other 쓰기를 허용하지 않는다.
- 운영 환경 변수는 `/opt/dcu/config/diagd.env`에서 공급한다. host별 bind 주소와 허용 client 주소는 저장소에 넣지 않는다. 현재 운영 조회/인증 경로는 TCP 47000 및 Windows client ID `windows-admin` 계약을 사용한다.
- 운영 빌드는 helper의 실제 reboot 지원을 활성화한 상태로 배포된 이력이 있다. CMake 소스 기본값은 OFF이므로 운영 cache/compile definition을 명시적으로 검증한다. 테스트 빌드는 운영 state/secret과 분리하고 실제 reboot 옵션을 OFF로 한다.
- Windows 등록·reboot·resetreason BAT는 기존 DCU1 프로토콜과 DPAPI CurrentUser 저장 계약을 유지한다. secret 원문과 DPAPI blob은 출력·저장소 기록 대상이 아니다.
- resetreason marker는 reboot 전에 원자적으로 기록되고, diagd가 listener bind/listen에 성공한 뒤 helper의 `consume_reset_reason`으로 소비한다. 성공 값은 diagd 프로세스 메모리에 고정되며 이후 조회는 그 값을 반환한다. listener 준비 실패 시 marker를 소비하지 않는다.
- reboot 요청은 Windows BAT의 명시적 `REBOOT` 확인과 인증을 요구한다. 운영 실제 reboot 검증은 별도 승인 후에만 수행한다.
- 운영 로그는 journald를 기본으로 사용한다. 운영 교체 시 기존 바이너리 rollback 사본을 확보하고 새 diagd/helper 검증 후 서비스 재시작 여부를 승인 범위 안에서 결정한다.

## 13. 변경 규칙

diagd 소스, CMake, Windows 도구, 테스트 또는 배포 방식이 바뀌면 이 문서를 같은 변경에서 갱신한다. 실제 코드에 없는 기능을 명세의 현재 구현으로 기록하지 않는다. 검증 결과는 명령·환경·성공/실패·skip 여부를 구분하고, 수행하지 않은 실제 reboot를 성공으로 표현하지 않는다.

## 14. HMAC 인증 및 replay 통합 테스트

- CTest의 `diagd_auth_replay_integration`은 별도 테스트 전용 helper 실행 파일을 사용한다. 운영 helper의 secret/replay/resetreason 경로를 공유하지 않는다.
- 테스트 helper는 테스트 빌드 디렉터리 아래의 secret 파일과 replay 디렉터리를 compile definition으로 고정한다. 테스트 secret은 스크립트가 임의의 고정 32바이트 값으로 생성하며 root 소유·0600 권한을 적용한다.
- 테스트는 helper의 실제 stdin/stdout challenge-response 경계를 통해 다음을 검증한다.
  - 올바른 HMAC-SHA-256 응답과 신규 nonce는 `get_reset_reason`에서 `AUTH-OK` 및 종료 코드 0을 반환한다.
  - MAC이 변조되면 `AUTH-FAILED` 및 종료 코드 2를 반환한다.
  - challenge nonce가 이미 기록된 replay DB를 만나면 유효 MAC이어도 `AUTH-FAILED` 및 종료 코드 2를 반환한다.
  - `reboot` action은 테스트 helper의 real-reboot 비활성 빌드에서 `DRY-RUN`을 반환한다. 실제 reboot syscall은 테스트에서 활성화하지 않는다.
- 통합 테스트는 root 권한이 필요하므로 root가 아니면 CTest skip code 77로 처리한다.
- 이 테스트는 helper 내부 인증·nonce 검증과 action dispatch를 검증한다. TCP listener, IPv4 allow-list 및 Windows BAT 전체를 포함한 종단 간 네트워크 테스트는 별도 범위다.


### 수동 TC: 일반 OS 재부팅과 diagd 요청 재부팅의 Reset Reason 구분

| 항목 | 내용 |
|---|---|
| 목적 | 일반 Ubuntu 재부팅과 diagd 인증 reboot 경로가 서로 다른 Reset Reason을 남기는지 확인한다. |
| 사전 조건 | 운영 diagd 서비스가 정상 실행 중이고 인증된 Reset Reason 조회 경로가 준비되어 있어야 한다. |
| TC-RESET-01 절차 | diagd reboot 프로토콜/BAT를 사용하지 않고 승인된 관리 경로로 일반 OS 재부팅을 수행한다. 호스트 재기동 및 서비스 준비를 기다린 뒤 새 인증 세션으로 `GET_RESET_REASON`을 조회한다. |
| TC-RESET-01 기대 결과 | `RESET_REASON 0`이며, 부팅 journal에 `resetreason loaded: 0`이 기록된다. 이는 일반 OS 재부팅에 diagd reboot marker가 없기 때문이다. |
| TC-RESET-02 절차 | 별도 승인 후 diagd 인증 reboot 요청을 1회 수행하고, 재기동 후 새 연결·새 인증 세션으로 Reset Reason을 조회한다. |
| TC-RESET-02 기대 결과 | `RESET_REASON 1`이며, 부팅 journal에 `resetreason loaded: 1`이 기록된다. reboot 요청을 자동 재전송하지 않는다. |
| 공통 확인 | `dcu.service`가 active이고 인증 listener가 준비된 뒤 조회한다. 조회 응답과 현재 부팅 journal을 함께 확인한다. |
| 안전 경계 | 실제 재부팅을 수반하므로 자동 CTest에 포함하지 않는다. 운영 환경에서는 사용자 명시 승인 후 수동 수행하며, DRY-RUN/단위 테스트 결과와 실제 reboot 검증을 혼동하지 않는다. |

**실측 기준 결과(2026-12-17):** 일반 `systemctl reboot` 후 `RESET_REASON 0`, diagd 인증 reboot 후 `RESET_REASON 1`을 각각 확인했다. 두 경로는 별도 수동 TC로 유지한다.

## 15. C 소스 코딩 규칙 정합성

- diagd 및 privileged helper의 모든 C 함수는 저장소 공통 규칙에 따라 K&R 중괄호 스타일을 사용한다.
- 함수의 지역 변수는 함수 시작 부분에 모아 선언하며, 실행문 이후나 조건문·반복문 내부에서 새 지역 변수를 선언하지 않는다.
- 각 함수의 `return` 문은 최대 1개이며, 오류·성공 분기는 결과 변수와 단일 종료 지점으로 구성한다.
- 이 규칙 정비는 프로토콜, 인증, replay 보호, resetreason marker 소비 및 reboot helper의 기능 계약을 변경하지 않는 코드 구조 개선이다. 기존 CTest 회귀 테스트를 통해 해당 동작을 재검증한다.

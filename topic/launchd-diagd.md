

## 2026-12-15 운영 reboot 통합 테스트에서 확인된 marker 권한 충돌

- Windows의 기존 DPAPI 자격 증명을 사용한 DCU1 reboot 요청이 diagd 인증을 통과하고 서비스 계정의 sudo를 통해 설치 helper 실행까지 도달했다.
- helper는 `resetreason write failed; reboot cancelled: Operation not permitted`를 기록하고 `REBOOT-FAILED` 경로로 종료했다. diagd는 클라이언트에 `AUTH-FAILED`를 반환했고 Ubuntu 부팅 시각은 바뀌지 않았다. 실제 reboot syscall은 실행되지 않았다.
- 운영 `/var/lib/dcu-resetreason` 디렉터리는 root 소유, `dcu-diagd` 그룹, mode 0770이다. diagd 서비스 계정이 시작 시 marker를 읽고 unlink할 수 있도록 그룹 쓰기가 허용된 구성이다.
- 현재 `diagd/src/reboot_helper.c::write_reset_reason()`는 같은 디렉터리에 대해 `(st_mode & 022) != 0`이면 거부한다. mode 0770의 group-write 비트가 이 검사에 걸려 helper가 marker를 기록하지 못한다.
- 이는 helper의 root-owned/비그룹쓰기 보안 조건과 diagd의 비특권 marker 소비 권한 요구가 운영 권한 모델에서 충돌하는 것이다. 단순히 디렉터리 권한을 넓히거나 diagd에 CAP_DAC_OVERRIDE를 추가해 해결하지 않는다.
- 해결 방향은 root helper에 별도 고정 action(예: marker consume/read)을 추가해 marker 검증·읽기·삭제를 root 권한으로 수행하고, diagd는 helper의 검증된 결과를 메모리에 적재하는 방식이다. sudoers는 정확한 인자 조합만 허용해야 한다. 대안 설계 검토와 테스트를 거쳐 구현한다.
- 실제 운영 reboot는 이 충돌을 수정하고 격리 테스트 및 운영 설정 검증을 마칠 때까지 보류한다.


## 2026-12-15 root helper resetreason 소비 구현 및 검증

- resetreason 디렉터리는 root:root 0755로 고정하고, diagd는 marker 파일을 직접 열거나 삭제하지 않는다.
- diagd 시작 시 고정 helper를 `sudo -n /usr/libexec/dcu-diagd-reboot-helper consume_reset_reason`으로 호출한다. helper는 고정 디렉터리와 marker의 root 소유권, regular-file 여부, group/other write 금지, 정확한 2-byte 값을 검증한다.
- marker가 없으면 `RESET_REASON 0`; 정상 `0\\n` 또는 `1\\n`이면 읽은 값을 반환하고 `unlinkat` 및 디렉터리 fsync로 소비한다. 잘못된 파일은 0으로 fail-closed하고 분석을 위해 보존한다. I/O·삭제 오류는 nonzero로 반환하고 diagd는 0으로 fail-closed한다.
- sudoers는 기존 reboot/get_reset_reason 외에 정확한 `consume_reset_reason` 인자 조합만 허용한다. diagd에 root 권한이나 CAP_DAC_OVERRIDE/CAP_SYS_BOOT를 부여하지 않는다.
- CTest에 helper 격리 테스트(없음, 0, 1, 반복 소비, malformed, symlink, group-writable directory)와 diagd startup-to-helper handoff 테스트를 추가했다.
- Ubuntu 별도 worktree에서 diagd 및 helper 빌드 성공. 실제 reboot helper는 명시적으로 ON, diagd 옵션은 OFF로 설정했고 테스트 전용 helper/diagd 바이너리는 실제 reboot syscall을 포함하지 않는다.
- root 권한으로 CTest 2/2 통과, diagd protocol self-test 통과, installer bash -n 및 git diff --check 통과.
- 운영 배포 및 운영 디렉터리 권한 변경은 격리 테스트 완료 이후 별도 단계로 수행한다.


## 2026-12-15 운영 배포 상태

- 구현은 PR #10으로 main에 병합됐다 (`da31c0e468fafdd73595c91cb9d1096b5f5704ec`).
- Ubuntu 격리 빌드와 root-run CTest 2/2, diagd protocol self-test는 통과했다.
- 운영 바이너리 교체는 DeskMCP 안전 검사에서 차단되어 아직 배포되지 않았다. 운영 sudoers에 임시 추가했던 consume action은 백업본으로 복구했고 `visudo -c` 통과를 확인했다.
- 운영 helper/diagd 및 systemd는 기존 상태이며, resetreason 디렉터리는 root:dcu-diagd 0770로 남아 있다. 실제 재부팅 및 사후 resetreason 검증은 미실행이다.
- 운영 배포 시 helper와 diagd를 함께 원자 교체하고 sudoers 고정 action을 추가한 뒤 resetreason 디렉터리를 root:root 0755로 변경한다. 새 diagd가 helper를 통해 marker를 소비하는지 확인하기 전에는 reboot 시험을 진행하지 않는다.


## 2026-12-15 resetreason marker 보존 및 listener 준비 순서

- 운영 reboot 검증에서 첫 diagd가 marker `1`을 메모리에 적재하고 unlink한 직후, 네트워크 주소가 아직 준비되지 않아 `bind()`가 실패하는 경합을 재현했다.
- launchd가 diagd를 재시작하면서 marker는 이미 소비된 상태이므로 다음 프로세스가 `0`을 적재했다. 이는 일회성 marker를 네트워크 listener 준비 전에 소비한 시작 순서 문제다.
- 해결 기준: diagd는 설정 검증과 socket `bind()`/`listen()`을 먼저 완료하고, listener 준비가 성공한 뒤 root helper의 고정 `consume_reset_reason` action을 호출한다. helper 결과를 메모리에 저장한 뒤에만 accept loop에 진입한다.
- socket 준비 실패 시 helper를 호출하지 않으므로 marker는 디스크에 남고, launchd 재시작 후 네트워크 주소가 준비되면 다음 diagd가 marker를 소비할 수 있다.
- 회귀 테스트는 존재하는 `1\\n` marker를 둔 상태에서 사용할 수 없는 bind 주소로 daemon을 시작해 조기 종료 및 marker 보존을 확인한 뒤, loopback listener로 재시작해 메모리 `1` 적재와 marker 소비를 확인한다.
- 이 변경은 marker 권한 모델, helper action, 인증 프로토콜, launchd의 단순 생명주기 감독 역할을 변경하지 않는다.


## 2026-12-15 운영 reboot 및 resetreason end-to-end 검증 결과

- 운영 reboot는 공식 Windows 인증 클라이언트의 DCU1 challenge/HMAC 경로를 통해 수행한다. 인증된 reboot 요청 후 실제 boot ID/부팅 시각 변경으로 reboot 실행을 판정한다.
- 재부팅 직후 네트워크 주소가 준비되지 않아 diagd의 bind가 실패할 수 있다. launchd가 diagd를 재시작하며, listener `bind()/listen()` 성공 전에는 resetreason marker를 소비하지 않는다. listener가 준비된 뒤 helper가 marker를 소비하고 diagd 메모리에 적재한다.
- 2026-12-15 실제 운영 시험에서 재부팅 후 `dcu.service` active/enabled, launchd → diagd 프로세스 트리, TCP listener 복구를 확인했다. journal에는 authenticated listener 이후 `resetreason loaded: 1`이 기록됐다.
- 공식 Windows GET_RESET_REASON 인증 조회가 `RESET_REASON 1`을 반환해 재부팅 원인의 end-to-end 전달을 확인했다. 현재 확인된 운영 클라이언트 조회는 1회이며, 동일 프로세스 메모리 값의 반복 조회 일관성은 추가 검증 항목으로 남긴다.
- systemd capability drop-in은 helper의 replay nonce atomic update에 필요한 `CAP_CHOWN`을 포함해야 한다. host-specific drop-in이 CapabilityBoundingSet을 재설정하는 경우 effective 설정을 확인해 누락이 없도록 한다.
- 실제 reboot 테스트는 사용자 명시 승인 후에만 수행하며, 비밀값·실제 주소·계정·호스트 식별자는 로그와 공개 토픽에 기록하지 않는다.

## C 중괄호 서식

- DCU 저장소의 모든 C 소스 파일은 K&R 중괄호 스타일을 사용한다.
- 함수 정의뿐 아니라 `if/else`, 반복문, `switch`, 구조체·열거형 및 초기화 블록을 포함한 모든 블록의 여는 중괄호 `{`를 해당 선언·시그니처·제어문과 같은 줄에 둔다.
- 닫는 중괄호 `}`는 블록 시작 구문과 같은 들여쓰기 수준의 별도 줄에 둔다. `else`와 `do-while`는 표준 K&R 배치에 맞춘다.
- 편집기 Sticky Scroll 설정과 소스 코드 중괄호 서식은 별개의 항목이다.

## launchd 자식 실행 오류 파이프 설계 (2026-12-16)

### 목적

launchd가 `fork()`로 만든 자식 프로세스의 초기화 및 `execve()` 결과를 부모가 동기적으로 판별하기 위한 전용 IPC다. 이 파이프는 diagd와 launchd 사이의 일반 명령·데이터 통신 채널이 아니며, 애플리케이션 표준 출력/오류 스트림과도 별개인 **프로세스 시작 핸드셰이크**다.

### 동작 방식

1. 부모는 `pipe2(error_pipe, O_CLOEXEC)`로 읽기 끝(`error_pipe[0]`)과 쓰기 끝(`error_pipe[1]`)을 원자적으로 생성한다. `O_CLOEXEC`는 두 FD에 exec 시 자동 닫힘 속성을 설정한다.
2. `fork()` 이후 자식은 읽기 끝을 닫고, `child_exec()`에서 시그널 상태 초기화, 표준 입출력 연결, 작업 디렉터리 이동, 선택적 GID/UID 전환, 불필요 FD 정리를 수행한다. 이 단계 또는 `execve()`가 실패하면 `child_fail()` 경로로 실패 단계와 errno를 구조체로 파이프에 기록하고 종료한다.
3. 부모는 쓰기 끝을 닫고 읽기 끝에서 `read_exec_result()`를 호출한다. 구조체가 도착하면 단계별 실행 실패로 처리하고 로그를 남긴다. 구조체 일부만 도착한 EOF는 잘못된 응답으로 처리한다.
4. 자식의 `execve()`가 성공하면 커널이 실행 이미지 교체 과정에서 `O_CLOEXEC`가 설정된 쓰기 FD를 자동으로 닫는다. 부모는 오류 데이터 없이 EOF를 읽으므로 정상적인 실행 흐름에서는 exec 성공으로 판정한다.
5. 부모는 별도로 `pidfd_open()`을 확보하고, 실행 성공이 확인되면 PID/pidfd를 관리 상태에 저장한 뒤 pidfd를 epoll에 등록한다. pidfd는 이후 자식 종료 감지와 안전한 프로세스 참조에 사용된다.

### 이 설계를 사용하는 이유

- **실패 원인 전달:** exec 이전의 여러 준비 단계와 `execve()` 실패를 단계 이름 및 errno로 구분해 진단할 수 있다.
- **명시적 성공 메시지 불필요:** exec 성공 시 FD가 자동으로 닫히는 커널 동작을 이용해 부모가 EOF로 성공을 판별한다.
- **출력 스트림과 분리:** 자식의 stdout/stderr 내용이나 로그 포맷에 의존하지 않고 시작 성공 여부를 확인한다.
- **FD 누수 방지:** `O_CLOEXEC`로 새 실행 이미지에 핸드셰이크 FD가 불필요하게 상속되는 것을 막는다.
- **부모·자식 간 단순한 계약:** 자식은 실패 시 구조체를 기록하고, 성공 시 exec로 전환한다. 부모는 데이터가 있으면 실패, 데이터 없는 EOF면 정상 exec 전환으로 처리한다.

### 해석상 주의점

- 이 파이프는 시작 단계의 오류 보고용이며, 실행된 diagd의 런타임 상태·명령·결과를 전달하는 범용 IPC가 아니다. 런타임 프로세스 생존 감시는 pidfd/epoll 및 launchd의 감시 루프가 담당한다.
- EOF는 정상적으로 구현된 자식 경로에서 exec 성공을 나타내는 신호다. 다만 자식이 오류 구조체를 쓰기 전에 예기치 않게 종료되는 비정상 상황도 FD 종료를 일으킬 수 있으므로, 파이프만으로 프로세스의 지속 생존까지 보장한다고 해석하면 안 된다. 이후 pidfd 종료 이벤트와 wait 계열 회수가 별도로 필요하다.
- 파이프 생성·fork·읽기·pidfd 확보·epoll 등록 실패는 각각 별도의 실패 경로로 처리한다. 파이프가 exec 성공을 확인해도 pidfd 확보/등록까지 성공해야 launchd의 정상 추적 상태가 된다.

현재 기준 구현은 `launchd/src/main.c`의 `start_app_once()`, `child_exec()`, `read_exec_result()` 및 `child_fail()`이다. 이 설계는 launchd의 정적 등록 앱 관리 및 책임 범위를 확장하지 않는다.


## read_exec_result()에서 EOF를 해석하는 방법 (2026-12-16 보강)

- 부모가 `read_exec_result()`에서 EOF(읽기 반환값 0)를 받더라도 부모의 읽기 FD가 닫힌 것은 아니다. 부모는 `error_pipe[0]`을 열어 둔 채 읽고 있으며, 자식 측 쓰기 끝이 모두 닫히고 남은 데이터가 없어서 EOF를 관찰한다.
- `fork()` 이후 부모는 쓰기 끝을 닫고 읽기 끝을 유지한다. 자식은 읽기 끝을 닫고 쓰기 끝을 유지한다. 이 FD 정리로 부모가 자기 자신의 쓰기 끝 때문에 EOF를 영원히 기다리는 상황을 방지한다.
- 정상적인 `execve()` 성공에서는 커널이 `O_CLOEXEC`가 설정된 자식의 쓰기 FD를 exec 전환 시 자동으로 닫는다. 자식이 오류 구조체를 기록하지 않았으므로 부모는 데이터 없는 EOF를 읽고 정상 exec 성공 경로로 판단한다.
- `execve()` 실패에서는 자식이 기존 코드로 복귀해 `child_fail()`을 호출한다. 실패 단계와 errno가 포함된 오류 구조체가 파이프에 기록되고, 부모는 그 구조체를 읽어 실패 원인을 확인한다.
- 오류 구조체의 일부만 받은 뒤 EOF가 발생한 경우는 성공이 아니라 불완전한 응답이다. 완전한 구조체, 데이터 없는 EOF, 부분 구조체 EOF, read 오류를 구분한다.
- EOF는 쓰기 측 FD가 닫혔다는 신호이지, 자식 프로세스의 지속 생존을 증명하지 않는다. 자식이 오류 보고 전에 비정상 종료해도 EOF가 발생할 수 있다. exec 핸드셰이크 이후의 생존 및 종료 감시는 pidfd/epoll과 wait 계열 회수로 수행한다.

이 구분을 통해 launchd의 두 책임을 분명히 한다. 오류 파이프는 **시작 시점의 exec 결과 핸드셰이크**, pidfd는 **실행된 자식의 이후 생명주기 감시**를 담당한다.

## diagd Reset Reason startup ordering (2026-12-16, listener-ready correction)

- diagd validates its configuration, creates the TCP socket, and completes bind/listen before invoking the fixed helper action `consume_reset_reason`.
- A failed socket/bind/listen setup MUST NOT consume the one-shot marker. launchd can restart diagd while the configured network address is not yet assigned; the marker must remain available for the next instance.
- Once an instance has a working listener, it consumes the marker through the root-owned helper, caches the validated 0/1 value in memory, and only then enters the accept loop.
- The helper remains the sole authority for resetreason directory/marker access. The /opt/dcu runtime privilege model remains unchanged: root-owned, `dcu-diagd` group, mode 4750; compile-time HELPER_PATH; no sudoers or `sudo -n`.
- A helper execution/response failure after listener readiness retains safe default 0 and does not prevent diagd from serving requests.
- Regression coverage checks marker preservation after bind failure, subsequent successful listener startup loading value 1 and consuming the marker, and fail-closed helper fallback.
- Operational root-cause evidence (2026-12-16): the first post-reboot diagd loaded 1, then its bind failed with `Cannot assign requested address`; launchd restarted it, and the next instance loaded 0 because the first had already unlinked the marker. This confirmed that consuming before listener readiness loses the one-shot value during network startup races.


## 2026-12-16 운영 Reset Reason 재점검 상태

- GitHub main의 diagd는 listener `bind()/listen()` 성공 후에만 root helper의 `consume_reset_reason`을 호출한다. PR #16 병합본 `a4269f0151816546380998073cbd9fe214645943`와 회귀 테스트가 이 동작을 구현한다.
- 기존 운영 배포 기록의 빌드 커밋은 PR #16 병합 전이다. 따라서 현재 운영 바이너리에 listener-ready 수정이 포함됐다고 간주하지 않는다.
- 최근 Windows 인증 GET_RESET_REASON은 `RESET_REASON 0`을 반환했다. 현재 운영 프로세스의 값이 0이라는 사실만 확인됐으며, 원인을 marker 기록·소비·바이너리 버전 중 하나로 단정하지 않는다.
- 기존 SSH 키와 StrictHostKeyChecking을 사용한 접속은 TCP 이후 SSH banner exchange timeout으로 실패했다. 운영 바이너리 확인과 배포는 아직 미완료다.
- 운영 반영 절차는 SSH 경로 복구 → 운영 바이너리 및 compile-time helper/state 경로 확인 → main 최신 커밋 빌드 → helper/diagd 원자 배포 → 서비스 재시작 → 승인된 실제 reboot → Windows GET_RESET_REASON 1 확인 순서로 한다. 이 검증이 끝나기 전에는 운영 수정 완료로 간주하지 않는다.


## 2026-12-16 운영 listener-ready 수정본 배포 완료

- PR #16의 listener-ready resetreason 소비 수정이 포함된 GitHub main 커밋 `13c40756f3f38a3215a966fc50f63c034f5ca293`을 운영 배포 기준으로 사용했다.
- Ubuntu 격리 작업 트리에서 운영 CMake 설정을 재현해 diagd와 setuid helper를 RelWithDebInfo로 빌드했다. 실제 reboot compile 옵션은 기존 운영과 동일하게 ON으로 유지하고, helper·secret·replay·resetreason compile-time 경로도 기존 /opt/dcu 운영 경로와 일치시켰다.
- diagd protocol self-test 통과, root 실행 CTest 2/2 통과를 확인했다.
- 기존 운영 바이너리를 root 전용 rollback 보관 위치에 보존한 뒤 diagd와 helper를 같은 파일시스템 내 임시 파일에서 원자 교체했다. launchd와 systemd unit은 변경하지 않았다.
- helper 소유권/모드는 `root:dcu-diagd 4750`, diagd는 `root:root 0755`로 확인했다.
- `dcu.service` 재시작 후 active/enabled, launchd → diagd 프로세스, TCP listener를 확인했다. Windows DPAPI 인증 GET_RESET_REASON BAT는 `RESET_REASON 0`, 종료 코드 0을 반환했다.
- 운영 바이너리와 helper의 배포 후 SHA-256을 확인했다. root 전용 rollback 사본은 회귀 검증이 끝날 때까지 보존한다.
- 이번 배포에서는 실제 시스템 reboot를 수행하지 않았다. 따라서 수정본의 운영 설치와 서비스 기동/인증 조회는 확인됐지만, 실제 reboot 후 marker 1이 보존되어 첫 조회에서 `RESET_REASON 1`이 반환되는 end-to-end 검증은 별도 승인 후 남아 있다.
- 공개 기록에는 실제 접속 주소, 계정명, 호스트명, 개인키 경로 및 인증 비밀값을 포함하지 않는다.


## 2026-12-16 실제 diagd 경유 재부팅 Reset Reason end-to-end 검증 성공

- 운영 diagd의 현재 resetreason 캐시를 재부팅 전 Windows DPAPI 인증 BAT로 조회해 `RESET_REASON 0`을 확인했다.
- Windows `diagd-reboot.bat`에서 사용자가 승인한 `REBOOT` 확인 문자열을 입력해 diagd 인증 `reboot` 요청을 전송했다. 요청 후 TCP 연결이 종료되며 응답 줄을 읽지 못했지만, 이는 reboot 요청 처리 중 연결이 닫힌 상황과 일치한다.
- Ubuntu의 새 boot ID 및 boot 시작 시각이 변경된 것을 확인했다. 새 boot 시작 시각은 2026-12-16 16:32:17 KST다.
- 새 부팅의 systemd journal에서 launchd가 diagd를 시작한 뒤 초기 두 인스턴스가 주소 할당 경합으로 `bind/listen: Cannot assign requested address`를 기록하고 종료된 것을 확인했다. 이어 시작된 diagd 인스턴스가 `resetreason loaded: 1`을 기록한 다음 authenticated listener를 정상 시작했다.
- 이 journal 순서는 listener 준비 전에 marker를 소비하지 않도록 한 수정이 실제 운영 재부팅의 네트워크 초기화 경합에서도 동작했음을 보여준다. 첫 bind 실패 후 재시작된 인스턴스가 1을 읽었다.
- Windows DPAPI 인증 GET_RESET_REASON BAT가 `Ubuntu RESET_REASON 1`, 종료 코드 0을 반환했다. 이는 실제 diagd 인증 reboot 요청 → Ubuntu 재부팅 → marker 적재 → listener 서비스 → Windows 인증 조회의 end-to-end 성공 결과다.
- 재부팅 후 `dcu.service` active/enabled, launchd PID 및 diagd child PID, TCP 47000 listener를 확인했다. helper는 `root:dcu-diagd 4750`을 유지했다.
- RESET_REASON 조회는 1회 수행했다. 조회 후에도 메모리 캐시의 반복 조회 일관성까지 검증한 것은 아니므로 해당 항목은 별도 추가 검증으로 남긴다.
- 실제 주소, 계정명, 호스트명, 개인키 경로 및 인증 비밀값은 기록하지 않는다.


## 2026-12-17 diagd 인증 reboot 재검증

- 일반 systemd reboot 이후 Reset Reason 0 상태에서 Windows 운영 `diagd-reboot-authenticated.bat`를 실행해 diagd HMAC 인증 reboot action을 1회 요청했다.
- 요청 후 TCP 연결 종료는 예상된 reboot 경합으로 처리했고, BAT가 90초 대기 후 새 TCP 연결·새 HMAC 세션으로 조회했다. 요청 자동 재전송은 없었다.
- Windows BAT 결과 `Ubuntu RESET_REASON 1` 및 `Reboot verified successfully.`를 확인했다.
- 독립 SSH 사후 점검에서도 새 boot time, `dcu.service=active`, TCP 47000 LISTEN, journal `resetreason loaded: 1`, one-shot marker absent를 확인했다.
- 따라서 일반 systemd reboot의 0과 diagd 인증 reboot의 1을 연속 운영 시험으로 구분 재현했다. 운영 바이너리와 설정은 변경하지 않았다.

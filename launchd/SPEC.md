# launchd SPEC

> 기준: `launchd/src/`, `launchd/CMakeLists.txt`, `launchd/tests/`, 관련 systemd unit
> 갱신일: 2026-12-17
> 현재 정적 registry: diagd 1개

## 1. 목적과 책임

launchd는 Linux에서 코드에 정적으로 등록된 애플리케이션을 시작하고 생명주기를 관리하는 포그라운드 supervisor다. systemd가 launchd 자체를 감독하고 launchd가 등록된 자식 앱을 감독한다. launchd는 systemd 대체물, 범용 프로세스 관리자, 동적 서비스 등록기 또는 시스템 전체 프로세스 정리 도구가 아니다.

현재 `app_registry`에는 `diagd_config` 하나만 등록되어 있다. 미등록 프로세스는 시작·감시·종료 대상이 아니다.

## 2. 소스 및 빌드 구성

| 경로 | 책임 |
|---|---|
| `src/main.c` | 정적 registry, sibling 경로, signalfd/epoll 이벤트 루프 |
| `src/child.c` | 자식 signal/stdio/권한/FD 초기화, exec 오류 pipe |
| `src/proc_scan.c` | pidfd 기반 /proc 탐색, 실행 파일 identity, 중복 PID 관리 |
| `src/supervisor.c` | 앱 시작·회수·중복 복구·backoff·shutdown |
| `src/launchd_internal.h` | 모듈 간 자료구조와 내부 함수 계약 |
| `tests/fake_diagd.c` | 종료 신호를 처리하는 격리 자식 프로세스 |
| `tests/test_supervisor.sh` | 최초 시작, 중복 전체 종료·단일 복구, 정상 shutdown 통합 테스트 |
| `CMakeLists.txt` | Linux 전용 C11 실행 파일 및 CTest 구성 |
| `SPEC.md` | 현재 구현 명세 |

CMake는 최소 3.16, C11, GNU 확장을 사용하며 `-Wall -Wextra -Wpedantic`을 적용한다. 외부 라이브러리 링크 설정은 없다. `LAUNCHD_OUTPUT_DIRECTORY` cache 경로로 runtime 바이너리 출력 위치를 지정할 수 있으며, 운영 빌드는 `/opt/dcu/bin`으로 지정해 diagd sibling 경로 계약을 만족시킨다. CTest의 `launchd_supervisor_lifecycle`은 별도 임시 디렉터리에 launchd와 fake diagd를 복사해 프로세스 시작, 중복 인스턴스 전체 종료 후 단일 복구, SIGTERM shutdown을 검증한다. 빌드 예:

```sh
cmake -S launchd -B build/launchd -DLAUNCHD_OUTPUT_DIRECTORY=build/launchd
cmake --build build/launchd --parallel
```

코드는 Linux pidfd syscall과 관련 헤더 정의(`SYS_pidfd_open`, `SYS_pidfd_send_signal`)를 요구한다. 실행 커널과 빌드 헤더의 지원 여부를 확인해야 한다.

## 3. 이벤트 루프

launchd는 최대 32개 event를 받는 epoll loop를 사용한다.

| FD | 기능 |
|---|---|
| epoll | 모든 이벤트 multiplexing |
| signalfd | SIGTERM/SIGINT 수신 |
| monitor timerfd | 100ms 반복 감시 |
| pidfd | launchd가 추적하는 자식의 종료 이벤트 |
| shutdown timerfd | 종료 유예 5초 one-shot timer |

이벤트 루프는 `epoll_wait(..., -1)`로 대기한다. timerfd와 signalfd 이벤트를 같은 루프에서 처리하며, 자식 종료는 pidfd 이벤트로 식별한다.

## 4. 애플리케이션 구성과 상태

### 4.1 `struct app_config`

| 필드 | 의미 |
|---|---|
| `name` | 로그 및 논리 앱 이름 |
| `path` | 실행 파일 경로 |
| `argv` | execve 인자 배열 |
| `envp` | 선택적 환경 배열. NULL이면 `environ` |
| `working_directory` | 선택적 작업 디렉터리 |
| `stdin_path`, `stdout_path`, `stderr_path` | 선택적 표준 입출력 경로. NULL이면 기존 스트림 상속 |
| `set_gid`, `gid` | 선택적 직접 그룹 ID 전환 |
| `set_uid`, `uid` | 선택적 직접 사용자 ID 전환 |

현재 diagd 설정은 sibling 실행 파일 경로, argv `{"diagd", NULL}`만 지정한다. 나머지는 기본값이다.

### 4.2 `struct managed_app`

설정 포인터, PID, pidfd, running 상태, duplicate recovery pending 상태, 100ms tick 단위 retry_ticks를 보관한다. 현재 registry는 정적 배열이며 런타임 외부 설정 파일 파싱은 없다.

## 5. 실행 파일 경로 및 자식 실행

### 5.1 sibling 경로

`resolve_sibling_executable()`은 `/proc/self/exe`를 readlink하여 launchd 자신의 실제 실행 파일 경로를 얻고, 같은 디렉터리에 `diagd`를 붙인다. 경로 길이, slash 유무, snprintf 절단을 검사한다. 따라서 launchd와 diagd는 같은 디렉터리에 배치되어야 한다.

### 5.2 fork/exec 및 오류 파이프

- 부모는 `pipe2(O_CLOEXEC)`로 오류 전용 pipe를 만든 뒤 fork한다.
- 자식은 읽기 FD를 닫고 `child_exec()`에서 실행 환경을 설정한다.
- 부모는 쓰기 FD를 닫고 pidfd를 연 다음 `read_exec_result()`로 결과를 판정한다.
- 자식 초기화/execve 실패는 `struct child_error { stage, error_number }`로 전달한다.
- 오류 데이터 없이 EOF가 오면 CLOEXEC 쓰기 FD가 exec 전환에서 닫힌 정상 exec 경로로 판정한다.
- 부분 구조체 EOF는 성공이 아니라 잘못된 응답이다.
- EOF는 자식이 장기 생존한다는 뜻이 아니다. 실행 후 생명주기는 pidfd/epoll 및 wait 계열이 별도로 감시한다.
- 실행 확인과 pidfd 등록이 모두 완료되어야 launchd의 자식 추적 상태가 완성된다.

### 5.3 자식 초기화 단계

오류 단계 enum은 다음을 구분한다.

1. signal state
2. standard I/O
3. working directory
4. group ID
5. user ID
6. file descriptor cleanup
7. exec

자식은 상속된 signal disposition/mask를 정리하고, 설정된 stdin/stdout/stderr 경로를 열어 dup2하며, 작업 디렉터리를 변경한다. 선택된 경우 setgid 및 setuid를 수행한다. 이후 불필요 FD를 닫고 execve한다. 실패 시 해당 단계와 errno를 오류 pipe에 기록하고 종료한다.

보조 그룹 초기화나 별도의 일반 사용자 권한 정책을 자동 구성한다고 가정하지 않는다. 현재 구현은 설정된 gid/uid의 직접 전환을 지원한다.

### 5.4 FD 정리

`close_unneeded_fds()`는 close_range syscall 경로를 우선 사용하고, 지원되지 않거나 실패하는 경우 RLIMIT_NOFILE 범위 등을 이용하는 fallback 경로를 갖는다. exec 오류 전달 FD 등 명시적으로 보존할 FD만 남긴다. 세부 fallback의 성공 여부는 실행 환경에서 검증한다.

## 6. 자식 PID 추적 및 종료 회수

- `open_pidfd()`는 pidfd_open syscall을 이용한다.
- pidfd를 epoll에 등록해 자식 종료를 감지한다.
- `reap_pidfd()`는 waitid의 P_PIDFD 경로를 사용해 종료 상태를 회수하고, 지원/오류 상황에서 적절한 waitpid 경로를 처리한다.
- 자식 생성 뒤 pidfd 확보에 실패하면 자식을 종료하고 회수한다.
- pidfd epoll 등록 실패도 자식 종료 및 회수로 정리한다.
- `handle_child_exit()`는 종료 로그를 기록하고 pidfd 기반 회수를 수행한다.

## 7. 중복 실행 탐지 및 복구

### 7.1 탐지 범위

`find_app_processes()`는 등록된 실행 파일을 stat하여 device/inode identity를 얻고, `/proc`의 숫자 PID 디렉터리에서 `exe` 링크 대상 identity를 비교한다. comm 또는 argv[0] 문자열만으로 동일 앱 여부를 판단하지 않는다.

후보 PID에 pidfd를 열고 생존 상태를 poll하여 PID 재사용 위험을 줄인다. 접근 거부, 사라진 PID, 읽기 실패 등 개별 후보는 정책에 따라 제외한다. 탐색 전체가 불완전하거나 등록 실행 파일 identity를 확인할 수 없는 앱 단위 오류는 해당 감시 주기의 실행/복구를 보류한다.

### 7.2 전체 중복 종료

동일 실행 파일 identity의 인스턴스가 2개 이상이면 `kill_matches()`가 매칭된 모든 인스턴스에 pidfd_send_signal 기반 SIGKILL을 보낸다. 특정 하나를 임의로 남기지 않는다. `recovery_pending` 상태에서 남아 있는 중복을 계속 정리한다.

접근 가능한 검색 결과가 0개가 되고 launchd가 추적하던 자식의 종료 회수까지 완료되면 다음 100ms monitor 주기에 단일 인스턴스를 실행한다.

실행 중인 매칭 프로세스가 하나라면 launchd가 직접 실행한 프로세스인지 외부에서 실행된 프로세스인지 관계없이 새 인스턴스를 추가로 시작하지 않는다. 외부 프로세스를 launchd의 자식으로 편입하거나 단일 인스턴스를 강제 종료하지 않는다.

### 7.3 보장 범위

- 중복 방지는 launchd가 접근할 수 있는 /proc 프로세스 집합 및 현재 실행 파일 device/inode에 한정된 best-effort다.
- 권한상 접근할 수 없는 PID의 동일 바이너리를 탐지·종료한다고 보장하지 않는다.
- 실행 파일 교체로 inode가 바뀌면 이전 inode로 실행 중인 프로세스는 새 바이너리 identity와 일치하지 않을 수 있다.
- 미등록 앱과 시스템 서비스는 검색 후 종료하는 대상이 아니다.
- 프로세스 탐색 권한을 높이거나 관리 범위를 시스템 전체로 넓히지 않는다.

## 8. 감시 및 재시작 backoff

monitor timer는 100ms 주기로 동작한다. 각 앱의 retry_ticks가 0보다 크면 매 monitor tick마다 감소시킨다. 시작 실패 시 10 tick(1000ms)을 설정하고, 추적 자식이 종료된 뒤에도 해당 앱의 재시작을 1000ms 지연한다. 이 지연은 앱별 상태다. retry 횟수 제한은 없다.

기동 성공 후에는 PID/pidfd 추적을 유지한다. 단일 외부 인스턴스가 이미 존재하면 새 프로세스를 만들지 않는다.


### 8.1 Diagd의 네트워크 의존성 준비 지연

현재 정적 registry의 diagd가 시작 중 bind/listen 실패로 종료되는 경우에도 launchd는 이를 일반적인 자식 시작 실패로 처리한다. 예를 들어 부팅 시 Tailscale 주소가 아직 인터페이스에 할당되지 않아 diagd의 bind가 `EADDRNOTAVAIL`로 실패할 수 있다. launchd는 별도의 Tailscale 감지 로직을 갖지 않으며, 앱별 1000ms backoff 후 diagd를 다시 실행한다. 주소가 준비되면 다음 실행에서 listener 초기화가 성공할 수 있다. 이 정책은 무제한 재시도이며 특정 네트워크 준비 시간이나 성공 시점을 보장하지 않는다. diagd가 listener 준비 전 종료되므로 resetreason marker 소비도 listener가 준비된 이후로 지연된다.

## 9. 종료 절차

SIGTERM 또는 SIGINT가 signalfd로 수신되면 `begin_shutdown()`이 한 번만 실행된다.

1. shutting_down을 설정하고 새로운 앱 시작/감시를 중단한다.
2. 추적 중인 자식에 SIGTERM을 보낸다.
3. 자식이 남아 있으면 5000ms one-shot timerfd를 epoll에 등록한다.
4. timer 만료 시 남아 있는 자식에 SIGKILL을 보낸다.
5. 모든 추적 자식이 회수되면 event loop를 빠져나온다.
6. timerfd, pidfd, 메모리 및 epoll/signalfd 리소스를 닫고 종료한다.

shutdown timer 생성/등록에 실패하면 자식에 SIGKILL을 즉시 보내는 fallback을 사용한다.

## 10. 소스 모듈 및 함수 인벤토리

| 파일 | 함수 | 책임 |
|---|---|---|
| `src/main.c` | `resolve_sibling_executable` | /proc/self/exe 기반 sibling 경로 생성 |
| `src/main.c` | `log_errno` | operation/app별 errno 로그 |
| `src/main.c` | `create_monitor_timer`, `initialize_signals`, `handle_signal_events`, `main` | 100ms timer, signalfd 및 epoll 이벤트 루프 |
| `src/child.c` | `report_child_error`, `child_fail`, `stage_name`, `read_exec_result` | 자식 오류 구조체 전달 및 CLOEXEC pipe 판정 |
| `src/child.c` | `reset_child_signal_state`, `redirect_one`, `close_unneeded_fds`, `child_exec` | 자식 실행 전 signal/stdio/cwd/권한/FD 설정 및 execve |
| `src/proc_scan.c` | `open_pidfd`, `pidfd_alive`, `find_app_processes` | PID 안정 추적 및 실행 파일 device/inode 탐색 |
| `src/proc_scan.c` | `close_matches`, `kill_matches` | 후보 pidfd 자원 해제 및 중복 프로세스 SIGKILL |
| `src/supervisor.c` | `add_epoll_fd`, `remove_epoll_fd`, `create_timer` | epoll 및 one-shot timer 관리 |
| `src/supervisor.c` | `start_app_once`, `start_app`, `reap_pidfd`, `monitor_apps` | 자식 시작·회수·감시·재시작 |
| `src/supervisor.c` | `begin_shutdown`, `all_apps_stopped`, `handle_child_exit` | 종료 유예 및 자식 종료 상태 전이 |

모듈 간 공유 구조체와 함수 원형은 `src/launchd_internal.h`에 둔다. 구현 함수의 소유 모듈은 위 표를 기준으로 하며, main.c 단일 파일에 모든 프로세스 관리 책임을 다시 집중시키지 않는다.

## 11. 비목표 및 미구현

- 동적 앱 등록 및 외부 설정 파일 파싱
- 임의 프로세스 또는 시스템 전체 프로세스 관리
- IPC/API 및 GUI
- systemd 기능 대체
- 모든 권한 경계를 넘는 절대적 중복 방지
- 보조 그룹 초기화 및 복잡한 사용자 권한 정책 자동화
- 바이너리 교체 중 구버전 inode 프로세스의 동일 앱 판정 보장

## 12. 검증 기준

변경 시 최소한 Linux CMake configure/build를 수행하고, 영향 범위에 맞춰 다음을 검증한다.

- 실행 파일 경로 및 fork/exec 성공
- 각 child setup stage 오류 전달과 EOF/부분 구조체 구분
- pidfd 확보·등록 실패 시 자식 정리
- 정상 종료 및 비정상 종료 회수
- CTest `launchd_supervisor_lifecycle`에서 최초 시작, duplicate 전체 종료·단일 복구, SIGTERM 종료
- 시작 실패 및 자식 종료 각각의 1000ms backoff
- 단일 인스턴스 유지, 2개 이상 중복 전체 종료, 종료 확인 후 재실행
- 접근 불가 PID 및 무관한 프로세스 보호
- SIGTERM/SIGINT 및 5초 종료 유예
- 여러 registry entry를 추가한 경우 앱별 상태 독립성

기존 main 검증 이력(2026-12-15)은 시작 실패 backoff와 자식 종료 backoff를 격리 테스트로 확인했다. 테스트하지 않은 경로를 통과로 간주하지 않는다.

## 13. 모듈 경계 및 프로세스 시작 아키텍처

launchd의 외부 계약은 정적 앱 registry에 등록된 실행 파일을 시작하고, 추적 가능한 자식의 생명주기를 관리하는 것이다. 현재 registry는 diagd 하나다.

- launchd는 diagd의 TCP 프로토콜, 인증, resetreason 데이터 의미를 해석하지 않는다.
- fork 직후 오류 pipe는 자식의 setup/exec 결과만 전달한다. 런타임 명령 채널이나 diagd와의 일반 IPC로 사용하지 않는다.
- 데이터 없는 EOF는 정상 자식 경로에서 exec 전환을 의미하지만 생존을 보장하지 않는다. 실행 이후 종료 감시는 pidfd/epoll 및 wait 계열이 담당한다.
- 중복 검색은 등록 실행 파일의 device/inode와 접근 가능한 `/proc/*/exe`를 비교한다. 2개 이상이면 전체 종료 후 복구하고, 하나면 외부 실행 여부와 무관하게 추가 실행하지 않는다.
- launchd는 helper를 직접 실행하지 않으며 privileged action이나 reboot 권한을 소유하지 않는다. 해당 권한 경계는 diagd의 고정 helper 실행 경로에 둔다.

이 절의 시작 핸드셰이크 및 복구 정책은 과거 `topic/launchd-diagd.md`의 launchd 설계 기록을 현재 소스 기준으로 통합한 것이다. 세부 구현은 5~9절을 기준으로 한다.

## 14. 운영 계약 및 배포 불변조건

- 운영 진입점은 systemd의 단일 `dcu.service`이며 launchd는 `/opt/dcu/bin/launchd`에서 실행된다. launchd와 `diagd`는 `/opt/dcu/bin`에 함께 배치한다. sibling 경로 탐색은 `/proc/self/exe`를 기준으로 하므로 임의로 디렉터리를 분리하지 않는다.
- 운영 계정은 `dcu-diagd`다. launchd는 정적 registry의 diagd 한 개만 관리하며, registry 밖 프로세스나 시스템 서비스는 관리하지 않는다.
- 동일한 실행 파일 device/inode를 가진 접근 가능한 프로세스가 둘 이상이면 전부 SIGKILL 대상으로 삼는다. 남은 인스턴스가 0개이고 추적 자식 회수가 완료된 뒤 단일 인스턴스를 다시 시작한다. 하나만 존재하면 소유 주체와 무관하게 추가 실행하지 않는다.
- 자식 시작 실패 및 추적 자식 종료 뒤에는 앱별 1000ms backoff를 적용한다. monitor tick은 100ms다. 재시작 횟수 제한은 없다.
- systemd가 launchd에 종료 신호를 보내면 launchd는 추적 자식에 SIGTERM을 전달하고 최대 5초 유예 후 SIGKILL한다. systemd `TimeoutStopSec=10s`와 충돌하지 않도록 이 내부 종료 계약을 유지한다.
- stdout/stderr는 기본 상속되며 운영 unit에서는 journald로 수집한다. 별도 파일 로그 경로를 추가할 경우 권한·회전·보존 정책을 별도 설계한다.
- 실행 바이너리 교체나 배포는 실행 중 프로세스의 inode identity와 중복 감지에 영향을 준다. 운영 교체 시 서비스 상태, 프로세스 경로, rollback 가능성을 확인하고 중복 launchd/systemd unit을 동시에 실행하지 않는다.
- `/proc` 접근 제한 및 inode identity 방식의 한계를 유지한다. 이 기능을 시스템 전체의 완전한 singleton 보장으로 설명하지 않는다.

## 15. 변경 규칙

`launchd/src/`의 소스 모듈, 내부 헤더, CMake, 테스트 또는 실행 정책을 변경하면 이 SPEC을 같은 변경에서 갱신한다. 구현 상태와 목표를 분리하고, best-effort 제한을 절대 보장으로 표현하지 않는다.

## 16. C 소스 코딩 규칙 정합성
- timerfd 이벤트 소비 시 `read()` 반환 길이를 확인하고, `EINTR`/일시적 `EAGAIN` 외의 비정상 결과는 오류 로그로 남긴다.

- launchd 및 테스트용 C 소스는 저장소 공통 규칙에 따라 K&R 중괄호 스타일을 사용한다.
- 함수의 지역 변수는 함수 시작 부분에 모아 선언하며, 실행문 이후나 조건문·반복문 내부에서 새 지역 변수를 선언하지 않는다.
- 각 함수의 `return` 문은 최대 1개이며, 오류·성공 분기는 결과 변수와 단일 종료 지점으로 구성한다.
- 이 규칙 정비는 자식 실행, pidfd 추적, 중복 프로세스 탐지·복구, 재시작 backoff 및 종료 계약을 변경하지 않는 코드 구조 개선이다. 기존 launchd supervisor lifecycle 테스트로 동작을 재검증한다.

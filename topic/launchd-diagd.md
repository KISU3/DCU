# launchd와 diagd 구조 및 현재 구현 기준

## 1. 목적과 역할

- `launchd`: 등록된 애플리케이션의 실행 상태를 감시하고, 중복 실행을 정리한 뒤 단일 인스턴스를 복구하는 Linux 데몬이다.
- `diagd`: Ubuntu 시스템의 진단 및 원격 관리 기능을 담당할 별도 데몬이다.
- 두 프로그램은 독립된 소스 모듈로 유지하고, 현재 단계에서는 launchd가 diagd를 기본 관리 대상으로 실행·감시한다.

## 2. 디렉터리 및 실행 파일 배치

소스 트리는 다음과 같이 분리한다.

    DCU/
    ├── launchd/
    │   ├── src/main.c
    │   └── build/launchd
    └── diagd/
        ├── src/main.c
        ├── CMakeLists.txt
        └── spec.md

실행 파일은 같은 디렉터리에 둔다.

    launchd/build/launchd
    launchd/build/diagd

diagd의 CMake 출력 디렉터리는 `launchd/build`로 지정한다. launchd는 고정된 절대 경로를 사용하지 않고 `/proc/self/exe`로 자신의 실제 실행 파일 경로를 구한 다음, 같은 디렉터리의 `diagd` 경로를 구성한다. 따라서 두 실행 파일은 함께 배포되어야 한다.

## 3. launchd의 diagd 관리

- diagd를 정적 애플리케이션 레지스트리의 기본 항목으로 등록한다.
- launchd 시작 시 등록된 diagd가 실행되지 않았다면 실행한다.
- 기존 100ms 감시 사이클을 유지한다.
- 동일 실행 파일의 중복 인스턴스가 감지되면 해당 인스턴스를 정리하고 복구 절차에서 단일 인스턴스를 다시 시작한다.
- 실행 파일 경로는 launchd 자신의 위치를 기준으로 계산하므로 실행 위치가 바뀌어도 같은 디렉터리 배치 규칙을 유지하면 된다.

## 4. 현재 diagd 구현 범위

diagd는 DCU 임베디드 Linux의 원격 리셋 동작을 Ubuntu에서 모사하기 위한 TCP 명령 데몬이다.

- Linux C11 실행 파일, GUI 없이 포그라운드 실행
- SIGTERM 및 SIGINT 수신 시 정상 종료
- IPv4 TCP 서버로 ASCII `0` 명령 수신
- 허용된 단일 클라이언트 IPv4 주소와 정확히 1바이트 명령을 검증
- 유효한 `0` 명령에 Linux `reboot(RB_AUTOBOOT)`를 호출해 Ubuntu 시스템 전체 재부팅 요청
- `DIAGD_DRY_RUN=1`에서 실제 재부팅 없이 네트워크 요청·파싱·응답 검증 가능
- `--self-test`로 명령 파서 단위 자체 검사
- 자체 daemonize 하지 않으며 launchd가 감독

## 5. 빌드

Ubuntu에서 저장소 루트 기준으로 실행한다.

    cmake -S diagd -B diagd/build
    cmake --build diagd/build --parallel 2
    cmake -S launchd -B launchd/build
    cmake --build launchd/build --parallel 2

빌드 후 `launchd/build/launchd`와 `launchd/build/diagd`가 모두 생성되는지 확인한다.

## 6. 검증 결과 및 한계

2026-12-13 Ubuntu 환경에서 다음을 확인했다.

- diagd CMake 구성 및 빌드 성공
- launchd CMake 구성 및 빌드 성공
- 두 실행 파일이 동일한 디렉터리에 생성됨
- launchd가 diagd를 시작함
- diagd 프로세스 3개가 존재하는 조건에서 중복 감지 및 전체 정리 로그 확인
- 정리 후 diagd 단일 인스턴스 재시작 로그 확인
- SIGTERM으로 launchd 종료 시 diagd도 정상 종료
- 종료 후 diagd 및 launchd 잔여 프로세스 0개 확인

중복 감지는 현재 실행 사용자 권한으로 접근 가능한 프로세스 범위에 한정된다. 검증 과정에서 접근 불가 프로세스가 발견되어 건너뛰었다는 경고가 출력됐다. 따라서 모든 UID의 프로세스를 대상으로 한 시스템 전체 중복 감지를 보장하는 것은 아니다.

검증은 별도 작업 clone의 빌드 산출물을 대상으로 했으며, 운영 서비스 등록이나 시스템 부팅 설정은 변경하지 않았다.

## 7. diagd TCP reboot 프로토콜 및 보안 한계

현재 구현은 Ethernet LAN 위 일반 TCP/IP 통신이며 raw Ethernet 프레임은 사용하지 않는다.

- 기본 bind 주소: `0.0.0.0` (`DIAGD_BIND_ADDRESS`로 변경)
- 기본 TCP 포트: `47000` (`DIAGD_PORT`로 변경)
- `DIAGD_ALLOWED_CLIENT`에 허용할 관리 클라이언트 IPv4 주소를 지정하며, 미설정 시 loopback(`127.0.0.1`)만 허용
- 클라이언트는 ASCII `0` 한 바이트 전송 후 `shutdown(SHUT_WR)`로 송신 방향을 닫아야 함
- diagd는 EOF까지 읽은 데이터가 정확히 1바이트 `0`인지 검사하고 3초 수신 타임아웃 적용
- 응답은 `REBOOTING`, `DRY-RUN`, `INVALID`, `REJECTED` 중 하나
- `DIAGD_DRY_RUN=1`은 reboot syscall을 비활성화
- 실제 재부팅은 Linux `reboot(RB_AUTOBOOT)` syscall로 Ubuntu 시스템 전체에 요청

현재 IP allow-list는 단일 IPv4 주소 비교에 불과하며 암호학적 인증·암호화가 아니다. 운영 환경에 적용하기 전에 상호 인증/메시지 인증과 전송 보호를 추가 검토해야 한다. 실제 reboot syscall에는 `CAP_SYS_BOOT` 등 권한이 필요하고 별도 최소 권한 helper 및 launchd 실행 권한 구성은 아직 미정이다.

## 8. 관련 파일

- `launchd/src/main.c`: 기본 관리 대상 및 sibling 실행 파일 경로 계산
- `launchd/SPEC.md`: launchd 설계 명세
- `diagd/src/main.c`: TCP 명령 수신, 접근 제어, 명령 검증 및 전체 시스템 재부팅 요청
- `diagd/CMakeLists.txt`: diagd 빌드 및 출력 위치
- `diagd/spec.md`: diagd 기능 범위와 후속 설계 항목
- `logs/YYYY-MM-DD.md`: 날짜별 작업·빌드·검증 이력


## 9. diagd TCP reboot 구현 및 검증 (2026-12-13)

- `diagd/src/main.c`에 IPv4 TCP 서버와 단일 명령 처리기를 구현했다.
- 기본 포트는 47000, 기본 bind 주소는 `0.0.0.0`이며 환경변수로 변경할 수 있다.
- `DIAGD_ALLOWED_CLIENT`에 등록된 단일 IPv4 클라이언트만 요청을 처리한다. 값이 없으면 loopback만 허용하는 안전 기본값으로 실행하고, 명시된 값이 잘못된 IPv4 형식이면 서버 시작을 거부한다.
- 클라이언트는 ASCII `0` 1바이트를 보낸 뒤 TCP 송신 방향을 half-close해야 한다. 서버는 EOF까지 읽고 정확히 1바이트인지 검증하며 3초 수신 타임아웃을 둔다.
- 유효한 `0` 명령은 `reboot(RB_AUTOBOOT)` syscall로 Ubuntu 시스템 전체 재부팅을 요청한다. 셸 명령 문자열을 실행하지 않는다.
- `DIAGD_DRY_RUN=1`은 재부팅 syscall을 생략하고 DRY-RUN 응답을 돌려준다. `--self-test`는 유효한 1바이트와 빈 입력·추가 바이트·개행 입력을 구분한다.
- Windows Local Commander → OpenSSH → Ubuntu 작업 clone 경로에서 Git fast-forward pull 및 CMake 빌드에 성공했다. `[100%] Built target diagd`와 parser self-test 통과를 확인했다.
- Ubuntu loopback에서 dry-run TCP 통합 검증을 수행했다. `0` 요청은 `DRY-RUN`, `01` 요청은 `INVALID` 응답을 받았고 로그에서 재부팅 syscall이 생략된 것을 확인했다.
- 테스트 데몬은 SIGTERM으로 정상 종료했다. 실제 Ubuntu 재부팅 syscall은 호출하지 않았고 운영 launchd/systemd 서비스도 변경하지 않았다.
- 실제 재부팅 동작은 프로세스에 `CAP_SYS_BOOT` 등 권한이 있어야 한다. 현재 권한 helper/서비스 권한 설정은 미구현이며 IP allow-list는 암호학적 인증이 아니므로 운영 보안 설계가 남아 있다.


## 10. 현재 구현 기준 및 미완료 항목

현재 diagd는 TCP 명령 수신부터 Ubuntu 전체 재부팅 syscall 요청까지 구현된 상태다. 다만 실제 재부팅은 권한 및 시스템 영향 때문에 dry-run 검증까지만 수행했다.

- **구현 완료:** IPv4 TCP listener, 단일 클라이언트 IP allow-list, ASCII `0` 단일 바이트 파싱, 잘못된 입력 거부, 3초 수신 타임아웃, `reboot(RB_AUTOBOOT)` 호출 경로, 종료 signal 처리, parser self-test, dry-run 모드.
- **안전 기본값:** `DIAGD_ALLOWED_CLIENT`가 없으면 loopback만 허용한다. LAN 관리 클라이언트는 환경변수로 명시해야 한다.
- **검증 완료:** Ubuntu CMake 빌드, parser self-test, loopback TCP dry-run 테스트. 유효한 `0` 요청은 `DRY-RUN`, 잘못된 `01` 요청은 `INVALID` 응답을 반환하는 것을 확인했다. 미설정 allow-list에서 loopback 요청이 성공하는 것도 확인했다.
- **검증하지 않은 항목:** 실제 시스템 재부팅 실행, 재부팅 권한이 부여된 launchd 운영 환경에서의 end-to-end 동작, Windows 관리 클라이언트에서의 LAN 연결.
- **권한 과제:** 실제 syscall에는 `CAP_SYS_BOOT` 등 권한이 필요하다. diagd에 과도한 권한을 부여하지 않도록 최소 권한 helper 또는 명시적인 서비스 권한 구성이 필요하다.
- **보안 과제:** IP allow-list는 네트워크 주소 기반의 기본 필터일 뿐 클라이언트 인증이나 암호화가 아니다. 운영 환경에서는 상호 인증/메시지 인증 및 전송 보호를 추가해야 한다.
- **운영 범위:** 현재 검증은 별도 작업 clone에서 수행했다. 운영 서비스, systemd 등록 및 부팅 설정은 변경하지 않았다.

실제 재부팅 syscall이 성공했다고 표현하지 않는다. 현재 확인된 것은 해당 syscall을 호출하도록 구현한 코드의 빌드와 dry-run 경로의 통신·검증 결과다.


## 11. Windows 명령 전송 도구

Windows에서 diagd의 TCP 명령을 전송하기 위해 다음 클라이언트 파일을 저장소의 `tools/`에 둔다.

- `tools/diagd-reboot.bat`: 사용자가 직접 실행하는 BAT 진입점. Ubuntu 호스트 주소와 포트를 입력받고, 명령 전송 전 `REBOOT` 확인을 요구한다.
- `tools/diagd-reboot.ps1`: .NET `TcpClient`로 diagd에 연결해 ASCII `0` 한 바이트를 전송하고 송신 방향을 half-close한다. diagd 응답을 읽어 dry-run 승인과 실제 재부팅 승인, 잘못된 명령 및 거부 응답을 구분한다.

실행 조건 및 주의사항:

- 두 파일을 같은 `tools/` 디렉터리에 함께 보관해야 한다. BAT는 같은 디렉터리의 PS1을 호출한다.
- 기본 포트는 47000이며 BAT 실행 중 변경할 수 있다.
- diagd 측 `DIAGD_ALLOWED_CLIENT`에는 Windows PC가 서버에 접속할 때 사용하는 클라이언트 IPv4 주소가 허용되어야 한다. 서버의 미설정 기본값은 loopback-only이므로 외부 Windows PC 연결은 허용되지 않는다.
- Windows와 Ubuntu 사이에 TCP 포트 연결이 가능해야 하며, 네트워크 방화벽도 해당 연결을 허용해야 한다.
- 실제 모드에서 서버가 재부팅 권한을 갖고 있으면 이 명령은 Ubuntu 전체 재부팅을 요청한다. BAT의 `REBOOT` 확인은 오발송 방지용 사용자 확인이며 네트워크 인증 수단은 아니다.
- Windows에서 실제 실행·LAN 통합 검증은 아직 완료되지 않았다.


## 12. Windows 클라이언트 테스트용 실행 구성

2026-12-13 Windows 클라이언트 테스트 준비 과정에서 Ubuntu 작업 clone에서 launchd를 실행하고 diagd 기동을 확인했다.

- launchd가 diagd를 시작했고, 두 프로세스가 실행 중임을 확인했다.
- diagd는 TCP `0.0.0.0:47000`에서 LISTEN한다.
- Windows 관리 PC의 접속 주소를 `DIAGD_ALLOWED_CLIENT`로 지정해 해당 클라이언트만 허용하도록 실행 환경을 구성했다. 실제 주소는 공개 문서에 기록하지 않는다.
- 테스트 중 실제 시스템 재부팅을 방지하기 위해 launchd 시작 환경에 `DIAGD_DRY_RUN=1`을 지정했다. 따라서 유효한 ASCII `0` 요청은 reboot syscall 대신 `DRY-RUN` 응답을 반환한다.
- launchd 로그에서 diagd 시작, listener 활성화 및 dry-run 활성화를 확인했다.
- 이 상태는 Windows BAT/PowerShell 클라이언트의 TCP 통신 검증용이다. 실제 재부팅 경로 검증은 별도 승인과 안전한 테스트 계획이 필요하다.


### Windows 도구의 저장 위치

Windows 실행 도구의 정식 위치는 `diagd/tools/`이다.

- `diagd/tools/diagd-reboot.bat`
- `diagd/tools/diagd-reboot.ps1`

두 파일을 같은 폴더에 다운로드한 뒤 BAT를 실행한다. BAT는 동봉된 PowerShell 스크립트를 호출한다. 저장소 루트 `tools/`에도 이전 위치의 사본이 남아 있을 수 있다.


## Windows 단일 BAT 클라이언트

Windows 사용 환경에서 별도 PowerShell 파일 경로를 찾지 못하는 실행 오류를 없애기 위해 정식 클라이언트를 단일 BAT 파일로 변경했다.

- 정식 실행 파일은 diagd/tools/diagd-reboot.bat 하나다. 별도 PowerShell 스크립트 파일은 필요하지 않다.
- BAT가 Windows PowerShell 5.1의 -Command 인라인 코드로 .NET TcpClient를 직접 호출한다. PowerShell 코드는 BAT 내부에 포함되며 파일 경로로 실행하지 않는다.
- 호스트와 포트 입력은 환경변수로 전달해 명령행 인수의 따옴표 및 한글 사용자 프로필 경로 의존성을 줄였다.
- 프로토콜은 기존과 동일하게 ASCII 0 1바이트 전송 후 송신 방향 half-close, 서버 응답 수신 순서다.
- DRY-RUN, REBOOTING, INVALID, REJECTED 응답을 구분한다. 포트 범위와 응답 크기도 검사한다.
- diagd/tools/diagd-reboot.ps1는 더 이상 필요하지 않아 제거했다.
- BAT 자체는 실행 시 서버에 실제 재부팅 요청을 보낼 수 있다. 현재 준비된 Ubuntu 테스트 인스턴스는 DIAGD_DRY_RUN=1로 실행 중이므로 정상 요청은 DRY-RUN이어야 한다.
- GitHub 반영은 완료했으나, Windows PowerShell 5.1에서 새 BAT의 실행 및 LAN 통합 검증은 사용자 테스트가 필요하다.


## Windows 단일 BAT 클라이언트의 현재 기준

정식 Windows 실행 파일은 `diagd/tools/diagd-reboot.bat` 하나다. 별도 `.ps1` 보조 파일을 배포하거나 같은 폴더에 둘 필요가 없다.

- BAT는 Windows PowerShell 5.1의 인라인 `-Command` 코드에서 .NET `TcpClient`를 사용한다.
- 호스트 주소와 포트는 실행 중 입력받고 환경변수로 PowerShell에 전달한다.
- TCP 연결 후 ASCII `0` 한 바이트를 전송하고 `Shutdown(Send)`로 송신 방향을 half-close한 뒤 서버 응답을 읽는다.
- 포트는 1–65535 범위인지 확인하며 응답 크기는 1024바이트로 제한한다.
- `DRY-RUN`, `REBOOTING`, `INVALID`, `REJECTED`를 구분해 표시한다.
- 실행 전 사용자에게 재부팅 위험을 알리고 `REBOOT` 확인을 요구한다. 이 확인 절차는 네트워크 인증 수단이 아니다.
- 과거 실행 오류는 BAT가 별도 PS1 경로를 `-File`로 호출하는 구조에서 발생했다. 이를 인라인 코드로 바꾸고 `diagd/tools/diagd-reboot.ps1`를 삭제했다.
- 현재 GitHub 반영은 완료됐지만 새 BAT의 Windows PowerShell 5.1 실제 실행 및 Windows→Ubuntu LAN 통합 테스트는 사용자 재시험이 남아 있다. 이를 완료된 검증으로 간주하지 않는다.
- Ubuntu 테스트 daemon이 `DIAGD_DRY_RUN=1`인 동안 정상 요청의 기대 응답은 `DRY-RUN`이며 실제 reboot syscall은 실행되지 않는다. 실제 재부팅 모드 전환이나 권한 부여는 별도 명시적 승인 없이는 수행하지 않는다.


## 13. 원격 재부팅 운영 구조 정리 및 보안 강화 계획 (2026-12-13)

### 목표와 현재 상태

Windows에서 BAT 한 번으로 요청하고 Ubuntu 측은 launchd가 diagd를 감독하는 기존 흐름을 유지한다. 다만 현재 구현은 IP allow-list만 사용하고 인증이 없으므로 실제 재부팅 운영 모드로 전환하지 않는다.

현재 확인된 구현·운영 사실:
- Windows 클라이언트는 단일 BAT이며 TCP 포트 기본값은 47000이다.
- 기존 프로토콜은 ASCII '0' 1바이트와 TCP 송신 half-close다.
- launchd가 diagd를 시작·감시한다.
- 이전에 확인된 실행 환경은 DIAGD_DRY_RUN=1이었다. 이번 정리 과정에서는 운영 프로세스의 설정을 변경하지 않았다.
- 실제 재부팅 syscall과 권한 부여는 검증하지 않았다.

### 목표 아키텍처

1. Windows BAT는 인증된 reboot 요청만 전송한다.
2. diagd는 일반 사용자 권한으로 네트워크 연결, 인증, 입력 검증 및 감사 로그를 처리한다.
3. 인증은 HMAC-SHA-256 기반 challenge-response로 설계한다. 서버 nonce는 OS CSPRNG로 생성하고 짧은 만료시간을 두며, 클라이언트 식별자·nonce·명령·프로토콜 버전을 MAC에 결합한다.
4. nonce는 일회성으로 처리하고 재사용·만료 요청을 거부한다. MAC 비교는 constant-time으로 수행하며 인증 실패 횟수와 연결 수를 제한한다.
5. 공유 비밀은 저장소나 BAT에 넣지 않는다. Ubuntu의 root 소유 전용 파일과 Windows의 보호된 사용자 자격 증명 저장소를 사용하고, 교체·폐기 절차를 둔다. 로그에는 비밀, MAC 원문 및 재사용 가능한 인증 자료를 기록하지 않는다.
6. IP allow-list는 보조 방어층으로만 유지한다. 폐쇄망 여부나 IP 일치만으로 인증 성공을 판단하지 않는다.
7. 재부팅 권한은 diagd 자체에 CAP_SYS_BOOT 또는 root 권한을 부여하지 않고 별도의 고정된 단일 목적 helper/service 경계로 분리한다. helper는 인수로 명령·경로·셸 코드를 받지 않고 reboot 한 가지 동작만 수행하도록 제한한다. 네트워크 처리 프로세스에는 해당 helper의 고정된 동작만 호출할 수 있는 최소 권한을 부여한다.
8. 실제 운영 모드는 인증 검증과 권한 경계 검증이 완료된 뒤 명시적으로 활성화한다. 기본값은 fail-closed DRY-RUN이며, 설정 누락·인증 키 누락·helper 부재 시 실제 작업을 실행하지 않는다.

### 단계별 구현 및 검증

- 1단계: 현재 운영 상태를 읽기 전용으로 확인하고 별도 작업 clone에서 개발한다.
- 2단계: 인증 프로토콜, 키 등록·교체, 재전송 방지, 오류 응답 및 감사 로그를 구현한다.
- 3단계: Windows BAT를 새 challenge-response 프로토콜에 맞춰 변경한다. BAT 실행 시 대상과 재부팅 위험을 표시하고 명시적 사용자 확인을 유지한다.
- 4단계: 제한된 helper/service와 권한 규칙을 구현하되 설치와 활성화는 분리한다. 설치 스크립트는 사전 점검, 백업, 설치, 소유권·모드 검증, 제거/복구 절차를 제공한다.
- 5단계: 기본 DRY-RUN에서 CMake 빌드, parser/self-test, 인증 성공·실패, nonce 재사용·만료, 허용되지 않은 클라이언트, helper 부재·권한 거부를 검증한다.
- 6단계: 개발용 Ubuntu에서 별도 승인된 실제 재부팅 시험을 수행한다. 시험 전 작업 저장, 접근 복구 수단 및 재접속 가능성을 확인한다.
- 7단계: 결과를 확인한 뒤에만 운영 환경 적용 여부를 결정한다.

### 자동화 원칙

- 사용자는 Windows BAT 실행과 최초 자격 증명 등록 외에 반복적인 SSH 수작업을 하지 않도록 한다.
- Ubuntu 설치·업데이트·상태 점검은 검증 가능한 스크립트로 자동화하되, 실제 재부팅 활성화는 설치와 별도 단계로 둔다.
- 스크립트는 기본적으로 dry-run/검사 모드를 제공하고, 예상 변경 파일·서비스·권한을 출력한다.
- 운영 launchd/diagd를 임의로 종료하거나 재시작하지 않는다. 변경 전 현재 상태와 대상 경로를 확인하고, 실행 결과를 별도로 검증한다.
- 공개 문서와 로그에는 실제 주소, 계정명, 개인 경로, 키 또는 기타 인증 비밀을 기록하지 않는다.

### 현재 진행 판정

이 절은 보안 설계와 구현 계획이다. HMAC 프로토콜, helper, 설치 스크립트, BAT 변경은 아직 구현되지 않았으며 DRY-RUN 해제·CAP_SYS_BOOT 부여·실제 재부팅은 수행하지 않았다.


## diagd fail-closed 기본 동작 보강 (2026-12-13)

- 현재 TCP 단일 바이트 프로토콜은 강한 클라이언트 인증이 없으므로 실제 재부팅 모드가 기본값으로 열리지 않도록 `diagd/src/main.c`를 변경했다.
- `DIAGD_DRY_RUN` 미설정 시 DRY-RUN으로 동작한다. `DIAGD_DRY_RUN=0`은 빌드 시 `DIAGD_ENABLE_REAL_REBOOT`가 정의되지 않았다면 서버 시작 단계에서 거부한다.
- 기본 CMake 빌드는 해당 매크로를 정의하지 않는다. 따라서 현재 저장소의 기본 빌드에서 네트워크 요청으로 실제 reboot syscall이 호출되는 경로는 비활성화된다.
- 변경 커밋: `d37f343e24e7ace15e4c124da9fdc59ac8050be0`.
- 별도 Ubuntu clone에서 CMake 빌드 성공, `diagd --self-test` 통과, `DIAGD_DRY_RUN=0` 시작 거부를 확인했다.
- HMAC 인증, nonce 만료·재사용 방지, 제한된 권한 helper 및 Windows BAT 프로토콜 교체는 아직 미구현이다. 운영 데몬은 재시작하지 않았고 실제 재부팅도 실행하지 않았다.


## 신규 Ubuntu clone 재빌드 및 실행 확인 (2026-12-13)

- 기존 실행 파일을 종료·삭제한 뒤 기존 작업 디렉터리는 보존하고 신규 별도 clone에서 재구성했다.
- diagd와 launchd를 각각 CMake 구성·빌드했으며 두 실행 파일이 `launchd/build/`에 생성되는 것을 확인했다.
- diagd parser self-test가 통과했고 기본 빌드에서 `DIAGD_DRY_RUN=0` 시작이 거부되는 fail-closed 동작을 확인했다.
- launchd 실행 후 로그의 `started diagd`와 프로세스 부모·자식 관계를 확인했다. diagd는 TCP `0.0.0.0:47000`에서 LISTEN한다.
- 이번 실행은 `DIAGD_DRY_RUN=1`, 허용 클라이언트 미설정(loopback-only)으로 유지한다. 실제 재부팅 syscall은 실행하지 않는다.
- /proc 접근이 제한된 프로세스는 건너뛰므로 중복 감지 범위가 현재 실행 사용자에게 보이는 프로세스로 한정된다는 기존 제약이 유지된다.
- 실행 검증은 신규 clone에 한정하며 systemd 유닛 설치나 부팅 자동 시작 설정은 변경하지 않았다.


## 14. 단순 LAN 단일 클라이언트 실험 구성

별도 브랜치 `feat/simple-lan-ip-reboot`에서 복잡한 HMAC 흐름과 분리된 단순 LAN 구성을 검토한다. 기존 HMAC 브랜치와 main은 보존한다.

- Windows는 단일 BAT에서 Ubuntu IPv4 및 TCP 포트를 입력하고 ASCII `0` 1바이트를 전송한 뒤 송신 방향을 half-close한다.
- 기본 포트는 47000이며 Ubuntu의 `DIAGD_ALLOWED_CLIENT`에는 DHCP 예약된 Windows 관리 PC의 IPv4를 로컬 설정으로 넣는다. 공개 문서·스크립트에는 실제 IP를 포함하지 않는다.
- Ubuntu는 `DIAGD_BIND_ADDRESS=0.0.0.0` 및 `DIAGD_ALLOWED_CLIENT=<WINDOWS_CLIENT_IPV4>` 설정으로 LAN 요청을 받되 지정한 단일 IPv4만 처리한다.
- IP allow-list는 강한 인증이 아니다. 신뢰할 수 있는 사설 LAN에서만 사용하고, 공유기 격리·방화벽으로 다른 클라이언트 접근을 제한한다.
- CMake 옵션 `DIAGD_ENABLE_REAL_REBOOT`은 기본 OFF다. 일반 빌드는 DRY-RUN/fail-closed 상태를 유지한다. 실제 syscall 경로는 옵션 ON으로 빌드하고 실행 시 `DIAGD_DRY_RUN=0`을 지정해야 한다.
- 실제 syscall 권한은 `CAP_SYS_BOOT`으로 제한하는 방식을 목표로 한다. daemon을 root로 실행하지 않는다. capability 설치와 운영 launchd 환경 변경은 별도 승인 및 검증 전에는 수행하지 않는다.
- 실제 재부팅 전 dry-run, parser, allow-list, 비허용 클라이언트 및 권한 없는 실행 거부를 검증한다.

현재 실험 브랜치에서 변경한 BAT는 실행 시 Ubuntu 주소를 입력받으며, 실제 주소나 계정명 등 환경 식별 정보는 공개 저장소에 포함하지 않는다.

### 실험 브랜치 빌드 결과

- 신규 별도 Ubuntu clone에서 기본 빌드(`DIAGD_ENABLE_REAL_REBOOT=OFF`) 성공 및 parser self-test 통과를 확인했다.
- `DIAGD_ENABLE_REAL_REBOOT=ON` 명시적 빌드도 성공했고 parser self-test가 통과했다.
- 이 단계는 컴파일과 파서 자체 검사까지만 완료했다. 실제 reboot syscall 경로를 호출하지 않았고 capability도 부여하지 않았다.
- TCP dry-run 통합 테스트는 Local Commander 실행 승인 대기 상태로 미수행이다.

### TCP DRY-RUN 통합 검증

기존 서비스가 기본 포트 47000을 사용 중이어서 이를 건드리지 않고, 실험 브랜치의 별도 테스트 프로세스를 loopback/47002로 실행했다. ASCII `0`은 `DRY-RUN`, `01`은 `INVALID` 응답을 반환했고 로그에서 reboot syscall이 생략된 것을 확인했다. 테스트 프로세스는 종료했으며 운영 서비스와 실제 재부팅 경로는 변경하지 않았다.


## 실제 원격 재부팅 시험 결과 (2026-12-13)

별도 실험 clone과 전용 포트를 사용해 Ubuntu 전체 시스템 재부팅을 실제 수행했다.

- `DIAGD_ENABLE_REAL_REBOOT=ON` 구성으로 빌드하고 parser self-test 통과를 확인했다.
- 기존 47000 서비스와 충돌하지 않도록 격리된 diagd를 별도 포트 47002에서 실행했다. 서버는 LAN 요청을 수신하되 Windows 관리 클라이언트 단일 IPv4 allow-list를 적용했다.
- 격리된 시험 바이너리에만 `CAP_SYS_BOOT` file capability를 임시 부여했다. daemon은 일반 사용자 권한으로 실행했고 `/proc`의 effective capability에서 `CAP_SYS_BOOT` 적용을 확인했다.
- Windows에서 ASCII `0` 한 바이트 전송 후 TCP 송신 half-close를 수행했고 `REBOOTING` 응답을 수신했다.
- SSH가 다시 연결되는 것을 확인했으며 Ubuntu 부팅 시각이 시험 시점으로 갱신되어 실제 전체 시스템 재부팅 성공을 확인했다.
- 시험 종료 후 격리 바이너리의 file capability를 제거했다. 현재 `getcap` 결과는 비어 있다.
- 재부팅 후 launchd와 diagd 프로세스는 자동으로 다시 실행되지 않았다. systemd 부팅 등록은 이번 시험 범위에서 변경하지 않았으므로 자동 기동은 미완료다.
- Windows 테스트는 BAT 자체가 아니라 동일 TCP 1바이트/half-close 프로토콜을 사용하는 PowerShell 클라이언트로 수행했다. BAT의 대화형 실행은 별도 검증 대상이다.
- 실제 재부팅 검증은 완료됐지만, 현재 단순 IP allow-list 프로토콜은 암호학적 인증을 제공하지 않는다. 이 실험 구성을 보안 검토 없이 운영망에 노출하지 않는다.

### 현재 검증 상태 갱신

- **실제 재부팅:** 별도 포트·격리 바이너리에서 성공 확인.
- **최소 권한 시험:** 시험 바이너리에만 임시 `CAP_SYS_BOOT` 부여 후 제거 완료.
- **기존 47000 서비스:** 시험 전 상태를 변경하지 않았으며 재부팅으로 프로세스 종료.
- **부팅 후 자동 기동:** 미구현/미검증.
- **Windows BAT 자체 실행:** 미검증. 동일 프로토콜을 사용하는 PowerShell TCP 클라이언트로 실제 재부팅을 검증.
- **운영 보안:** IP allow-list만으로는 충분하지 않으며 인증·전송 보호·권한 helper 설계가 남아 있다.


## 현재 main 기준 — 실제 원격 재부팅 검증 완료 (2026-12-13)

이 절은 이전 실험 단계의 미검증/예정 문구보다 우선하는 현재 기준이다. 실제 시스템 재부팅은 개발용 Ubuntu에서 별도 격리 프로세스와 전용 포트로 검증했으며, 운영 배포가 완료됐다는 의미는 아니다.

### main 반영 정보

- PR: https://github.com/KISU3/DCU/pull/1
- 병합 커밋: `10d146fea86b3eaac7895a442721e2aaaf272f3a`
- 실험 브랜치: `feat/simple-lan-ip-reboot`
- 병합 파일: CMake 빌드 옵션, Windows 단일 BAT 클라이언트, diagd 명세, 날짜별 로그, 본 토픽.

### 실제 재부팅 시험의 구성과 순서

1. 별도 Ubuntu 작업 clone에서 실험 브랜치를 사용했다. 기존 작업 clone과 기존 서비스 파일을 덮어쓰지 않았다.
2. CMake에서 `DIAGD_ENABLE_REAL_REBOOT=ON`으로 구성하고 빌드했으며 `diagd --self-test`가 통과했다. 기본 빌드는 해당 옵션이 OFF인 fail-closed 설정이다.
3. 기본 포트의 기존 listener가 사용 중임을 확인해 이를 수동 종료하거나 재설정하지 않았다. 실제 시험은 별도 TCP 포트의 격리된 diagd 프로세스로 수행했다.
4. 서버는 LAN 인터페이스에 bind하고 지정된 단일 Windows 관리 클라이언트 IPv4 allow-list를 적용했다. 실행 환경의 실제 주소·계정·호스트 식별자는 공개 문서에 남기지 않는다.
5. 실제 reboot syscall에 필요한 `CAP_SYS_BOOT` file capability는 격리된 시험 실행 파일에만 임시 부여했다. daemon은 root가 아닌 일반 사용자로 실행했고 프로세스의 effective capability를 확인했다.
6. Windows 측 TCP 클라이언트가 ASCII `0` 한 바이트를 전송한 뒤 TCP 송신 방향을 half-close했다. 서버에서 `REBOOTING` 응답을 수신했다.
7. 재부팅 후 SSH 접속이 다시 가능해졌고 Ubuntu 부팅 시각이 시험 시점으로 갱신된 것을 확인했다. 이 두 관찰로 단순 응답 수신을 넘어 실제 시스템 재부팅 완료를 확인했다.
8. 시험 후 격리 실행 파일에서 `CAP_SYS_BOOT`을 제거하고 `getcap` 결과가 비어 있음을 확인했다.

### 검증 결과와 경계

| 항목 | 결과 |
|---|---|
| 기본 CMake 빌드 옵션 | 실제 reboot 경로 OFF |
| 명시적 실제 reboot 빌드 | 성공 |
| parser self-test | 통과 |
| TCP DRY-RUN 유효 명령 | `DRY-RUN` 응답 |
| TCP DRY-RUN 잘못된 `01` | `INVALID` 응답 |
| LAN 실제 재부팅 요청 | `REBOOTING` 응답 |
| SSH 재접속 및 새 부팅 시각 | 확인 |
| 시험용 capability 제거 | 확인 |
| Windows BAT 대화형 실행으로 실제 재부팅 | 미검증 |
| 재부팅 후 launchd/diagd 자동 기동 | 미검증/미구현 |
| HMAC 등 암호학적 인증·전송 암호화 | 미구현 |

### 운영 적용 전 남은 과제

- 현재 프로토콜은 IP allow-list와 ASCII 단일 바이트 명령만 사용한다. IP allow-list는 강한 인증이 아니며 네트워크 암호화도 제공하지 않는다. 운영망 노출 전에 인증 및 전송 보호를 추가해야 한다.
- 기본 CMake 설정은 `DIAGD_ENABLE_REAL_REBOOT=OFF`를 유지한다. 실제 reboot 빌드는 의도적으로 명시적 opt-in을 해야 한다.
- 재부팅 권한은 시험에서 격리 바이너리에만 임시 부여했다. 운영 권한 설계가 완료된 것은 아니며, 시험 후 capability는 제거됐다.
- Ubuntu 부팅 시 systemd가 launchd를 시작하고 launchd가 diagd를 감독하도록 하는 자동 기동 연결이 남아 있다.
- Windows BAT의 실제 PowerShell 5.1 대화형 실행 및 BAT 자체의 LAN 통합 시험을 별도로 수행해야 한다.
- 실제 재부팅 시험은 개발용 시스템에 대한 기능 검증이다. 운영 장비 배포·지속 실행·복구 정책까지 검증한 것으로 확대 해석하지 않는다.

### 변경 및 문서 이력

이 결과는 PR #1 병합으로 main에 반영됐다. 상세 날짜별 실행 순서는 `logs/2026-12-13.md`, 프로토콜과 빌드 옵션은 `diagd/spec.md`를 함께 참고한다.


## 기본 CMake 구성 정책 변경 (2026-12-13)

현재 변경 브랜치에서는 `DIAGD_ENABLE_REAL_REBOOT`의 CMake 기본값을 `ON`으로 둔다. 일반적인 `cmake -S diagd -B build` 구성만으로 reboot syscall 코드가 컴파일된다.

이 값은 컴파일 기능 포함 여부만 결정한다. 런타임은 계속 fail-closed다.

- `DIAGD_DRY_RUN` 미설정 또는 `1`: DRY-RUN 유지, reboot syscall 미호출.
- `DIAGD_DRY_RUN=0`: 실제 syscall 경로 진입을 명시적으로 요청.
- 실제 syscall 성공에는 실행 프로세스에 OS 재부팅 권한이 필요하다.
- 현재 TCP 프로토콜은 IP allow-list뿐이며 HMAC 등 암호학적 인증·전송 암호화가 없다. 따라서 기본 빌드에서 코드가 포함된다고 해서 LAN 노출이나 실제 재부팅 실행을 운영 승인한 것으로 간주하지 않는다.

기본값 변경 후에는 일반 CMake 구성·빌드와 `diagd --self-test`를 검증한다. 실제 재부팅은 이 빌드 검증에 포함하지 않는다.


## 중복 감지 대상 및 접근 불가 프로세스 처리 기준 확정 (2026-12-13)

사용자 결정에 따라 launchd의 중복 감지 범위를 명확히 제한한다.

- 중복 감지·복구 대상은 launchd/src/main.c의 정적 app_registry에 하드코딩된 앱만 해당한다.
- 등록되지 않은 앱이나 시스템의 임의 프로세스는 감시·종료·복구 대상으로 삼지 않는다.
- 등록 앱의 실행 파일 identity(device/inode)와 일치하는 접근 가능한 프로세스만 중복 후보로 취급한다.
- /proc/<pid> 또는 /proc/<pid>/exe 접근이 거부되는 개별 PID는 제외하고 다음 항목을 계속 검사한다. 해당 프로세스에는 신호를 보내지 않는다.
- 접근 불가 PID가 존재한다는 이유만으로 등록 앱의 시작·복구를 전역 차단하지 않는다.
- 이 정책에서는 권한상 보이지 않는 동일 바이너리 인스턴스까지 탐지한다고 보장하지 않는다. 중복 방지는 접근 가능한 프로세스 집합에 한정된다.
- 등록 앱 실행 파일 자체의 식별 실패(stat 실패 등)는 개별 PID 접근 거부와 구분해 해당 앱의 재실행을 보류하고 오류를 남긴다.
- 이 문서 변경은 설계 기준 확정이다. launchd 소스 코드 수정 및 Ubuntu 재빌드·런타임 검증은 아직 수행하지 않았다.

## 기본 CMake ON 빌드 및 실제 재부팅 재검증 (2026-12-13)

이 절이 현재 main의 기본 CMake 설정과 최신 Ubuntu 검증 결과다. 앞선 실험 기록 중 `DIAGD_ENABLE_REAL_REBOOT=OFF`라고 적힌 부분은 PR #2 이전의 과거 상태를 설명한다.

### 기본 빌드 확인

- main 커밋 `7b2bca0`에서 `DIAGD_ENABLE_REAL_REBOOT` 기본값이 `ON`인 것을 확인했다.
- 별도 옵션 override 없이 `cmake -S diagd -B diagd/build-default` 및 `cmake --build diagd/build-default --parallel 2`를 수행했다.
- CMakeCache의 `DIAGD_ENABLE_REAL_REBOOT:BOOL=ON`, 실행 파일 생성 및 `diagd --self-test` 통과를 확인했다.
- 컴파일 시 reboot syscall 코드가 포함되는 것과 런타임에서 실제 재부팅이 허용되는 것은 별개다. `DIAGD_DRY_RUN` 미설정 또는 `1`이면 DRY-RUN이며, 실제 시험은 명시적으로 `DIAGD_DRY_RUN=0`과 OS 재부팅 권한을 함께 사용했다.

### 격리된 실제 재부팅 검증

- 기존 실험 clone에서 삭제할 실행 가능한 diagd 바이너리가 없음을 확인했다. 해당 clone의 파일과 빌드 디렉터리는 삭제하지 않고 보존했다.
- 새 main clone에서 생성한 격리 바이너리를 전용 TCP 47002에서 실행했다. 기존 서비스 설정을 재사용하거나 수정하지 않았다.
- SSH 클라이언트 주소 단일 allow-list, `DIAGD_DRY_RUN=0`, 시험 바이너리에만 임시 `CAP_SYS_BOOT` file capability를 적용했다. daemon은 일반 사용자 권한으로 실행했다.
- Windows PowerShell TCP 클라이언트가 ASCII `0`을 전송하고 송신 half-close를 수행했다. 서버 응답 `REBOOTING`을 확인했다.
- SSH 재접속, 새 커널 boot ID, 부팅 시각 `2026-12-13 16:13:53 KST` 및 journal의 새 boot 항목으로 실제 전체 시스템 재부팅을 확인했다.
- 재부팅 후 시험 바이너리의 임시 capability를 제거하고, 시험 daemon 프로세스와 TCP 47002 listener가 남아 있지 않음을 확인했다.

### 현재 검증 상태와 한계

| 항목 | 결과 |
|---|---|
| 기본 CMake 옵션 | `DIAGD_ENABLE_REAL_REBOOT=ON` 확인 |
| 기본 옵션 그대로 빌드 | 성공 |
| `diagd --self-test` | 통과 |
| Windows TCP 요청 | ASCII `0` + 송신 half-close |
| diagd 응답 | `REBOOTING` |
| SSH 재접속 및 새 부팅 시각 | 확인 |
| 시험 바이너리의 임시 capability | 제거 확인 |
| 기존 실험 clone 바이너리 삭제 | 실행 파일이 없어 삭제하지 않음 |
| Windows BAT 대화형 실행 | 미검증 |
| 부팅 후 launchd/diagd 자동 기동 | 미구현/미검증 |
| HMAC 인증 및 전송 암호화 | 미구현 |

기본 빌드에서 실제 reboot 코드가 컴파일되더라도 런타임 기본값은 fail-closed DRY-RUN을 유지한다. 현재 ASCII 단일 바이트 프로토콜과 IP allow-list는 강한 인증이 아니므로 운영망 노출 전에 암호학적 인증, 전송 보호 및 권한 helper 설계를 완료해야 한다. 이번 시험은 격리된 개발용 바이너리의 기능 검증이며 운영 배포나 부팅 자동 시작 검증이 아니다.

## 17. Ubuntu systemd 부팅 자동 시작

launchd는 애플리케이션 감독기이며 자체적으로 OS 부팅 이벤트에 등록되지 않는다. Ubuntu에서는 systemd가 launchd 데몬을 시작·감독하고, launchd가 같은 디렉터리의 diagd를 자식 프로세스로 관리한다.

### 배포 파일 및 경로

- 저장소 유닛: systemd/dcu-launchd.service
- 설치 디렉터리: /usr/local/libexec/dcu-launchd/
- 실행 파일: launchd 및 diagd (동일 디렉터리)
- systemd 서비스: dcu-launchd.service
- 서비스 계정: dcu-diagd (비특권 전용 계정)

기존 dcu-diagd-test.service 및 /usr/local/libexec/dcu/diagd와 별도 경로를 사용한다. 기존 서비스를 덮어쓰거나 중단하지 않는다.

### 현재 안전 실행 정책

- DIAGD_DRY_RUN=1: 실제 reboot syscall 비활성화
- DIAGD_BIND_ADDRESS=127.0.0.1: loopback에서만 listen
- DIAGD_ALLOWED_CLIENT=127.0.0.1: loopback 클라이언트만 허용
- CapabilityBoundingSet= 및 AmbientCapabilities=: 추가 capability 없음
- NoNewPrivileges=true와 systemd 파일시스템/커널 보호 옵션 적용
- 로그는 systemd journal로 수집

따라서 이 유닛은 Ubuntu 부팅 시 launchd와 diagd를 자동 실행하지만, 현재 구성은 로컬 DRY-RUN 검증용이다. Windows LAN 원격 재부팅을 활성화하거나 실제 reboot 권한을 부여하는 설정이 아니다. 원격 운영 전에는 암호학적 인증과 최소 권한 reboot 경계가 별도로 구현되어야 한다.

### 설치 및 확인

빌드 후 실행 파일을 전용 디렉터리에 설치하고 systemd/dcu-launchd.service를 /etc/systemd/system/에 설치한다. 이후 다음 명령으로 등록·시작한다.

```sh
sudo systemctl daemon-reload
sudo systemctl enable --now dcu-launchd.service
systemctl is-enabled dcu-launchd.service
systemctl is-active dcu-launchd.service
journalctl -u dcu-launchd.service -n 50 --no-pager
```

systemctl enable은 다음 부팅 시 자동 시작을 등록한다. systemctl is-active는 현재 실행 상태를 확인한다. 실제 전체 재부팅을 통한 재기동 검증은 별도 개발 장비 승인 후 수행한다.

---

## diagd HMAC 인증 및 최소 권한 기준



### 3. diagd 현재 인증 프로토콜

기존 ASCII `0` 단일 바이트 방식은 이전 프로토타입이다. 현재 기능 브랜치의 Windows 클라이언트와 diagd 구현 기준은 HMAC-SHA-256 challenge-response다.

1. 클라이언트가 `DCU1 HELLO\n`을 보낸다.
2. 서버 helper가 CSPRNG 기반 256-bit nonce 및 timestamp를 포함한 `DCU1 CHALLENGE <issued_at> <nonce_hex>\n`을 반환한다.
3. Windows 클라이언트는 DPAPI CurrentUser로 보호한 32-byte secret을 복호화한다.
4. canonical payload `DCU1\n<client_id>\n<issued_at>\n<nonce_hex>\nreboot\n`의 HMAC-SHA-256을 계산해 `DCU1 AUTH <client_id> <mac_hex>\n`을 보낸다.
5. helper는 30초 challenge 유효기간, MAC 형식, constant-time MAC 비교 및 root 소유 replay 상태를 검사한다.
6. 기본 helper는 인증 성공 후에도 `DRY-RUN`만 반환한다. 실제 reboot 활성화 define은 기본 CMake 구성에 없다.

IP allow-list는 보조 네트워크 필터일 뿐 인증 수단이 아니다. TLS/서버 인증, rate limiting, 다중 credential 관리 및 키 교체 자동화는 아직 별도 과제다.

### 4. 최소 권한 경계

- diagd는 일반 전용 서비스 계정으로 실행한다.
- diagd는 HMAC secret 파일을 직접 읽지 않는다.
- helper는 고정 경로에서 인수 없이 호출한다. diagd의 sudo 권한은 이 helper 단일 명령으로 제한한다.
- secret은 Ubuntu root 소유 mode 0600 파일에 둔다.
- replay 상태는 root 소유 제한 디렉터리에서 관리한다.
- secret setter는 관리자 전용이며 diagd 계정에 권한을 주지 않는다.
- 기본값은 DRY-RUN/fail-closed다. 인증 및 권한 경계 검증 전 실제 reboot를 활성화하지 않는다.

설치 스크립트는 서비스 계정명과 root 계정 여부를 확인하고, sudoers 임시 파일을 `visudo -cf`로 검사한 뒤 설치한다. 기존 sudoers 파일이 다르면 자동 덮어쓰지 않는다. secret setter는 정확히 32-byte 입력 뒤 EOF를 요구한다.

### 5. Windows 단일 BAT 기준

정식 실행 파일은 `diagd/tools/diagd-reboot.bat`다.

- 별도 PS1 파일 없이 Windows PowerShell 5.1 인라인 코드를 사용한다.
- Ubuntu 호스트와 TCP 포트를 입력받는다.
- `%LOCALAPPDATA%\DCU\diagd.key.dpapi`의 DPAPI CurrentUser 자격 증명을 읽는다.
- challenge-response를 수행하고 서버 응답 `DRY-RUN` / `REBOOTING` / 거부·오류를 구분한다.
- 전송 전에 `REBOOT` 명시 확인을 요구한다.
- 확인 문구는 오발송 방지용이며 인증을 대체하지 않는다.

최초 등록은 `diagd/tools/diagd-register.bat`를 사용하도록 작성되어 있다. 등록 BAT는 CSPRNG secret 생성, SSH/SCP 전송, Ubuntu 관리자 setter 호출 및 DPAPI 저장을 시도한다. 이 최초 등록 흐름은 실제 Windows PowerShell 5.1 환경에서 아직 실행 검증되지 않았으므로 운영 credential 등록에 사용하기 전에 별도 테스트가 필요하다.

### 6. 현재 검증 결과 (2026-12-13)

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

### 7. 아직 미완료인 검증 및 운영 작업

- Windows PowerShell 5.1에서 최신 등록 BAT 및 요청 BAT 실행
- Windows DPAPI 자격 증명 등록·복구 및 실패 시 정리 확인
- Windows BAT와 Ubuntu helper 간 실제 challenge-response end-to-end
- 만료, nonce 재사용, 잘못된 MAC, 잘못된 client ID, 동시 요청 및 IP 거부 테스트
- Ubuntu helper 설치, 실제 전용 서비스 계정과 sudoers 권한 확인, secret provisioning
- TLS/서버 인증, rate limiting, 다중 credential 및 키 교체/폐기 절차
- 실제 reboot 활성화 및 실제 재부팅 시험

위 항목이 끝나기 전에는 운영 설치 또는 실제 reboot 준비 완료로 간주하지 않는다. 운영 launchd/diagd, sudoers, secret 파일, 부팅 설정은 별도 승인 없이 변경하지 않는다.

### 8. 검증·배포 원칙

- Windows BAT 실행과 Ubuntu helper 설치를 분리한다.
- BAT의 취소/입력 검증, 로컬 PowerShell 구문, 안전한 loopback 오류 경로, 실제 Ubuntu DRY-RUN 통합을 각각 구분해 기록한다.
- 실제 Ubuntu 대상에 요청을 보내기 전 서버의 DRY-RUN 상태와 대상 identity를 확인한다.
- 인증 성공 및 `DRY-RUN` 응답만으로 실제 재부팅 기능이 검증되었다고 표현하지 않는다.
- 실제 reboot는 별도 승인 및 개발 장비의 안전 조건 확인 후에만 수행한다.
- 날짜별 진행 과정은 `logs/YYYY-MM-DD.md`, 누적 설계·운영 기준은 이 문서에 반영한다.

### 9. 관련 파일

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


### 10. Windows BAT 실행 점검 결과 (2026-12-13)

- 현재 기능 브랜치의 최신 `diagd/tools/diagd-reboot.bat`를 임시 위치에서 Windows CMD로 실행했다. SHA-256: `0c071e2defbadeb412c0dd1fef6e8bf7265f4728cdab9072ef668da967890824`.
- 기존 Windows 폴더에 있던 BAT 사본은 현재 HMAC 기능 브랜치보다 오래된 프로토콜이므로 실행하지 않았다.
- credential 파일이 없는 조건에서 최신 BAT는 안내 메시지를 출력하고 exit code 2로 fail-closed 종료했다. 이 경로는 네트워크 요청을 보내지 않았다.
- 임시 credential 존재 조건에서 사용자 확인에 `NO`를 입력했을 때 `Cancelled.` 및 exit code 0을 확인했다. 네트워크 요청은 보내지 않았다.
- 임시 테스트 credential과 폴더는 정리했고, 사후 확인에서 테스트 디렉터리 잔여물이 없었다.
- Windows PowerShell inline HMAC network 경로와 DPAPI unprotect는 Local Commander supervisor가 `WIN32_5`로 PowerShell 테스트 실행을 거부해 검증되지 않았다. unknown 작업은 재전송하지 않았다.
- 최초 등록 BAT는 Ubuntu secret provisioning을 수행할 수 있으므로 실행하지 않았다.

**현재 판정:** Windows BAT의 CMD 진입, credential 누락 보호, 사용자 취소 흐름만 검증됨. PowerShell 5.1/DPAPI/HMAC handshake, Ubuntu 통합 및 실제 reboot는 미검증.

### 12. Replay 상태 원자성 및 helper 실행 시간 제한 보강 (2026-12-13)

- 기존 replay DB 갱신은 파일을 먼저 truncate한 뒤 다시 기록하는 방식이어서 기록 도중 프로세스 종료·전원 장애가 발생하면 replay 상태가 손상될 수 있었다.
- replay DB와 별개인 root 전용 안정 잠금 파일을 사용하고, 잠금 하에서 기존 DB를 엄격히 파싱한 뒤 같은 디렉터리의 임시 파일에 기록·fsync하고 원자적 rename으로 교체하도록 변경했다. 디렉터리도 fsync한다.
- replay DB의 잘못된 행, 불완전한 마지막 행, 잘못된 hex, 미래 timestamp, 비정규 파일, 소유자/권한 오류 및 크기 초과는 무시하지 않고 인증 실패로 처리한다. 만료된 정상 행만 정리한다.
- diagd의 helper pipe 응답 대기와 클라이언트 프레임 읽기에 monotonic deadline 기반 제한 시간을 적용했다. helper 종료도 bounded wait 후 필요하면 해당 child만 종료·회수한다. 결과 문자열만으로 성공을 응답하지 않고 helper의 정상 종료 코드까지 확인한다.
- 이 변경은 기능 브랜치의 소스에 반영되었지만, 현재 Windows Local Commander 연결이 다시 offline으로 전환되어 Ubuntu pull/build 및 runtime 검증은 아직 수행하지 못했다. 기존 운영 서비스, helper 설치, sudoers, secret 및 DRY-RUN 설정은 변경하지 않았다.
- 다음 검증은 별도 worktree/build 디렉터리에서 diagd/helper/launchd 빌드, protocol self-test, secret 미설치 fail-closed, 기본 helper에 reboot 심볼이 없는지 확인하는 것이다. 이후 replay DB malformed/duplicate/atomic recovery 및 helper timeout 경로를 별도 검증한다.

### helper child timeout cleanup (2026-12-13) 보강

- helper 응답/종료 timeout 후 기존 blocking `waitpid(..., 0)` cleanup은 SIGKILL 이후에도 무기한 대기할 수 있어 bounded cleanup으로 변경했다.
- cleanup은 해당 helper PID에만 SIGKILL을 보내고 `waitpid(WNOHANG)`을 monotonic deadline 동안 polling한다.
- 기한 내 회수되지 않은 단일 child PID는 pending 상태로 보관한다. pending child가 살아 있는 동안 새 helper 실행 요청은 `UNAVAILABLE`로 거부해 child가 중첩되지 않도록 한다.
- listener loop에서 pending child를 주기적으로 회수한다. ECHILD는 이미 child가 회수되었거나 더 이상 wait 대상이 아님을 의미하므로 해당 PID에 추가 kill을 보내지 않는다.
- 이 코드는 기능 브랜치에 반영되었으나 Ubuntu build/runtime 검증 전이다.

---

## 원격 브랜치 통합 기준 (2026-12-13)

- 여러 기능/문서 브랜치의 변경은 `integration/merge-all-branches-2026-12-13`에서 `origin/main` 기준으로 통합했다. 이 통합 브랜치는 충돌 해결 및 빌드 검증을 위한 별도 작업 브랜치이며, `main` 반영 완료를 의미하지 않는다.
- 현재 diagd 클라이언트/서버 기준은 `DCU1` HMAC-SHA-256 challenge-response 및 root 전용 helper다. 이전 `DCU-REBOOT-V1` challenge 방식과 ASCII 단일 바이트 `0` 방식은 역사적 구현이다.
- 기본 CMake 구성은 diagd의 명시적 reboot compile path를 포함할 수 있지만, reboot helper 자체는 `DCU_ENABLE_REAL_REBOOT`가 별도로 정의되지 않는 한 fail-closed DRY-RUN으로 유지한다. 인증 구현과 실제 reboot 권한 활성화는 별개다.
- 구형 V1 systemd reboot unit/sudoers 템플릿과 V1 protocol probe는 legacy로 표시했다. 현재 helper 설치 스크립트와 혼용하거나 운영 장비에 적용하지 않는다.
- 현재 확인된 검증: diagd/helper 및 launchd 빌드, diagd protocol self-test, helper의 인증 정보 누락 fail-closed, 기본 helper의 reboot 심볼 부재, 셸 스크립트 구문 검사.
- 미완료 검증: 유효 HMAC end-to-end 및 replay 경합/손상 테스트, helper timeout 런타임, Windows DPAPI/PowerShell 5.1, 실제 운영 provisioning 및 실제 reboot.
- 통합 작업 중 운영 서비스, sudoers, secret, capability, 방화벽 또는 기존 빌드 디렉터리를 변경하지 않았다.

## 통합 브랜치 main 반영 상태 (2026-12-13)

- 충돌 해결 통합 브랜치는 GitHub PR #6을 통해 `main`에 일반 merge 방식으로 반영되었다.
- 기준 merge commit은 `6bc71f4a6c18f7fa0a0c5a16781ad9df340b268b`이다.
- Ubuntu의 기존 main 작업 복제본도 `git pull --ff-only origin main`으로 해당 커밋까지 동기화되었다.
- pull 과정에서 기존 미추적 `launchd/build/` 산출물은 보존했다.


## 2026-12-13 main 통합 소스 빌드 및 Ubuntu 운영 배포 점검

### 기준 소스 및 작업 경로

- GitHub main의 기준 커밋은 9d27e9169466af4092f1815a3d981043ed5535eb이다. 이 커밋은 통합 merge commit 6bc71f4 이후 날짜별 문서 기록을 추가한 main HEAD다.
- Ubuntu의 기존 DCU 작업 복제본도 HEAD와 origin/main이 동일한 9d27e916을 가리키는 것을 확인했다.
- 원격 접속은 ChatGPT → DeskMCP → Windows OpenSSH → Ubuntu SSH 경로를 사용했다. 과거 성공 이력의 SSH 대상·계정과 기존 키를 참조했으며 호스트 키 검증을 유지했다. 실제 주소·계정·호스트명·키 파일 경로는 공개 문서에 기록하지 않는다.
- 기존 작업 디렉터리와 추적되지 않는 launchd/build 산출물은 보존했다. main 소스는 임시 추출 디렉터리에서 사용했고 빌드 디렉터리도 별도로 만들었다.

### main 소스 빌드 및 테스트 결과

- launchd CMake Release 구성 및 빌드 성공.
- diagd CMake Release 구성 및 빌드 성공. DIAGD_ENABLE_REAL_REBOOT=ON으로 compile path를 포함해 빌드했으나, 이것은 런타임 재부팅 허용이나 운영 권한 부여를 뜻하지 않는다.
- reboot helper 빌드 성공.
- diagd --self-test 통과.
- helper에 인증 입력 없이 EOF를 전달했을 때 AUTH-FAILED, 종료 코드 2를 확인해 fail-closed 동작을 검증했다.
- 기본 helper 바이너리에서 실제 reboot 심볼이 포함되지 않은 것을 확인했다. 따라서 이번 빌드 산출물은 실제 reboot helper가 활성화된 운영 산출물이 아니다.
- 빌드·테스트는 main 소스에 대한 별도 임시 작업 영역에서 수행했다. 운영 바이너리 설치, 서비스 재시작, 실제 재부팅은 수행하지 않았다.
- launchd 컴파일에서 read() 반환값 관련 경고 2건이 있었으나 빌드 자체는 성공했다. 경고는 후속 코드 품질 점검 대상으로 남긴다.

### Ubuntu 운영 서비스의 관찰 상태

- 읽기 전용 상태 확인에서 dcu-launchd.service는 enabled 및 active였다.
- 운영 서비스의 실행 파일 배치 기준은 /usr/local/libexec/dcu-launchd/ 아래의 launchd와 diagd 동일 디렉터리 구조다.
- systemd 서비스에는 NoNewPrivileges=true 및 DIAGD_DRY_RUN=1이 설정된 것으로 확인된 기존 상태가 있다.
- 운영 바이너리 디렉터리 접근은 일반 계정 권한으로 제한되어 있었다.
- reboot helper, 해당 helper만 허용하는 sudoers 규칙, root 전용 secret/replay 상태 provisioning이 운영 경로에 설치되어 있지 않은 상태를 이전 점검과 이번 점검 맥락에서 확인했다. 관리자 비대화형 인증도 성공하지 않았다.
- NoNewPrivileges=true와 sudo 기반 helper 실행 방식은 함께 검증해야 한다. systemd 권한 경계와 helper 설치를 확인하지 않은 채 실행 파일만 교체하면 새 diagd의 인증·helper 호출이 실패할 수 있다.

### 현재 판정 및 후속 작업

| 항목 | 상태 |
|---|---|
| main 소스 기준 확인 | 완료 |
| Ubuntu 작업 복제본 main 동기화 확인 | 완료 |
| launchd 빌드 | 성공 |
| diagd 빌드 | 성공 |
| helper 빌드 | 성공 |
| diagd self-test | 통과 |
| helper fail-closed 검사 | 통과 |
| 운영 launchd/diagd 백업 및 교체 | 미실행 |
| helper/sudoers/secret provisioning | 미실행 |
| systemd 권한 모델 조정 | 미실행 |
| 운영 서비스 재시작 및 프로세스 검증 | 미실행 |
| 실제 재부팅 | 미실행 |

운영 배포는 관리자 인증 및 권한 모델 확인 후 별도 단계로 수행한다. 기존 운영 바이너리 백업과 checksum 기록을 먼저 하고, helper·secret·replay 상태의 소유권/권한, sudoers 검증, systemd NoNewPrivileges 호환성을 확인한 뒤에만 바이너리 교체를 진행한다. 기본 DRY-RUN은 유지하며 실제 재부팅은 별도 명시 요청 없이는 수행하지 않는다.


## Ubuntu 운영 launchd/diagd 바이너리 교체 (2026-12-13)

- 사용자 요청에 따라 GitHub `main` HEAD `e348995d5f57fd99bf4ada3d91349d4f3ce301aa` 소스를 별도 임시 디렉터리에 추출하고 Ubuntu에서 Release 빌드했다.
- launchd 및 diagd 빌드가 성공했고 `diagd --self-test`가 통과했다. launchd 컴파일에는 `read()` 반환값 무시 관련 경고 2건이 남았다.
- 기존 운영 바이너리 두 개를 root 전용 백업 디렉터리에 보존한 뒤 `/usr/local/libexec/dcu-launchd/`의 launchd와 diagd를 새 바이너리로 교체했다.
- 설치 파일 소유권/모드는 `root:dcu-diagd`, `0750`으로 설정했다. 설치 후 SHA-256은 launchd `67b2a9f7876e249a72d155959cdbf2bf1221b8dcfab322fa0058d1088d013559`, diagd `55c9edb6577f31f2eb957deff8d8b6a651c429c1b26bcd26d6a0d43acccdbff6`이며 빌드 산출물과 일치한다.
- `dcu-launchd.service` 재시작 후 `active`를 확인했다. launchd가 새 diagd를 자식 프로세스로 시작했고, 실행 중 프로세스 목록에서 두 프로세스를 확인했다.
- systemd의 기존 `DIAGD_DRY_RUN=1`, `NoNewPrivileges=true`, 빈 capability 설정은 변경하지 않았다. helper 설치, sudoers/secret 변경 및 실제 재부팅은 수행하지 않았다.
- 기존 바이너리 백업은 보존했다. 기존 저장소의 미추적 `launchd/build/` 디렉터리도 건드리지 않았다.
- 검증 범위는 바이너리 교체, 서비스 기동, 프로세스 및 해시 확인이다. HMAC challenge-response end-to-end 및 실제 helper 권한 경계는 아직 검증하지 않았다.


## Reset reason 기록 및 diagd 시작 시 메모리 적재 설계

### 사용자 요구사항

- diagd를 통한 재부팅 요청을 실제 재부팅 처리하기 직전에 `resetreason` 파일을 생성한다.
- 파일 내용은 숫자 `1`이다.
- diagd는 시작할 때 해당 파일의 값을 읽고, 읽은 값을 프로세스 메모리에 보관한다.

### 동작 설계

1. **재부팅 요청 처리:** diagd가 인증된 reboot 요청을 검증한 뒤 권한 분리 helper에 재부팅 처리를 위임한다.
2. **재부팅 직전 기록:** 실제 reboot syscall을 수행할 권한을 가진 helper가 정해진 reset reason 파일에 `1\n`을 기록하고 파일을 동기화한 다음 reboot syscall을 호출한다. 기록 또는 동기화가 실패하면 reboot를 실행하지 않고 오류로 종료한다. 이 순서는 재부팅 도중 파일 기록이 유실되는 위험을 줄인다.
3. **파일 위치 및 권한:** 기본 설계 경로는 영속 저장소인 `/var/lib/dcu-diagd/resetreason`이다. root 소유로 유지하고 diagd 실행 그룹에는 읽기만 허용한다. 파일은 일반 파일인지 확인하고 심볼릭 링크를 따라가지 않는 방식으로 안전하게 연다. 디렉터리와 파일 권한은 설치 설계에서 구체화한다.
4. **diagd 시작:** 초기화 단계에서 파일을 한 번 읽고 정수 값으로 파싱해 프로세스 메모리의 `reset_reason` 상태에 저장한다. 이후 진단 기능은 파일을 반복해서 읽지 않고 메모리 값을 사용한다.
5. **초기화 실패 처리:** 파일이 없으면 기본값 `0`(기록된 DCU reboot reason 없음)으로 시작한다. 허용되지 않은 형식이나 읽기 오류는 경고를 남기고 안전한 기본값 `0`으로 처리하며, 파일을 임의로 덮어쓰지 않는다.

### 아직 확정이 필요한 수명주기 정책

- `resetreason=1`을 어느 시점에 0으로 초기화할지, 또는 소비 후 파일을 제거할지는 아직 사용자 결정이 없다. 따라서 첫 구현에서는 diagd 시작 시 파일을 삭제하거나 0으로 덮어쓰지 않는다.
- 다른 재부팅 원인(사용자/OS/전원 장애)과 DCU 요청 재부팅을 구분하는 추가 값·스키마는 현재 요구 범위에 포함하지 않는다.
- 위 내용은 설계 반영이며 소스 구현·빌드·운영 배포가 완료되었다는 뜻은 아니다.


## resetreason 비초기화 정책 및 구현 (2026-12-13)

- 확정 정책: diagd는 시작 시 resetreason 파일을 읽어 메모리에 적재하지만 파일을 삭제하거나 0으로 덮어쓰지 않는다. 파일이 없으면 메모리 기본값 0을 사용한다. 유효한 1\n 또는 0\n 값은 그대로 메모리에 반영한다.
- 영속 파일 경로는 replay DB의 root 전용 디렉터리와 권한 경계를 분리하기 위해 /var/lib/dcu-resetreason/resetreason으로 확정한다. 디렉터리는 root 소유·비그룹/비월드 쓰기 가능, 파일은 root 소유 mode 0644로 둔다. 값은 비밀이 아닌 단일 상태 코드다.
- diagd는 시작 시 한 번만 파일을 열어 regular-file/root-owner/쓰기 권한 및 정확한 내용 형식을 확인한다. 심볼릭 링크, 비정규 파일, 잘못된 형식, 읽기 오류는 경고와 메모리 기본값 0으로 처리하며 파일 자체는 수정하지 않는다.
- 인증된 reboot 요청이 helper에서 검증되고 실제 reboot 빌드 경로에 진입하면, helper가 임시 파일을 같은 디렉터리에 배타적으로 생성하고 1\n을 기록한다. 파일 fsync, atomic rename, 디렉터리 fsync가 모두 성공한 뒤에만 reboot syscall로 진행한다. 저장 실패 시 재부팅을 취소한다.
- DRY-RUN helper는 reboot syscall 경로에 진입하지 않으므로 resetreason 파일도 쓰지 않는다. 이는 실제 reboot가 수행되지 않는 시험에서 영속 상태를 오염시키지 않기 위함이다.
- installer가 root 전용 resetreason 디렉터리를 준비한다. 이 작업은 파일 자체를 미리 생성하거나 초기화하지 않는다.
- 검증 범위는 빌드, diagd self-test, helper의 인증 실패 fail-closed 및 소스의 resetreason 저장 순서 점검이다. 실제 reboot 및 파일 생성 경로는 실행하지 않는다.


### resetreason 구현·운영 배포 확인 (2026-12-13)

- resetreason은 diagd 시작 시 한 번 읽어 메모리 상태에 적재한 뒤 파일을 삭제하는 일회성 소비 값이다. 파일 부재 시 메모리 기본값은 0이다. 유효한 파일은 root 소유 regular file, 비쓰기 가능 권한, 정확히 2바이트인 0/LF 또는 1/LF 형식을 확인한 뒤 메모리에 적재하고 unlink한다. 잘못된 파일은 기본값 0으로 처리하고 진단을 위해 자동 삭제하지 않는다.
- 구현 상태: 현재 main은 읽기와 메모리 적재까지만 수행하며 unlink는 아직 구현하지 않았다. 이 요구사항은 후속 소스 변경 및 런타임 검증 대상이다.
- helper는 real-reboot compile branch에서만 resetreason writer를 포함한다. DRY-RUN helper에는 writer와 reboot 심볼이 포함되지 않는다.
- resetreason 디렉터리는 root:root mode 0755로 설치한다. resetreason 파일은 실제 reboot branch가 실행될 때 root 소유 mode 0644로 원자 생성한다. 디렉터리 생성은 파일 생성/초기화를 의미하지 않는다.
- 운영 설치는 helper binary, launchd, diagd를 수행했다. 기존 launchd/diagd 바이너리는 별도 root-only backup 디렉터리에 보존했다. helper는 기존 설치본이 없어 backup 대상이 아니었다.
- 운영 서비스 재시작 후 active 상태, launchd 및 diagd 프로세스 실행, diagd self-test 통과를 확인했다. journal에서 시작 시 resetreason 파일 부재 및 메모리 기본값 0 사용을 확인했다.
- 설치된 launchd SHA-256: 67b2a9f7876e249a72d155959cdbf2bf1221b8dcfab322fa0058d1088d013559. diagd: 043c65bc72aa5153935020043202e1f23416df9f7a0dd63c8a8a8705fe528298. helper: 1772f159d02465fa1174e6ff76095604f87be9c3eee953995a000cc177031a93.
- systemd의 DIAGD_DRY_RUN=1을 유지했다. helper의 실제 reboot compile-time gate는 꺼져 있으며 reboot 심볼이 없는 것을 확인했다. secret provisioning, sudoers/systemd 보안 설정 변경, 인증 end-to-end, 실제 resetreason 파일 기록 및 실제 reboot는 수행하지 않았다.
- launchd 빌드에는 기존 read() 반환값 무시 경고 2건이 남아 있으나 빌드는 성공했다. diagd/helper 빌드는 경고 없이 성공했다.


### helper reboot compile-time opt-in

- CMake option DIAGD_HELPER_ENABLE_REAL_REBOOT is separate from the diagd executable option and defaults to OFF.
- Default helper build omits the reboot syscall symbol and returns DRY-RUN after successful authentication. The resetreason writer is compiled only when this explicit helper option is ON.
- Ubuntu verified both configurations: default helper has no reboot symbol; an isolated opt-in helper build contains the reboot symbol and compiles successfully. The opt-in artifact was not installed or executed.


### 운영 helper 권한 경계 확인 (2026-12-13)

- 기존 credential 파일은 존재하지만 helper가 요구하는 root 소유 mode 0600 조건과 일치하지 않는다. 비밀값은 읽거나 출력하지 않았다.
- helper 전용 sudoers 규칙은 존재하지 않으며 systemd unit의 NoNewPrivileges=yes가 유지된다. 따라서 현재 운영 서비스에서 diagd → root helper 승격 및 HMAC 인증 reboot 흐름은 사용 가능한 상태로 간주하지 않는다.
- 이번 요청 범위는 resetreason 코드와 바이너리 교체였으므로 credential 소유권/모드, sudoers, systemd 권한 모델은 변경하지 않았다. 권한 경계 정합화와 인증 end-to-end는 별도 승인·작업으로 남긴다.


## Windows BAT 기반 실제 재부팅 운영 준비 (2026-12-14)

- 사용자 승인에 따라 Windows 단일 BAT를 통한 실제 Ubuntu 재부팅을 위한 운영 구성을 적용했다. 공개 문서에는 실제 IP, 계정명, 호스트명 및 개인 경로를 기록하지 않는다.
- Ubuntu 운영 복제본을 GitHub main의 342a38ccb88ddfd5cac525fec8a7ab435dcfca1d까지 fast-forward했다. 기존 미추적 `launchd/build/` 디렉터리는 보존했다.
- Ubuntu GCC 15.2.0 / OpenSSL Crypto 3.5.5에서 별도 임시 소스·빌드 디렉터리를 사용해 diagd와 helper를 Release 빌드했다. `DIAGD_ENABLE_REAL_REBOOT=ON`, `DIAGD_HELPER_ENABLE_REAL_REBOOT=ON`으로 구성했고 diagd self-test가 통과했다. helper 바이너리에 reboot 심볼이 포함된 것을 확인했다.
- 기존 운영 launchd, diagd, DRY-RUN helper 및 systemd unit을 root 전용 백업 디렉터리에 보존했다. launchd/diagd 바이너리는 이번 작업에서 교체하지 않았다.
- helper 전용 sudoers 규칙을 설치하고 root 소유 helper를 배포했다. replay 및 resetreason 디렉터리를 준비했으며 resetreason 파일은 생성하거나 변경하지 않았다.
- systemd drop-in을 적용했다. 네트워크 데몬은 전용 비root 계정으로 유지하고, 권한 상승은 인수 없는 고정 helper에 한정했다. `NoNewPrivileges=no`는 sudo의 setuid 권한 전환을 위해 helper 경로에서 필요하며, capability bounding set은 `CAP_SYS_BOOT`만 허용한다. `ProtectSystem=strict` 아래 helper의 replay/resetreason 기록 경로만 `ReadWritePaths`로 허용했다.
- listener는 관리용 tailnet 인터페이스 주소에만 바인딩하고 Windows 관리 클라이언트의 단일 주소만 allow-list에 지정했다. 실제 주소는 공개 기록에서 생략한다.
- systemd daemon-reload 및 서비스 재시작 후 active 상태, listener 주소/포트, systemd 권한 설정을 확인했다. Windows에서 TCP 47000 연결 테스트가 성공했다.
- 전용 서비스 계정으로 sudo를 통해 helper를 호출했을 때 helper가 `AUTH-FAILED`로 종료하는 것을 확인했다. 이는 sudoers 실행 경로와 fail-closed 동작을 확인한 것이며, 현재 설치된 credential의 소유권이 아직 맞지 않아 유효 HMAC 인증은 미검증이다.
- Windows DPAPI credential 등록은 보안 검사에 의해 자동 전송 작업이 차단되어 아직 완료되지 않았다. 사용자는 `diagd-register.bat`를 한 번 실행해 새 credential을 등록해야 한다. 이후에는 `diagd-reboot.bat`만으로 요청할 수 있다.
- 실제 재부팅 요청은 아직 보내지 않았다. 인증 성공 후 실제 helper는 reboot 직전에 resetreason 파일을 `1\\n`으로 원자 기록·동기화하고, 기록 성공 시에만 reboot syscall을 호출하도록 구성되어 있다. 현재 resetreason 파일은 없으며 diagd 시작 시 메모리 기본값 0을 유지한다.


## Windows credential registration BAT의 PowerShell 전달 방식

- 등록 BAT는 `powershell.exe -EncodedCommand`를 사용해 인라인 PowerShell을 UTF-16LE Base64로 전달한다. `cmd.exe`와 PowerShell의 중첩 따옴표 해석 충돌을 피하기 위한 기준이다.
- PowerShell 내 SCP/SSH 실행은 native executable 호출에 인수를 개별 전달하고, SSH 원격 명령은 하나의 문자열 인수로 전달한다.
- 등록 흐름은 32바이트 CSPRNG 비밀 생성 → SCP 임시 업로드 → Ubuntu root setter → Windows DPAPI CurrentUser 보호 저장 순서를 유지한다. 비밀값은 콘솔·로그·저장소에 출력하지 않는다.
- BAT 수정 후 Windows PowerShell 5.1 parser 및 실제 등록 흐름을 검증하기 전까지 운영 검증 완료로 표시하지 않는다.


- 2026-12-14 후속 수정: PowerShell 문자열 리터럴을 double-quoted 형태로 통일하고 SSH 원격 명령의 셸 변수 확장을 제거해 quoting 복잡도를 더 낮췄다. Ubuntu setter 성공 뒤 임시 업로드 파일을 삭제하는 `&&` 체인을 사용한다. Windows PowerShell 5.1에서 실기동 검증하기 전까지 검증 완료로 간주하지 않는다.


## 2026-12-14 credential 등록 후 helper challenge 점검

- 사용자 실행 결과에서 Ubuntu secret setter의 성공 메시지와 Windows DPAPI CurrentUser 저장 완료 메시지를 확인했다. Windows DPAPI 파일도 존재하며 파일 크기는 262바이트다. secret 원문은 열거나 출력하지 않았다.
- Windows에서 diagd listener에 `DCU1 HELLO`를 보내는 비재부팅 네트워크 점검을 수행했다. 기대한 `DCU1 CHALLENGE` 대신 최초 응답 `AUTH-FAILED`를 받았다.
- 현재 diagd 구현은 helper가 challenge를 반환하지 못했거나 helper 실행/응답 대기 단계에서 실패하면 클라이언트에 `AUTH-FAILED`를 반환한다. 가능한 원인은 secret 파일 로딩/메타데이터, sudoers/helper 실행 권한, 설치된 helper 경로 또는 helper 프로세스 오류다. 현재 관찰만으로 하나의 원인을 확정하지 않는다.
- 유효 HMAC은 전송하지 않았고 reboot 요청은 인증되지 않았다. 따라서 resetreason 파일 기록이나 reboot syscall은 발생하지 않았다.
- 등록 BAT 성공 메시지는 setter의 credential 교체 완료를 보여주지만, helper가 해당 secret을 읽을 수 있는지 또는 diagd에서 helper 실행이 가능한지까지 보장하지 않는다.
- 후속 점검은 Ubuntu journal에서 sudo/helper 실행 오류를 확인하고, `/etc/dcu/diagd.key`의 root 소유·0600·32-byte 조건, helper의 root 소유·실행 권한, sudoers의 helper-only 규칙, systemd `NoNewPrivileges` 및 서비스 계정의 실제 권한을 읽기 전용으로 대조한다.
- 비대화형 SSH 점검은 공개키/비밀번호 인증 거부로 실패했다. Ubuntu 관리자 비밀번호를 채팅으로 요청하거나 기록하지 않는다. 사용자가 로컬 SSH 터미널에서 직접 인증할 수 있는 절차가 필요하면 읽기 전용 진단 명령을 제공한다.

## 재부팅 가능 여부 판정 — 2026-12-14

- Windows 등록 BAT 결과와 Windows DPAPI 보호 파일 존재를 확인했으나, 이는 Ubuntu helper가 secret을 정상 로드하는지 보장하지 않는다.
- TCP DCU1 HELLO 점검에서 기대한 challenge 대신 AUTH-FAILED를 수신했다. diagd의 코드상 helper가 challenge를 내기 전 secret open/metadata 검사에 실패하거나, sudo -n 실행 또는 helper stdout 대기 단계가 실패해도 같은 클라이언트 응답이 나올 수 있다. 현재는 원인을 확정할 수 없다.
- helper는 /etc/dcu/diagd.key가 root 소유, 일반 파일, 정확히 32바이트, group/other 접근권한 없음이어야 한다. 등록 성공 출력은 setter가 파일을 교체했다는 증거이나 실제 파일 metadata를 독립 확인한 것은 아니다.
- GitHub main의 기본 systemd unit은 loopback-only, NoNewPrivileges=true, DIAGD_DRY_RUN=1, capability 제한을 포함한다. 배포 로그에는 별도 systemd drop-in으로 운영값을 변경했다고 기록되어 있으므로 실제 적용값은 Ubuntu의 systemctl show와 systemctl cat으로 확인해야 한다. 저장소 기본 unit과 실제 effective unit을 혼동하지 않는다.
- 현재 재부팅 준비 상태: 미검증 / 실제 BAT 실행 보류. 유효 HMAC 인증은 실제 reboot syscall까지 이어질 수 있으므로 안전 확인 전 테스트하지 않는다.
- 다음 점검은 읽기 전용이다: secret/helper/sudoers의 소유권·mode·크기, service active 상태 및 effective unit의 NoNewPrivileges, 환경변수, capability, drop-in, 그리고 journal의 sudo/helper 오류를 확인한다. 이 확인 중 서비스 재시작, 설정 변경, secret 읽기, HMAC 요청 또는 재부팅을 하지 않는다.
- helper challenge가 정상 발급되고 운영 권한 경계가 확인된 뒤, 사용자가 실제 재부팅을 명시적으로 승인한 경우에만 reboot BAT를 실행한다.


## Windows DeskMCP에서 Ubuntu로 SSH 키 인증 접속

- Windows 사용자 프로필의 SSH 디렉터리에 기존 Ubuntu 접속용 Ed25519 키 쌍이 존재할 수 있다. 접속 실패 시 새 키를 만들거나 비밀번호 인증으로 우회하기 전에 기존 키 파일과 과거 등록 이력을 먼저 확인한다.
- 키 내용은 출력·로그·저장소에 기록하지 않는다. 공개 문서에서는 개인별 경로와 키 파일명을 `<SSH_PRIVATE_KEY_FILE>` 같은 자리표시자로 표현한다.
- 확인된 접속 방식은 OpenSSH에 개인키를 명시하고 `IdentitiesOnly=yes`, `BatchMode=yes`를 지정하는 것이다. 이 설정으로 실제 Ubuntu SSH 비밀번호 없는 로그인을 확인했다.
- 비대화형 관리자 명령은 먼저 `sudo -n -l`로 현재 권한을 확인한 뒤 수행한다. 이번 점검에서는 `NOPASSWD: ALL`이 관찰됐으나, 이를 프로젝트가 보장하는 기본 정책으로 간주하거나 권한을 추가 확대하지 않는다. 필요한 명령만 최소 권한으로 실행하는 것이 바람직하다.
- 키 기반 SSH 인증 성공과 DCU diagd의 HMAC 인증은 서로 다른 계층이다. SSH 접속 성공만으로 diagd Challenge/HMAC 또는 원격 reboot 경로가 정상이라고 판단하지 않는다.
- 재부팅 관련 명령은 실행 결과를 원격 호스트의 부팅 시각 변화와 서비스 재기동으로 확인해야 한다. 도구 호출이 차단되었거나 명령 실행 결과가 불명확하면 재부팅 성공으로 기록하지 않는다.

## 2026-12-14 원격 상태 재확인

- 키 기반 SSH 읽기 전용 점검에서 Ubuntu 부팅 시각 `2026-12-14 00:58:33 KST` 및 `dcu-launchd.service=active`를 확인했다.
- DeskMCP를 통한 직접 reboot 명령 시도는 안전 검사에서 차단되어 원격 실행되지 않았다. 실제 reboot 성공/실패 결과로 집계하지 않는다.
- Windows BAT에서 tailnet listener 연결 후 응답 읽기 중 연결이 끊겼다. Challenge/HMAC 및 diagd reboot protocol은 여전히 미검증이다.


## Windows BAT → diagd 실제 재부팅 성공 확인 (2026-12-14)

### 현재 확인 상태

- 사용자가 Windows의 diagd 재부팅 BAT로 Ubuntu 재부팅이 정상 동작했다고 확인했다. 따라서 이전의 준비/미검증 기록은 이 후속 사용자 확인으로 갱신한다.
- DeskMCP SSH의 읽기 전용 부팅 시각 확인에서 `uptime -s`와 `who -b`가 모두 `2026-12-14 06:43:00 KST`를 반환했다. 이 값은 시스템이 해당 시각에 부팅된 사실을 뒷받침하지만, 특정 BAT 요청이 그 부팅을 유발했는지에 대한 독립적인 상관관계 증명은 아니다.
- 앞선 BAT 실행에서는 TCP 연결 후 응답 읽기 중 연결이 종료된 실패 사례도 있었다. 이후 사용자 성공 확인은 별도 후속 실행의 결과로 취급하며, 실패 기록을 삭제하지 않는다.

### 운영 절차 및 검증 기준

1. Windows에서 배포된 diagd 재부팅 BAT를 실행하고, 확인 프롬프트에 명시적으로 응답한다.
2. BAT의 프로토콜 응답이 성공을 나타내는지 확인한다. 단순 TCP 연결 성공만으로 인증·재부팅 성공으로 판정하지 않는다.
3. 재부팅 후 SSH로 재접속해 `uptime -s` 또는 `who -b`의 부팅 시각 변화를 확인한다.
4. `systemctl is-active dcu-launchd.service`로 서비스 상태를 확인하고, diagd의 TCP listener가 다시 열렸는지 별도로 확인한다.
5. resetreason 설계의 실제 운영 동작까지 검증하려면 파일의 값과 diagd 재시작 후 메모리 적재 로그를 확인한다. 이번 성공 확인만으로 resetreason 기록·적재까지 검증된 것으로 간주하지 않는다.

### 보안 및 기록 원칙

- DPAPI 보호 파일, HMAC secret, 개인키 및 인증 응답 값은 로그나 저장소에 기록하지 않는다.
- 실제 IP, 계정명, 호스트명 및 사용자별 경로는 공개 문서에서 생략한다.
- Windows BAT의 성공 메시지, 시스템 부팅 시각, systemd 서비스 상태, listener 상태는 서로 다른 검증 증거로 구분해 기록한다.

## Windows BAT → diagd 실제 재부팅 검증 현황 (2026-12-14)

### 확인된 결과

- 사용자는 Windows의 단일 BAT를 통해 diagd에 재부팅을 요청했고 Ubuntu 시스템 재부팅이 정상 동작했다고 확인했다.
- DeskMCP SSH의 읽기 전용 확인에서 `uptime -s`와 `who -b`가 같은 부팅 시각을 반환한 기록이 있다. 이 값은 시스템 부팅 사실을 확인하는 보조 증거로 사용하되, 단독으로 특정 BAT 요청의 인과관계를 증명한다고 해석하지 않는다.
- 앞선 실행에서 연결 종료 또는 listener 미관찰이 있었던 기록은 당시 상태로 보존한다. 이후 사용자가 확인한 성공은 별도 후속 실행 결과로 기록한다.

### 재현 및 운영 확인 기준

1. Windows에서 배포된 diagd 재부팅 BAT를 실행하고 명시적 재부팅 확인 절차를 완료한다.
2. 클라이언트가 수신한 프로토콜 응답을 확인한다. TCP 연결 성공만으로 인증 및 재부팅 성공을 판정하지 않는다.
3. 재부팅 후 SSH 재접속이 가능해지면 `uptime -s` 또는 `who -b`로 부팅 시각을 확인한다.
4. `systemctl is-active dcu-launchd.service`와 diagd listener 상태를 각각 확인한다. 서비스 active와 포트 LISTEN은 서로 다른 검증 항목이다.
5. resetreason 동작은 파일 값과 diagd 시작 시 메모리 적재 로그를 별도로 확인한다. 실제 reboot 성공만으로 resetreason 기록·적재까지 검증됐다고 간주하지 않는다.

### 현재 검증 경계

- 사용자 확인 기준: Windows BAT를 통한 실제 Ubuntu 재부팅 성공.
- 별도 독립 검증이 남은 항목: challenge/HMAC 왕복 세부 로그, helper의 실제 reboot 호출 결과, 재부팅 후 자동 기동 및 listener 복구, resetreason 파일 생성 및 다음 시작 시 메모리 적재.
- 이전의 연결 종료·listener 미관찰은 과거 관측으로 유지하며, 성공 이후 상태를 대표하는 현재 사실로 확대 해석하지 않는다.
- 공개 문서에는 실제 주소, 계정명, 호스트명, 개인 경로 및 인증 비밀을 기록하지 않는다.

## Windows에서 Ubuntu로 SSH 접속하는 방법

### 사전 조건

- Windows에서 OpenSSH Client를 사용할 수 있어야 한다.
- Ubuntu 계정의 공개키가 원격 계정의 `~/.ssh/authorized_keys`에 등록되어 있어야 한다.
- 개인키는 Windows 사용자 프로필의 SSH 디렉터리에 안전하게 보관한다. 개인키 파일을 저장소에 복사하거나 채팅·로그에 내용을 출력하지 않는다.
- 실제 호스트 주소, Linux 계정명 및 개인키 파일명은 각 개발 환경에서 확인해 사용하며 공개 문서에는 기록하지 않는다.

### PowerShell 접속 명령

Windows PowerShell에서 아래 명령의 자리표시자를 실제 환경 값으로 바꿔 실행한다.

```powershell
$sshKey = Join-Path $HOME ".ssh\\<SSH_PRIVATE_KEY_FILE>"
$ubuntu = "<LINUX_USER>@<UBUNTU_HOST>"

ssh -i $sshKey -o IdentitiesOnly=yes -o BatchMode=yes -o ConnectTimeout=8 $ubuntu
```

- `-i`: 사용할 개인키 파일을 명시한다.
- `IdentitiesOnly=yes`: 지정한 키만 인증에 사용해 다른 SSH agent 키가 먼저 선택되는 문제를 줄인다.
- `BatchMode=yes`: 암호 입력 프롬프트 없이 공개키 인증만 시도한다. 실패하면 암호를 재요청하지 않고 오류로 종료한다.
- `ConnectTimeout=8`: 연결 단계의 제한 시간을 8초로 둔다.
- 접속이 끝나면 Ubuntu 셸에서 `exit`를 실행한다.

### 연결 확인 및 기본 진단

SSH 접속 후 다음 읽기 전용 명령으로 대상과 상태를 확인할 수 있다.

```bash
hostname
whoami
date '+%F %T %Z'
uptime -s
who -b
systemctl is-active dcu-launchd.service
ss -ltn
```

서비스 상태와 diagd TCP listener는 별개의 항목이므로 각각 확인한다. diagd의 기본 포트는 `47000`이다.

### 인증 실패 시 점검

1. 개인키 경로가 실제 파일을 가리키는지 Windows에서 확인한다. 개인키 내용을 출력하지 않는다.
2. 접속 대상 계정과 호스트 주소가 현재 Ubuntu 환경과 일치하는지 확인한다.
3. 공개키가 Ubuntu 대상 계정의 `~/.ssh/authorized_keys`에 등록되어 있는지 확인한다.
4. 권한 오류가 발생하면 Ubuntu의 `~/.ssh` 및 `authorized_keys` 권한을 확인한다. 원격 파일을 변경하기 전에는 현재 상태를 확인하고 별도로 승인받는다.
5. 키 인증을 대화형으로 진단해야 할 때만 `BatchMode=yes`를 제거한다. 비밀번호나 개인키를 채팅·로그·저장소에 입력하지 않는다.

### 검증 이력

- 2026-12-14: Windows에서 기존 Ed25519 개인키를 `-i`로 명시하고 `IdentitiesOnly=yes`, `BatchMode=yes`를 적용한 OpenSSH 접속에 성공했다.
- 해당 접속 경로로 Ubuntu의 부팅 시각 및 systemd 서비스 상태를 읽기 전용 확인했다.
- 공개 문서에는 실제 주소, 계정명, 개인키 파일명과 사용자별 경로를 남기지 않는다.


## resetreason 진단 조회 요구사항

- diagd 시작 시 일회성 소비해 메모리에 보관한 resetreason을 인증된 진단 명령 `GET_RESET_REASON`으로 조회할 수 있도록 한다.
- 응답 형식은 `RESET_REASON 0\n` 또는 `RESET_REASON 1\n`이다.
- 조회는 메모리만 읽는 읽기 전용 동작이며 파일 재조회·상태 변경·reboot 동작을 일으키지 않는다.
- reboot와 동일한 DCU1 인증 및 allow-list를 적용하며, helper의 action 인증 범위에 진단 action을 추가한다. 진단 요청은 reboot 경로와 분리한다.
- 현재 구현에는 진단 명령이 없으므로 소스·프로토콜 구현과 테스트가 남아 있다.


## resetreason 인증 조회 구현 상태 (2026-12-14)

- 시작 시 유효 marker를 메모리에 적재한 뒤 unlink한다. 잘못된 marker는 기본값 0으로 처리하고 파일은 보존한다. unlink 실패 시 메모리 값은 유지한다.
- 진단 요청은 `DCU1 HELLO GET_RESET_REASON`이며 helper action `get_reset_reason`을 HMAC payload에 포함한다. reboot action `reboot`과 MAC domain이 분리된다.
- helper는 인증·replay 검증 후 조회 action에 대해 `AUTH-OK`만 반환하고 종료한다. diagd가 시작 시 적재한 메모리 값을 `RESET_REASON 0/1`로 응답한다. 조회 helper 분기는 reboot syscall 코드보다 앞서 종료하므로 조회로 재부팅하지 않는다.
- Windows 조회 클라이언트는 `diagd/tools/diagd-get-resetreason.bat`이며 기존 DPAPI CurrentUser credential을 재사용한다.
- 현재 작업 브랜치 구현 초안이며 Ubuntu 빌드, 통합 인증 조회 및 Windows BAT 실행 검증은 아직 남아 있다. 운영 설치·서비스 변경·실제 reboot는 수행하지 않는다.


## resetreason 조회 통합검증 보완 (2026-12-14)

- Ubuntu 임시 복제본에서 최신 작업 브랜치를 빌드했고 `diagd --self-test`를 통과했다. 두 real-reboot 옵션은 OFF로 유지했다.
- 격리 테스트에서 marker 없음은 기본값 0, 유효한 `1\n`/`0\n`은 메모리 적재 후 파일 삭제, 잘못된 내용은 기본값 0으로 처리하면서 파일 보존을 확인했다.
- 통합 경로 검토 중 installer의 sudoers 규칙이 helper 인자 없는 호출만 허용해 새 action 인자와 불일치하는 문제를 발견했다. 규칙을 `reboot` 및 `get_reset_reason` 두 action으로만 한정해 수정했다.
- 수정된 sudoers 규칙은 임시 파일에 대해 `visudo -cf` 통과했고 installer는 `bash -n` 통과했다. 이는 규칙 문법 검증이며 운영 계정의 실제 sudo 권한 검증은 아니다.
- Windows query BAT의 embedded PowerShell 코드는 Windows PowerShell parser를 통과했다. BAT 실행 및 유효 DPAPI credential을 이용한 실제 요청은 수행하지 않았다.
- 운영 설치, 서비스 재시작, 실제 reboot는 수행하지 않았다. 유효 HMAC helper 교환과 전체 diagd→sudo→helper→client 왕복은 추가 검증이 필요하다.


## resetreason 전체 인증 왕복 검증 (2026-12-14)

- Ubuntu에서 임시 디렉터리에 test secret(32-byte zero key), replay store, resetreason marker를 만들고 main/helper의 파일 경로와 helper 실행 경로만 테스트 경로로 치환해 별도 바이너리로 컴파일했다. 운영 파일·secret·서비스는 사용하지 않았다.
- diagd를 loopback `127.0.0.1`에만 임시 실행하고 Python 테스트 클라이언트가 실제 DCU1 challenge/HMAC 프로토콜로 접속했다.
- 잘못된 HMAC은 `AUTH-FAILED`로 거부됐다. 올바른 HMAC 조회 두 번은 모두 `RESET_REASON 1`을 반환했다. 첫 시작 때 marker가 메모리에 적재된 후 삭제됐고, 두 번째 조회도 같은 메모리 값을 반환했다.
- helper replay store에 성공한 두 요청의 nonce 기록이 생성됐다. 테스트 daemon/listener와 임시 파일은 종료·삭제했다.
- 운영 서비스는 계속 inactive, 기존 diagd 프로세스는 그대로 유지했다. 실제 Windows BAT 실행과 운영 서비스 계정의 sudo 권한 검증은 아직 남아 있다. 운영 설치·서비스 변경·재부팅은 수행하지 않았다.

## 2026-12-14 resetreason 인증 조회 구현 및 검증 기준 갱신

### 동작 기준

- diagd 시작 시 resetreason marker를 한 번 읽고 유효한 `0\\n` 또는 `1\\n` 값을 메모리에 보관한다.
- 유효 marker는 메모리 적재 후 파일에서 소비한다. 파일이 없으면 기본값 0을 사용한다. 형식·메타데이터·읽기가 유효하지 않으면 기본값 0으로 처리하고 잘못된 파일은 보존하며 경고를 남긴다. unlink 실패 시 메모리 값은 유지하고 오류를 기록한다.
- 인증된 조회 요청은 `DCU1 HELLO GET_RESET_REASON`이며 응답은 `RESET_REASON 0\\n` 또는 `RESET_REASON 1\\n`이다.
- 조회 action은 `get_reset_reason`을 HMAC canonical payload에 포함해 reboot action `reboot`과 분리한다. DCU1 인증, nonce/replay 보호 및 클라이언트 IP allow-list를 동일하게 적용한다.
- 조회 helper는 인증·replay 검증 후 `AUTH-OK`를 반환하고 종료한다. diagd는 시작 시 적재한 메모리 값만 응답하며 파일 재조회·변경이나 reboot syscall을 수행하지 않는다.
- 실제 reboot helper는 인증된 reboot action에 대해서만 reboot 직전 marker를 원자적으로 기록·동기화한 뒤 reboot syscall 경로로 진행한다. Dry-run 빌드에서는 marker 기록도 하지 않는다.

### 검증 이력 및 범위

- Ubuntu 임시 복제본에서 diagd/helper 빌드와 `diagd --self-test`를 통과했다. resetreason loader의 missing/valid/invalid 케이스를 별도로 확인했다.
- installer는 `bash -n`, 임시 sudoers 규칙은 `visudo -cf` 검증을 통과했다. 이는 문법 검증이며 운영 서비스 계정의 effective 권한 검증을 의미하지 않는다.
- 전체 loopback 통합 테스트에서 실제 TCP DCU1 challenge/HMAC 왕복을 수행했다. 잘못된 HMAC은 `AUTH-FAILED`, 유효 조회 두 번은 각각 `RESET_REASON 1`을 반환했다. marker가 daemon 시작 시 소비되고 반복 조회는 메모리 값을 유지하는 점과 replay nonce 기록을 확인했다.
- 이 테스트는 임시 secret·임시 바이너리·loopback listener를 사용했으며 실제 reboot 옵션을 비활성화했다. 운영 서비스, 기존 diagd 프로세스, 운영 secret 및 운영 파일은 변경하지 않았다.
- Windows `diagd-get-resetreason.bat`의 embedded PowerShell parser 검증은 완료했으나, DPAPI CurrentUser credential을 사용한 Windows 실실행은 남아 있다. 실제 설치된 systemd 서비스 계정의 sudo helper 권한도 별도 확인이 필요하다.
- 운영 설치·서비스 재시작·실제 reboot는 별도 승인 없이 수행하지 않는다. loopback 통합 테스트 성공만으로 운영 환경 전체가 검증됐다고 판정하지 않는다.


## DeskMCP 최신 main 및 운영 경로 검증 (2026-12-14)

- GitHub main 최신 커밋 `19d3e5d7328893e35a344268fa6e295977a4d9b2`를 Ubuntu의 별도 임시 clone으로 받아 검증했다. 기존 `~/DCU` 작업 트리와 기존 변경·미추적 파일은 수정하지 않았다.
- diagd, reboot helper, launchd의 CMake 구성·빌드가 성공했다. real-reboot 옵션을 OFF로 둔 빌드에서 `diagd --self-test`가 통과했다. CMake 기본 구성에서도 helper 바이너리에 reboot 심볼이 없는 것을 확인했다. 실제 reboot 요청은 실행하지 않았다.
- `bash -n`으로 installer와 secret setter 스크립트 문법을 확인했고, Windows에서 reboot/query BAT의 embedded PowerShell과 registration BAT의 UTF-16LE EncodedCommand를 PowerShell parser로 검사해 모두 통과했다. 등록 BAT와 reboot BAT의 실제 실행은 하지 않았다.
- CTest에는 등록된 테스트가 없었다. 저장소의 Python protocol test는 파일 설명상 구형 DCU-REBOOT-V1 테스트이므로 현재 DCU1 자동 테스트로 계산하지 않았으며, Python 구문 검사만 수행했다.
- 운영 Ubuntu에서 `dcu-launchd.service`가 active/enabled이고 launchd·diagd 프로세스 및 TCP 47000 listener가 존재함을 읽기 전용으로 확인했다. 운영 서비스·프로세스·설정은 변경하지 않았다.
- 운영 unit의 effective drop-in에서 `NoNewPrivileges=no`, capability bounding set에 `CAP_SYS_BOOT/CAP_SETUID/CAP_SETGID`, 빈 AmbientCapabilities를 확인했다. launchd/diagd 프로세스의 effective capabilities는 비어 있었다.
- 설치된 `/etc/sudoers.d/dcu-diagd`는 helper 인자 없는 호출만 허용한다. 최신 diagd는 helper에 `reboot` 또는 `get_reset_reason` 인자를 전달한다. 두 인자 호출은 서비스 계정 기준 허용되지 않고 인자 없는 호출만 허용되는 것을 확인했다. `visudo -c` 문법 검사는 통과했지만, 이는 필요한 action 권한이 올바르다는 뜻이 아니다.
- 별도 메타데이터 점검에서는 DPAPI 파일 존재 여부와 크기만 확인했다. 이후 read-only query BAT는 credential을 CurrentUser DPAPI로 메모리에서 복호화했으나, 서버 challenge 형식이 맞지 않아 HMAC 계산·전송 전에 종료했다. secret bytes는 출력·로그·네트워크로 노출되지 않았다. Windows query BAT로 운영 listener에 읽기 전용 ResetReason 조회를 시도했으나 challenge 대신 `Invalid server challenge`가 반환됐다. sudoers 인자 불일치와 일치하는 실패 양상이다. HMAC 인증은 완료되지 않았고 reboot 경로에 진입하지 않았다.
- 운영 sudoers, systemd drop-in, helper, secret, 서비스 및 listener는 변경하지 않았다. 실제 재부팅, 등록 BAT 실행, 서비스 재시작은 수행하지 않았다.
- 후속 수정은 설치 스크립트가 helper의 `reboot`와 `get_reset_reason` action만 정확히 허용하도록 운영 sudoers를 동기화한 뒤, 서비스 계정의 두 action 권한과 Windows read-only query를 재검증하는 것이다. 운영 설정 변경·서비스 재시작은 별도 승인 후 진행한다.


### 운영 reboot helper 추가 확인 (2026-12-14)

- 설치된 `/usr/libexec/dcu-diagd-reboot-helper` 바이너리의 undefined symbol 목록에서 Linux `reboot` syscall 참조를 확인했다. 즉, 운영 설치 helper는 실제 reboot 코드 경로가 포함된 빌드다.
- `/etc/dcu/diagd.key`는 root:root, mode 0600, 32 bytes로 확인했다. secret 내용은 열거나 출력하지 않았다.
- 설치 sudoers는 helper의 인자 없는 실행만 허용하며, 현재 helper 소스는 인자가 없으면 기본 action을 `reboot`로 선택한다. 이 조합은 action별 최소 권한 규칙이 아니다.
- 최신 diagd는 helper에 명시적 `reboot` 또는 `get_reset_reason` 인자를 전달하므로 현재 설치 규칙과 일치하지 않는다. 실제 query BAT는 challenge 전에 실패했다.
- **무인자 helper는 실행하지 않았다.** 유효 HMAC 입력 시 실제 재부팅으로 이어질 수 있으므로 이 경로를 검증 목적으로 호출하지 않는다.
- 운영 sudoers 및 systemd 설정을 변경하지 않았다. 후속 조치는 기존 규칙을 helper의 두 명시적 action에만 허용하도록 교체하고, 무인자 호출이 거부되는지와 각 action의 허용 여부를 비재부팅 방식으로 검증하는 것이다. 이 운영 변경은 별도 승인 후 수행한다.


### DRY-RUN 유효성 및 운영 위험 추가 점검 (2026-12-14)

- 최신 `diagd/src/main.c`는 `DIAGD_DRY_RUN`을 읽지 않으며 `DIAGD_ENABLE_REAL_REBOOT` 매크로도 참조하지 않는다. 따라서 이 두 설정을 daemon의 실제 reboot 차단 장치로 간주할 수 없다.
- 운영 systemd effective Environment에는 `DIAGD_DRY_RUN`이 없음을 값 자체를 출력하지 않고 존재 여부만 확인했다. drop-in의 빈 `Environment=` 재설정도 확인했다.
- 운영 helper에는 실제 `reboot` syscall 심볼이 존재한다. 따라서 운영 helper는 DRY-RUN 전용 바이너리가 아니다.
- 현재 daemon의 action 인자 호출은 sudoers에 의해 거부되는 것으로 확인됐지만, sudoers는 인자 없는 helper 호출을 허용하고 helper는 인자 생략 시 `reboot` action을 기본 선택한다. 이 경로는 실제 reboot 코드가 포함된 helper와 결합되므로 잠재적 위험 경로다.
- 무인자 helper 및 reboot action은 절대로 시험 실행하지 않았다. 운영 daemon/service/helper/sudoers 설정을 변경하거나 재시작하지 않았다.
- 후속 수정은 (1) sudoers를 명시적 action 두 개로만 제한하고 무인자 호출을 거부, (2) dry-run을 환경변수에 의존하지 않는 명시적 fail-closed 설계로 정리, (3) 운영 helper 빌드 모드와 systemd effective 설정을 문서화, (4) 비재부팅 검증 경로에서 권한·응답을 재시험하는 순서로 진행해야 한다.


## 2026-12-14 DeskMCP 검증 결과와 현재 운영 기준

이 절은 앞선 resetreason 구현·loopback 테스트 이력을 보존하면서, 최신 `main` 및 실제 운영 환경을 DeskMCP로 확인한 결과를 현재 기준으로 정리한다. 과거 임시 환경의 통과 결과를 운영 환경 검증 완료로 해석하지 않는다.

### 현재 확인된 코드 및 테스트 상태

- GitHub `main` 기준 Ubuntu 임시 clone에서 diagd, reboot helper, launchd의 CMake configure/build와 `diagd --self-test`가 통과했다.
- real-reboot 옵션을 끈 빌드와 기본 helper 빌드에서 reboot syscall 심볼이 없는 것을 확인했다. 반면 설치된 운영 helper에는 실제 reboot syscall 심볼이 있다.
- installer 및 secret setter의 셸 문법 검사, Windows reboot/query/registration BAT의 embedded PowerShell parser 검사는 통과했다.
- CTest 테스트 등록은 0개이며, 저장소 Python protocol 테스트는 구형 `DCU-REBOOT-V1` 대상이다. 현재 DCU1 자동화 테스트로 간주하지 않는다.
- 과거 별도 loopback harness의 HMAC·replay·ResetReason 반복 조회 통과는 격리 환경 결과이며 운영 권한·Windows 실제 실행 검증과 구분한다.

### 운영 환경에서 확인된 불일치 및 위험

- 운영 `dcu-launchd.service`는 active/enabled이며 launchd·diagd 프로세스와 TCP 47000 listener가 관찰됐다.
- 설치 sudoers는 reboot helper의 무인자 실행만 허용한다. 최신 diagd는 helper에 명시적 `reboot` 또는 `get_reset_reason` 인자를 전달하므로 현재 설치 규칙과 맞지 않는다.
- 운영 helper는 실제 reboot syscall을 포함하며 helper 소스는 action 인자가 없으면 `reboot`를 기본 선택한다. 무인자 helper 호출은 실행하지 않았다.
- 최신 diagd는 `DIAGD_DRY_RUN` 환경변수를 읽지 않는다. 운영 systemd effective Environment에도 해당 변수가 없어, 이를 실제 reboot 차단 수단으로 볼 수 없다.
- Windows ResetReason query BAT는 운영 listener에서 유효 challenge를 받지 못해 `Invalid server challenge`로 종료했다. HMAC 생성·전송 전 단계의 실패이며 인증 성공이나 조회 성공으로 계산하지 않는다.
- DPAPI credential은 Windows 프로세스 메모리에서만 복호화되었고 secret 내용은 출력·로그·네트워크로 노출되지 않았다.

### 현재 안전 기준과 다음 작업

1. 운영 reboot BAT와 helper를 실행하지 않는다. 무인자 helper는 특히 실행 금지다.
2. helper action 인자가 없거나 알 수 없는 경우 즉시 실패하도록 구현해 기본 reboot action을 제거한다.
3. sudoers는 helper의 명시적 `reboot`와 `get_reset_reason` action만 허용하고 무인자 호출은 거부하도록 한다.
4. DRY-RUN은 환경변수 존재 여부에 기대지 말고, 컴파일·실행 경로에서 fail-closed로 보장하며 기본 빌드는 reboot syscall을 포함하지 않도록 한다.
5. 격리 환경에서 helper action 파싱, sudoers 인자 일치, 무인자 거부, read-only query 및 Windows DPAPI 클라이언트를 검증한다.
6. 운영 sudoers/systemd/helper 적용과 서비스 재시작은 변경 계획을 확인하고 별도 승인을 받은 뒤 수행한다.

운영 설정·서비스·프로세스·secret은 이번 점검에서 변경하지 않았으며 실제 재부팅도 수행하지 않았다.

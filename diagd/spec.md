# diagd Specification

> **Current implementation note (2026-12-13):** Sections describing the original ASCII `0` protocol are historical prototype documentation and are superseded by the DCU1 HMAC challenge-response and helper implementation described in sections 18–20. The latest replay-store and child-timeout hardening is not yet built or runtime-tested on Ubuntu; this feature branch is not an installed/approved production configuration.

## 1. 목적

diagd는 DCU라는 소형 임베디드 Linux 시스템의 동작을 Ubuntu 환경에서 모사하기 위한 시스템 데몬이다. Windows 관리 클라이언트 등 외부 관리 장치와 Ethernet LAN 기반 TCP/IP로 통신하며, DCU1 HMAC-SHA-256 challenge-response로 인증된 고정 reboot 요청을 처리한다. 기본 helper 빌드에서는 인증 성공 후에도 DRY-RUN만 수행하며 실제 재부팅 코드는 별도 compile-time gate 없이는 활성화되지 않는다.

diagd는 GUI 없이 동작하며 launchd의 관리 대상 프로세스로 실행된다. launchd는 diagd의 생명주기를 감독하고, diagd는 외부 통신과 명령 처리를 담당한다.

## 2. 책임 경계

- **systemd:** Ubuntu 부팅 시 launchd를 시작하고 launchd 데몬의 생명주기를 관리한다. systemd 연동은 별도 후속 작업이다.
- **launchd:** 정적 레지스트리에 등록된 diagd 실행 파일을 시작하고 100ms 주기로 실행 상태 및 중복 실행을 감시·복구한다.
- **diagd:** 외부 클라이언트 통신, 명령 수신 및 검증, 명령에 대응하는 시스템 수준 동작 요청, 결과 및 진단 로그 기록을 담당한다.
- **외부 관리 클라이언트:** 인증된 요청을 전송하고 응답을 확인한다. 초기 개발·검증 클라이언트는 Windows PC를 가정한다.

diagd는 launchd의 프로세스 감시 기능을 대체하지 않는다. 인증된 reboot 요청의 동작 대상은 diagd가 아니라 Ubuntu 시스템 전체다.

## 3. 현재 구현 범위

- Linux용 C11 실행 파일
- GUI 없이 포그라운드에서 실행
- SIGTERM 및 SIGINT를 받아 정상 종료
- launchd가 실행 파일을 감시하고 중복 실행을 복구
- launchd와 동일한 출력 디렉터리에 실행 파일 배치
- TCP IPv4 서버 및 DCU1 HELLO/CHALLENGE/AUTH challenge-response 수신
- `DIAGD_ALLOWED_CLIENT`에 지정된 단일 IPv4 클라이언트 주소 허용
- HMAC 인증, challenge 만료, nonce replay 방지 및 고정 helper를 통한 reboot 요청 처리
- SIGTERM/SIGINT 정상 종료 및 `--self-test` 명령 파서 검사
- 기본 helper 빌드에서 `DCU_ENABLE_REAL_REBOOT` 미정의 시 DRY-RUN 유지

## 4. 목표 아키텍처 초안

초기 구성은 다음과 같다.

    Windows 관리 클라이언트
            |
            | 로컬 네트워크
            | 인증된 요청 / 결과 응답
            v
    Ubuntu
      systemd (후속 연동)
        └── launchd
              └── diagd
                    └── 제한된 시스템 관리 작업

diagd는 요청을 수신한 뒤 다음의 논리적 단계를 거치는 구조를 목표로 한다.

1. TCP 연결 수락
2. 관리 클라이언트 확인
3. 명령 바이트 수신 및 형식 검증
4. 허용된 명령인지 확인
5. 해당 작업 수행
6. 처리 결과 응답 및 연결 정리
7. 요청 및 작업 결과를 로그로 기록

위 책임 흐름의 HMAC 인증·helper relay는 기능 브랜치에 구현되어 있다. 최신 replay 저장 및 child timeout 보강은 별도 Ubuntu 재빌드 검증이 남아 있다.

## 5. 초기 통신 설계 이력 (legacy prototype)

이 절의 ASCII `0` 프레이밍은 초기 prototype 이력이며 현재 기능 브랜치의 DCU1 HMAC 프로토콜로 대체되었다.

- **네트워크 범위:** 초기에는 Windows 관리 클라이언트와 Ubuntu가 동일한 로컬 네트워크에 있는 환경을 대상으로 한다.
- **전송 방식:** Ethernet 네트워크 위의 TCP/IP 통신을 사용한다. Ethernet 프레임을 직접 파싱하는 raw Ethernet 방식이 아니라 일반적인 TCP 소켓을 사용한다.
- **legacy 명령 형식:** 초기 prototype은 ASCII `0` 한 바이트를 사용했으나 현재 인증 프로토콜에서는 사용하지 않는다.
- **요청 식별:** 현재 DCU1 인증은 client ID, server-issued timestamp, 256-bit nonce 및 고정 reboot 명령을 MAC에 결합한다. 별도 범용 요청 ID 및 다중 명령은 구현 범위가 아니다.
- **응답:** 요청 ID, 성공·실패 상태, 결과 코드 및 필요한 결과 정보를 반환하는 형태를 검토한다.
- **기본 포트:** TCP 47000이며 `DIAGD_PORT` 환경변수로 변경할 수 있다.
- **바인딩 주소:** 기본값은 `0.0.0.0`이며 `DIAGD_BIND_ADDRESS`로 변경할 수 있다.
- **클라이언트 허용:** `DIAGD_ALLOWED_CLIENT`는 HMAC 인증 전 적용되는 보조 IPv4 allow-list다. 미설정 시 loopback만 허용한다. 암호학적 요청 인증은 DCU1 HMAC challenge-response가 담당하며 TCP 전송 자체는 TLS로 암호화되지 않는다.
- **현재 명령 프레이밍:** 클라이언트는 `DCU1 HELLO`를 보내고 서버 challenge에 대해 `DCU1 AUTH`를 반환한다. 각 line read에는 monotonic deadline과 최대 프레임 길이를 적용한다.

초기 prototype의 ASCII `0` 프로토콜은 폐기되었다. 현재 기능 브랜치의 명령은 고정 reboot action이며, 인증·allow-list·DRY-RUN 기본값을 유지한다.

## 6. 인증 및 권한 모델 초안

- `DIAGD_ALLOWED_CLIENT`는 보조 접근 필터다. 클라이언트 인증은 HMAC-SHA-256 challenge-response, nonce 및 만료 검증으로 수행한다.
- 메시지 인증은 HMAC-SHA-256으로 구현되었다. TLS/서버 인증을 통한 전송 구간 보호는 아직 구현되지 않았다.
- 인증 정보는 소스 코드나 공개 저장소에 직접 포함하지 않는다.
- 인증 실패, 잘못된 요청 및 허용되지 않은 명령은 거부하고 감사 가능한 이벤트로 기록한다.
- 명령은 허용 목록 기반으로 제한한다. 임의의 셸 명령이나 임의 실행 파일 경로를 전달받아 실행하는 인터페이스는 제공하지 않는다.
- 시스템 권한이 필요한 작업은 일반 네트워크 처리 권한과 분리한다. 필요한 최소 권한만 별도 실행 경로에 부여하는 방식을 검토한다.
- Windows DPAPI CurrentUser 자격 증명과 Ubuntu root 전용 secret/helper 경계가 구현되었다. 자동 키 교체·폐기, TLS 및 rate limiting은 후속 항목이다.

## 7. 초기 명령 체계 초안

초기 기능은 작게 시작하되 명령 체계는 향후 확장할 수 있도록 설계한다.

| 명령 | 목적 | 초기 범위 제안 |
|---|---|---|
| `ping` | diagd의 응답 여부 확인 | 초기 필수 |
| `status` | 시스템 및 데몬 상태 조회 | 초기 필수 |
| `reboot` | Ubuntu 시스템 재부팅 요청 | 핵심 목표 기능 |
| `shutdown` | 시스템 종료 | 후속 논의 |
| `restart_service` | 지정된 서비스 재시작 | 후속 논의 |

초기 구현의 ASCII `0` 명령은 legacy prototype이다. 현재 기능 브랜치는 고정 reboot action만 인증 처리하며 `ping`, `status` 등은 구현하지 않는다.

## 8. 위험 작업 및 재부팅 안전성

재부팅은 시스템 전체에 영향을 주는 작업이므로 다음 보호 조건을 설계·구현해야 한다.

- 인증된 reboot action은 DCU 임베디드 Linux의 시스템 리셋을 모사하며, diagd 프로세스 재시작이 아닌 Ubuntu 운영체제 전체 재부팅을 요청한다.
- 요청은 DCU1 HELLO/CHALLENGE/AUTH 프레임을 엄격히 검증하며, 잘못된 형식·MAC·client ID·만료 challenge 및 replay nonce는 거부한다.
- 재부팅은 Linux `reboot(RB_AUTOBOOT)` syscall을 호출한다. 호출 프로세스에는 `CAP_SYS_BOOT` 등 시스템 재부팅 권한이 필요하며 권한이 없으면 오류를 기록한다.
- 시스템 작업은 고정 경로 helper로 분리되어 있으며 diagd는 secret을 직접 읽지 않는다. helper 설치 및 sudoers/secret provisioning은 운영 환경에 적용하지 않았다.
- 요청 ID 또는 별도 중복 방지 수단으로 재전송에 따른 중복 실행을 방지한다.
- 요청 수신, 인증 결과, 승인·거부 및 작업 결과를 기록한다.
- 실제 재부팅 테스트는 별도의 명시적 승인과 안전한 테스트 조건을 확보한 뒤 수행한다.

임의 셸 명령 실행은 설계 범위에 포함하지 않는다. 현재 helper는 MAC에 결합된 고정 reboot action만 처리한다.

## 9. 로깅 및 진단

향후 다음 이벤트를 기록하는 방안을 검토한다.

- 데몬 시작 및 정상 종료
- 클라이언트 연결 처리 및 허용 목록 거부
- 명령 수신·파싱 성공 및 실패
- 재부팅 명령 수락, dry-run 처리 및 syscall 실패
- 데몬 시작 및 정상 종료

로그에는 비밀번호, 개인키, 토큰 등 인증 비밀값을 기록하지 않는다. 공개 저장소의 로그와 문서에는 실제 IP, 계정명, 호스트명 및 개인 환경 식별 정보를 구체적으로 남기지 않는다.

## 9.1 초기 TCP 명령 프로토콜 (legacy; superseded by DCU1 HMAC)

첫 번째 네트워크 기능은 Ethernet 기반 LAN에서 TCP/IP 소켓으로 명령을 받는 최소 기능으로 구현한다.

- Windows 관리 클라이언트가 Ubuntu의 diagd TCP 서버에 연결한다.
- 클라이언트는 ASCII 문자 `0`에 해당하는 1바이트를 전송한 뒤 송신 방향을 종료한다(`shutdown(SHUT_WR)`).
- diagd는 원격 IPv4 주소가 `DIAGD_ALLOWED_CLIENT`와 일치하는지 확인하고, EOF까지 수신한 데이터가 정확히 한 바이트 `0`인지 검사한다.
- 현재 IP allow-list는 인증을 대체하는 강한 보안 수단이 아니다. 실제 운영 환경에서는 별도 인증·암호화가 필요하다.
- 검증을 통과하면 Ubuntu 시스템 전체에 대해 `reboot(RB_AUTOBOOT)` syscall을 호출한다. 호출 권한이 없으면 오류를 로그로 남긴다.
- 그 외 바이트, 빈 요청, 잘못된 형식 또는 허용되지 않은 클라이언트의 요청은 거부한다.
- 재부팅 요청이 접수되면 가능한 범위에서 결과를 기록하고 연결을 정리한다. 재부팅이 시작된 뒤에는 연결이 끊길 수 있으므로 클라이언트는 연결 종료만으로 재부팅 성공을 단정하지 않는다.

여기서 Ethernet 통신은 Ethernet 링크 위의 일반 TCP/IP 통신을 뜻한다. Ethernet 프레임을 직접 읽는 raw socket 프로토콜은 사용하지 않는다.

이 절의 ASCII `0` 절차는 historical prototype 설명이며 현재 소스 경로에서 사용하지 않는다. 현재 기본 TCP 포트는 47000, bind 주소는 `0.0.0.0`, `DIAGD_ALLOWED_CLIENT` 미설정 시 loopback만 허용한다. IP allow-list는 HMAC 인증 전 보조 필터다.

## 10. 실행 및 빌드

diagd는 launchd와 같은 디렉터리에 실행 파일을 생성한다. launchd는 자신의 실행 파일 위치를 기준으로 sibling executable인 diagd를 찾는다.

    cmake -S diagd -B diagd/build
    cmake --build diagd/build

빌드 결과는 `launchd/build/diagd`이며 launchd 실행 파일은 `launchd/build/launchd`에 둔다.

## 11. 설계 및 구현 원칙

- 초기 버전은 launchd에 의해 감독되는 포그라운드 프로세스다.
- 자체 데몬화하지 않는다.
- SIGTERM 및 SIGINT를 정상 처리한다.
- 네트워크 요청은 IP allow-list 및 DCU1 HMAC 인증·nonce 검증을 통과하기 전까지 helper 작업을 실행하지 않는다.
- 기본 helper 빌드는 `DCU_ENABLE_REAL_REBOOT`가 정의되지 않아 인증 성공 후에도 DRY-RUN을 반환한다. 실제 reboot 코드는 현재 기본 빌드에서 비활성화된다.
- `DIAGD_BIND_ADDRESS`, `DIAGD_PORT`, `DIAGD_ALLOWED_CLIENT` 환경변수로 수신 인터페이스·포트·보조 허용 클라이언트를 설정한다.
- 임의 셸 명령 실행 인터페이스를 제공하지 않고 명시적인 명령 허용 목록을 사용한다.
- 네트워크 처리와 높은 권한이 필요한 시스템 작업의 권한 경계를 분리한다.
- 현재 구현, 논의 중인 제안, 확정된 설계를 문서에서 구분한다.
- 구현 또는 검증되지 않은 기능을 완료된 것으로 기술하지 않는다.

## 12. 후속 설계 결정 항목

1. TCP 서버의 바인딩 주소, 포트 및 연결 정책
2. 관리 클라이언트 식별·인증 방식과 허용 클라이언트 관리
3. 전송 구간 암호화와 클라이언트 인증 방식
4. 클라이언트 등록·폐기 및 인증 정보 보관 방식
5. 향후 확장할 요청·응답 스키마와 오류 코드
6. 재전송 및 중복 재부팅 요청 처리 정책
7. `status`에서 제공할 시스템 정보의 범위
8. 재부팅 권한을 분리하는 최소 권한 실행 구조
9. 로그 저장 위치, 형식 및 보존 정책
10. 서버 시작 실패, 네트워크 단절 및 비정상 요청 처리
11. Windows 클라이언트와 Ubuntu 데몬 간 통합 테스트 시나리ו


## 9.2 DCU 시스템 리셋 동작의 의미

인증된 reboot action은 단순한 diagd 프로세스 재시작이나 launchd의 자식 프로세스 복구를 의미하지 않는다. DCU 임베디드 Linux 시스템에서 리셋 명령을 수신했을 때의 동작을 모사하기 위해 Ubuntu 운영체제 전체를 재부팅하는 기능이다.

- 재부팅 대상은 Ubuntu 시스템 전체다.
- diagd는 DCU1 HMAC challenge-response를 helper와 중계하며, helper는 MAC·timestamp·nonce 검증 성공 시 고정 reboot action을 처리한다.
- 그 외 데이터, 빈 요청 및 잘못된 형식은 재부팅 명령으로 처리하지 않는다.
- 시스템 재부팅은 권한이 필요한 동작이므로 구현 시 명시적인 권한 실행 경로를 마련한다.
- 재부팅 요청 직후 TCP 연결이 종료될 수 있으므로 연결 종료만으로 재부팅 완료를 판단하지 않는다.
- 실제 재부팅 검증은 개발용 환경에서 별도 승인과 안전 조건을 확인한 뒤 수행하며, 빌드·파싱 검증과 실제 재부팅 검증을 구분해 기록한다.

이 기능은 DCU의 임베디드 Linux 동작을 Ubuntu에서 모사하기 위한 요구사항이며, 일반적인 원격 관리 편의 기능으로 범위를 축소하지 않는다.


## 13. 현재 구현 설정 및 클라이언트 규약

| 환경변수 | 기본값 | 설명 |
|---|---|---|
| `DIAGD_BIND_ADDRESS` | `0.0.0.0` | TCP 서버 IPv4 bind 주소 |
| `DIAGD_PORT` | `47000` | TCP listen 포트 |
| `DIAGD_ALLOWED_CLIENT` | `127.0.0.1` | 명령을 허용할 관리 클라이언트 IPv4 주소. 미설정 시 loopback만 허용 |
| `DIAGD_DRY_RUN` | 비활성 | `1`이면 재부팅 syscall을 호출하지 않고 DRY-RUN 응답 |

클라이언트 요청 절차:

1. TCP 연결
2. `DCU1 HELLO` 전송
3. `DCU1 CHALLENGE` 수신
4. DPAPI 보호 secret으로 HMAC 계산 후 `DCU1 AUTH` 전송
5. `DRY-RUN` 또는 승인된 결과 응답 수신

실제 재부팅 경로는 diagd가 아닌 고정 helper 내부에 존재하며 `DCU_ENABLE_REAL_REBOOT` compile-time gate로 보호된다. 기본 기능 브랜치 빌드는 이 define을 활성화하지 않으며 실제 재부팅은 검증하지 않았다.


## 14. 인증된 원격 재부팅 및 최소 권한 운영 계획

초기 ASCII 단일 바이트 프로토콜은 legacy prototype으로 대체되었다. 현재 기능 브랜치는 HMAC 인증을 사용하며 IP allow-list는 보조 필터다.

목표 구조:
- Windows BAT와 diagd 사이에 HMAC-SHA-256 challenge-response를 도입한다.
- 서버는 OS CSPRNG로 일회성 nonce를 생성하고 짧은 만료시간을 적용한다.
- MAC은 프로토콜 버전, client ID, nonce 및 고정 명령(reboot)을 모두 포함한다.
- nonce 재사용, 만료, 잘못된 MAC, 잘못된 프레임은 거부한다. MAC 비교는 constant-time으로 수행한다.
- 공유 비밀은 Git에 저장하지 않는다. Ubuntu는 root 소유 제한 파일, Windows는 보호된 사용자 자격 증명 저장소를 사용한다. 비밀값과 인증 응답은 로그에 남기지 않는다.
- IP allow-list는 보조 필터로 유지하며 암호학적 인증을 대체하지 않는다.
- diagd는 일반 사용자 권한으로 유지한다. CAP_SYS_BOOT를 diagd 또는 launchd에 직접 부여하지 않는다.
- 시스템 재부팅은 인수가 고정된 단일 목적 helper/service를 통해서만 요청한다. 임의 명령·경로·셸 입력을 helper에 전달하지 않는다.
- 인증 키, helper 또는 필수 설정이 없거나 검증이 실패하면 fail-closed로 동작한다.
- 기본 실행 모드는 DRY-RUN이다. 실제 동작은 인증·권한 경계·테스트를 통과한 뒤 별도 운영 승인 절차로 활성화한다.

구현 계획은 기능 브랜치에서 코드로 반영되었다. 현재 남은 작업은 최신 replay-store/helper-timeout 변경의 Ubuntu 빌드 및 runtime 검증, Windows PowerShell 5.1/DPAPI/HMAC 네트워크 경로 검증, 설치·secret provisioning 검토다. 실제 운영 설치와 실제 재부팅 활성화는 별도 승인 대상이다.

현재 기능 브랜치에는 HMAC challenge-response와 helper 코드가 구현되어 있다. 다만 최신 hardening 변경의 빌드·통합 검증 및 운영 설치가 미완료이므로 운영 배포 준비 완료로 간주하지 않는다.


## 15. 실제 재부팅 비활성화 기본값 및 검증

- `diagd/src/main.c`는 기본 실행을 DRY-RUN으로 변경했다. `DIAGD_DRY_RUN` 미설정 또는 `1`이면 재부팅 syscall을 호출하지 않는다.
- `DIAGD_DRY_RUN=0`은 빌드 시 `DIAGD_ENABLE_REAL_REBOOT`가 명시적으로 정의되지 않은 경우 서버 시작 단계에서 거부한다. 현재 CMake 구성은 해당 매크로를 정의하지 않으므로 기본 빌드에서는 실제 재부팅 경로가 비활성화된다.
- 이 절은 HMAC/helper 도입 이전의 DRY-RUN 안전 조치 이력이다. 현재 기능 브랜치의 인증·helper 구현 및 compile-time gate 현황은 18~20절을 기준으로 한다.
- 별도 Ubuntu 작업 clone에서 CMake 빌드와 `--self-test`를 통과했다. `DIAGD_DRY_RUN=0` 실행이 실제 재부팅 모드 비활성화 메시지로 거부되는 것을 확인했다.
- 운영 중인 launchd/diagd 프로세스와 기존 작업 clone은 변경하지 않았다. 실제 재부팅은 실행하지 않았다.


## 16. 확정된 인증 프로토콜 및 최소 권한 경계 설계 (2026-12-13)

사용자는 최초 설치 시 Ubuntu 관리자 인증을 한 번 수행해 클라이언트 자격 증명을 등록하고, 이후에는 Windows BAT만 실행하는 운영 흐름을 승인했다. 아래 설계는 기능 브랜치의 소스에 구현되었으나 Ubuntu 운영 환경에 설치·provisioning되었다는 뜻은 아니다.

### 인증 프로토콜

- TCP 연결 후 클라이언트가 `DCU1 HELLO\n`을 보낸다.
- 서버는 OS CSPRNG로 생성한 256-bit nonce와 서버 발급 Unix timestamp를 `DCU1 CHALLENGE <issued_at> <nonce_hex>\n` 형식으로 반환한다.
- 클라이언트는 DPAPI로 보호된 client ID와 256-bit 공유 비밀을 사용해 다음 canonical UTF-8 payload의 HMAC-SHA-256을 계산한다: `DCU1\n<client_id>\n<issued_at>\n<nonce_hex>\nreboot\n`.
- 클라이언트는 `DCU1 AUTH <client_id> <mac_hex>\n`을 전송한다. 프레임 길이, 필드 수, hex 길이, client ID 문자 집합을 엄격히 검증한다.
- 서버는 연결별로 한 번만 AUTH를 받고, 30초가 지난 challenge는 거부한다. MAC 및 nonce 원문은 로그에 기록하지 않는다.
- IP allow-list는 인증 전 연결을 줄이는 보조 필터로 유지한다. IP 일치만으로 인증된 것으로 처리하지 않는다.

### root 전용 비밀과 helper 경계

- 네트워크 데몬 `diagd`는 일반 전용 계정으로 실행하며 HMAC 비밀 파일을 직접 읽지 않는다.
- HMAC 비밀은 Ubuntu의 root 소유 mode 0600 파일에 보관한다.
- diagd는 고정 경로의 단일 목적 helper만 인수 없이 호출한다. helper는 stdin의 고정 형식 인증 자료만 읽으며 임의 경로·명령·셸 입력을 받지 않는다.
- helper는 root 전용 비밀을 읽고 HMAC-SHA-256을 검증하며, constant-time MAC 비교를 사용한다. client ID, timestamp, nonce, 명령 및 프로토콜 버전이 모두 MAC에 결합되어야 한다.
- helper는 root 소유의 제한된 replay 상태를 잠금과 원자적 갱신으로 관리해 이미 사용된 nonce를 거부한다. 만료된 nonce만 정리하고 저장량 상한을 둔다.
- helper는 인증 성공 후에도 기본 DRY-RUN이면 reboot syscall을 호출하지 않는다. 실제 재부팅 경로는 별도 빌드/설치 및 명시적 운영 승인 전까지 비활성화한다.
- sudoers 또는 동등한 권한 위임은 전용 diagd 계정이 고정 helper를 인수 없이 실행하는 한 가지 동작만 허용한다. diagd/launchd 자체에 root, CAP_SYS_BOOT 또는 광범위한 sudo 권한을 부여하지 않는다.
- helper, 비밀 파일, replay 상태, sudoers 규칙은 root 소유와 최소 접근 권한을 검사하며 설치 실패 시 fail-closed로 중단한다.

### Windows 최초 등록 및 반복 실행

- 최초 등록 BAT는 Windows CSPRNG로 공유 비밀을 생성하고 DPAPI CurrentUser로 보호해 저장한다.
- 등록 중 공유 비밀은 SSH/SCP 암호화 전송만 사용한다. 비밀을 명령행 인수, 셸 명령 문자열, Git, 로그 또는 콘솔에 출력하지 않는다. 임시 평문 파일은 최소 권한으로 생성하고 성공·실패 모두 정리한다.
- Ubuntu 측 root 설치 단계에서 secret을 root 소유 mode 0600으로 설치하고 helper·sudoers·replay 디렉터리를 설정한다. 이 관리자 인증은 최초 등록/설치 때만 필요하다.
- 이후 reboot BAT는 DPAPI 자격 증명을 읽어 challenge-response를 수행하고, 실행 전 대상 및 재부팅 확인을 표시한다. 별도 PS1 파일 없이 단일 BAT로 동작한다.
- 키 재등록·폐기 및 Windows 프로필 변경 시의 복구 절차를 문서화한다.

### 구현 및 검증 순서

1. 별도 기능 브랜치에서 프로토콜 공통 규약, helper, diagd 연동, Windows 최초 등록/실행 BAT를 함께 구현한다.
2. 인증 성공/실패, MAC 변조, client ID 불일치, 만료, nonce 재사용, 잘못된 프레임, rate limit, secret 권한, helper 부재 및 권한 거부를 검증한다.
3. Ubuntu 별도 작업 clone에서 기본 DRY-RUN 빌드와 loopback/LAN 통합 검증을 수행한다.
4. 설치·등록 자동화는 별도 검토 후 실행한다. 운영 launchd/diagd를 임의로 중단하거나 교체하지 않는다.
5. 실제 reboot 활성화와 실제 재부팅 시험은 위 검증 완료 후 별도 승인 없이는 수행하지 않는다.

이 절의 설계는 17~20절의 기능 브랜치 구현으로 이어졌다. 실제 운영 설치·secret provisioning 및 최신 hardening 검증 상태는 20절을 기준으로 한다.

## 17. HMAC helper 최초 구현 이력 (2026-12-13; superseded by sections 18-20)

기능 브랜치에 다음 구현 파일을 추가했다.
- `diagd/src/main.c`: `DCU1 HELLO` 요청을 받고 helper를 sudo로 실행해 challenge/auth 프레임을 중계한다. diagd는 공유 비밀을 읽지 않는다.
- `diagd/src/reboot_helper.c`: root 전용 32-byte secret을 읽고 OS CSPRNG nonce를 발급한다. HMAC-SHA-256, 30초 challenge 만료, constant-time 비교, nonce replay 기록을 수행한다.
- `diagd/CMakeLists.txt`: OpenSSL Crypto 의존성과 helper 빌드 타깃을 추가했다.
- `diagd/tools/install-diagd-security.sh`: helper 설치, root 전용 replay 디렉터리 생성, 지정된 diagd 계정에 고정 helper만 허용하는 sudoers 규칙을 설치한다.
- `diagd/tools/dcu-diagd-set-secret`: 관리자 실행으로 SSH stdin을 통해 전달된 32-byte 키를 root 전용 파일에 설치한다.
- `diagd/tools/diagd-register.bat`: Windows CSPRNG로 키를 생성하고 SSH/SCP로 전송한 뒤 DPAPI CurrentUser로 보호해 저장한다.
- `diagd/tools/diagd-reboot.bat`: HMAC challenge-response 클라이언트로 교체했다.

중요한 제한:
- 이 절은 최초 구현 당시의 상태 기록이다. 최신 코드 및 검증 범위는 18~20절에 정리한다.
- 기존 운영 launchd/diagd 프로세스에 적용하거나 재시작하지 않았다.
- Windows PowerShell 5.1 및 end-to-end 인증 테스트는 여전히 미검증이다.
- Ubuntu helper 설치, sudoers 적용 및 secret provisioning은 수행하지 않았다.
- 이 코드는 기능 브랜치 상태이며 운영 설치 대상으로 간주하지 않는다.


### 추가 구현 메모
- replay 파일은 root 전용 잠금 하에 읽기·갱신하며 만료된 nonce 항목을 정리한다. replay 상태 파일은 1 MiB를 넘으면 fail-closed로 처리한다.
- 설치 스크립트는 diagd 계정에 인수 없는 helper 실행만 허용한다. secret setter는 root 소유 관리자 실행 파일로 별도 설치하며 diagd 계정에는 setter 권한을 주지 않는다.
- 구현에는 아직 인증 실패 rate limit, 다중 client credential 관리, 키 교체 자동화 및 서버 인증서 기반 전송 보호가 포함되지 않았다. 운영 투입 전 추가 검토가 필요하다.


## 18. HMAC 구현 코드 및 Ubuntu 빌드 상태 (2026-12-13)

이 절은 앞선 ASCII `0` 프로토콜 설명과 인증 설계 초안을 보완하는 현재 기능 브랜치의 구현 상태다.

### 현재 코드 경로

- TCP 클라이언트는 `DCU1 HELLO\n`을 보내고, 서버는 helper가 생성한 `DCU1 CHALLENGE <issued_at> <nonce_hex>\n`을 중계한다.
- 클라이언트는 `DCU1 AUTH windows-admin <mac_hex>\n`을 반환한다.
- helper는 root 전용 32-byte secret을 읽고 HMAC-SHA-256, 30초 challenge 유효기간, constant-time MAC 비교 및 root 소유 nonce replay 상태를 검증한다.
- diagd는 secret 파일을 직접 읽지 않고 고정 경로 helper를 인수 없이 `sudo -n`으로 실행한다.
- 기본 빌드에서는 `DCU_ENABLE_REAL_REBOOT`가 정의되지 않으며 helper의 인증 성공 결과는 `DRY-RUN`이다.
- diagd self-test는 HELLO 프레임과 포트 경계값을 검사한다.

### Ubuntu에서 확인된 결과

- 기능 브랜치 `feat/diagd-hmac-auth-reboot-helper`를 별도 신규 clone에 체크아웃했다.
- 첫 빌드에서 CMake runtime output 경로 변수 escaping 오류를 발견해 수정했다.
- diagd, reboot helper 및 launchd의 CMake 빌드가 성공했다.
- diagd protocol self-test 통과를 확인했다.
- secret 파일이 없는 상태에서 helper가 `AUTH-FAILED`와 종료 코드 2로 fail-closed 종료하는 것을 확인했다.
- 기본 helper 바이너리의 미해결 심볼 검사에서 실제 `reboot` 심볼이 없음을 확인했다.
- 설치 스크립트와 secret setter의 `bash -n`, Git diff whitespace 검사를 통과했다.

### 아직 완료되지 않은 항목

- Ubuntu helper 설치, 전용 서비스 계정 및 sudoers 권한 구성, secret provisioning은 수행하지 않았다.
- Windows PowerShell 5.1 등록 BAT 및 요청 BAT의 실제 실행은 검증하지 않았다.
- secret이 설치된 환경에서 challenge-response end-to-end, nonce 재사용·만료, 잘못된 MAC, 동시 요청 및 IP 거부 통합 테스트는 미수행이다.
- TLS/서버 인증, rate limiting, 다중 client credential, 키 교체·폐기 자동화는 구현되지 않았다.
- 현재 설치 스크립트의 sudoers 원자적 설치/복구와 secret setter의 입력 길이 초과 거부를 추가 점검해야 한다.
- 운영 launchd/diagd, systemd, sudoers, secret 파일 및 실제 재부팅 상태는 변경하지 않았다.

이 구현은 빌드와 제한된 fail-closed 확인까지 완료된 기능 브랜치 초안이다. 운영 설치 또는 실제 재부팅 준비 완료로 간주하지 않는다.


### 후속 스크립트 점검 반영

- 설치 스크립트는 서비스 계정명 검증 및 root 계정 거부를 수행한다.
- sudoers 규칙은 임시 파일에 기록하고 `visudo -cf`로 검증한 뒤 원자적으로 설치한다. 기존 파일 내용이 다르면 자동 덮어쓰기를 거부한다.
- secret setter는 입력이 정확히 32-byte이고 EOF로 끝나는지 확인한다.
- 위 변경은 Ubuntu에서 셸 문법 검사와 코드 diff 검사를 통과했다. 실제 root 설치·secret provisioning은 아직 수행하지 않았다.


## 19. Replay DB 원자적 갱신 및 helper timeout 요구사항 (2026-12-13)

- replay DB는 안정된 별도 lock file을 대상으로 flock(LOCK_EX)를 수행해 동시 요청을 직렬화한다. DB 파일 자체를 잠금 대상으로 사용하면 atomic rename 이후 서로 다른 inode를 잠그는 경쟁이 생길 수 있으므로 사용하지 않는다.
- 기존 DB는 root 소유 regular file, 제한된 mode, 1 MiB 이하인지 검사한다. 모든 행은 정확한 decimal timestamp, 공백, 64자리 lowercase hex nonce, LF 형식이어야 한다. malformed/truncated 행, 미래 timestamp, 비정규 파일, 소유자·권한 오류는 모두 fail-closed 처리한다.
- 만료된 정상 nonce만 제거한다. 새 DB는 같은 root 전용 디렉터리에 O_EXCL|O_NOFOLLOW 임시 파일로 생성하고 mode 0600, fsync(file), renameat, fsync(directory) 순서로 원자 교체한다. stable lock은 교체 전후 동일 inode로 유지한다.
- diagd의 socket/pipe line read는 monotonic deadline을 사용해 byte trickle로 타임아웃을 무력화할 수 없게 한다. helper 응답 대기 및 child 종료 대기는 유한 시간으로 제한한다.
- helper가 시간 내 종료하지 않으면 해당 helper child에만 SIGKILL을 보내고 bounded waitpid(WNOHANG)로 회수를 시도한다. 아직 회수되지 않은 child는 pending으로 추적하고, 종료가 확인될 때까지 새 helper 요청을 거부하며 listener loop에서 주기적으로 회수한다. helper 결과 문자열뿐 아니라 child exit status가 0인지 확인한 후에만 DRY-RUN 또는 REBOOTING 응답을 전달한다.
- 위 보강 코드는 기능 브랜치에 반영되었으나 현재 Ubuntu 빌드/런타임 검증 전이다. 실제 운영 설치, secret provisioning, sudoers 변경 및 실제 reboot는 수행하지 않았다.


## 20. Current authoritative protocol and hardening status (2026-12-13)

### Active request flow

- The active client protocol is DCU1 line-framed challenge-response: client sends `DCU1 HELLO`, helper emits `DCU1 CHALLENGE <issued_at> <nonce_hex>`, and client returns `DCU1 AUTH <client_id> <mac_hex>`.
- HMAC-SHA-256 covers the protocol version, fixed client ID, helper-issued timestamp, 256-bit nonce and fixed `reboot` action. MAC comparison is constant-time; challenge age is limited to 30 seconds.
- `DIAGD_ALLOWED_CLIENT` is an additional single-IPv4 allow-list, not a substitute for HMAC. Unset allow-list defaults to loopback-only.
- diagd does not read the root secret. It invokes only the fixed helper path with no arguments through non-interactive sudo. The helper validates root-owned secret and replay-state files.
- Default helper builds omit `DCU_ENABLE_REAL_REBOOT`; successful authentication returns `DRY-RUN`. Real reboot remains compile-time gated and is not enabled in the current branch.

### Replay state and child lifecycle hardening

- Replay records are strictly parsed. Malformed/truncated rows, future timestamps, oversized state, symlinks, non-regular files and owner/mode violations fail closed.
- A separate stable lock file serializes updates. The replay DB is rewritten to a same-directory exclusive temporary file, fsynced, atomically renamed, and followed by directory fsync.
- Socket and helper-pipe line reads use monotonic deadlines and bounded frame sizes.
- Helper completion is checked with bounded `waitpid(WNOHANG)` polling. On timeout/error, only that helper child is sent SIGKILL; cleanup itself does not block indefinitely. If it has not yet been reaped, the pending child is tracked and new helper requests are refused until it exits; the listener loop periodically reaps it.
- A success response is forwarded only if the helper returns an allowed result and exits with status zero.

### Verification boundary

- Earlier revisions of this feature branch passed Ubuntu CMake builds, launchd build, protocol self-test, shell syntax checks and the missing-secret fail-closed helper check. Those results do not prove the latest replay-store and child-lifecycle changes compile or run.
- Latest source changes have not yet been built or runtime-tested because the approved Windows-to-Ubuntu SSH paths currently time out. The Windows Local Commander itself is online.
- Windows BAT CMD entry, missing-credential fail-closed and cancellation paths were previously checked. PowerShell 5.1 DPAPI unprotect, authenticated network exchange, malformed replay DB, duplicate nonce, concurrent replay updates and helper timeout runtime tests remain outstanding.
- Helper installation, sudoers modification, secret provisioning, production service replacement and actual reboot were not performed. The existing Ubuntu service remains outside this feature branch and must not be modified as part of build verification.

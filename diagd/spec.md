# diagd Specification

> 문서 기준: main 브랜치의 diagd/src/main.c, diagd/src/reboot_helper.c, diagd/CMakeLists.txt, systemd/dcu-launchd.service
> 현재 네트워크 규약: DCU1 line-framed HMAC-SHA-256 challenge-response
> 과거 ASCII 0 단일 바이트 프로토콜 및 이전 인증 구현은 현재 기준이 아니다.
> 마지막 기준 정리: 2026-12-16

## 1. 목적

diagd는 DCU라는 소형 임베디드 Linux 시스템의 동작을 Ubuntu 환경에서 모사하기 위한 시스템 데몬이다. 외부 관리 장치(초기 개발·검증 클라이언트는 Windows PC)에서 Ethernet LAN을 통해 명령을 수신하고 명령에 대응하는 시스템 수준 동작을 수행한다. 현재 핵심 동작은 TCP 연결에서 DCU1 challenge-response 인증을 완료한 관리 클라이언트의 reboot 요청을 처리하는 것이다. 인증과 replay 검증은 root 전용 helper가 수행하며, 실제 시스템 재부팅 syscall도 helper의 명시적 빌드 경로에서만 수행한다. diagd 자체가 reboot syscall을 직접 호출하지 않는다.

diagd는 GUI 없이 동작하며 launchd의 관리 대상 프로세스로 실행된다. launchd는 diagd의 생명주기를 감독하고, diagd는 외부 통신과 명령 처리를 담당한다.

## 2. 책임 경계

- **systemd:** 저장소의 systemd/dcu-launchd.service를 통해 Ubuntu 부팅 시 launchd를 시작하고 launchd 데몬의 생명주기를 감독한다. 운영 호스트의 설치·활성화·drop-in 적용 여부는 별도 확인한다.
- **launchd:** 정적 레지스트리에 등록된 diagd 실행 파일을 시작하고 100ms 주기로 실행 상태 및 중복 실행을 감시·복구한다.
- **diagd:** 외부 클라이언트 통신, 명령 수신 및 검증, 명령에 대응하는 시스템 수준 동작 요청, 결과 및 진단 로그 기록을 담당한다.
- **외부 관리 클라이언트:** Windows BAT가 DPAPI로 보호된 자격 증명을 이용해 DCU1 challenge-response를 수행하고 서버 응답을 확인한다.

diagd는 launchd의 프로세스 감시 기능을 대체하지 않는다. 인증된 reboot 요청의 대상은 diagd 프로세스가 아니라 Ubuntu 시스템 전체다.

## 3. 현재 구현 범위

- Linux용 C11 실행 파일
- GUI 없이 포그라운드에서 실행
- SIGTERM 및 SIGINT를 받아 정상 종료
- launchd가 실행 파일을 감시하고 중복 실행을 복구
- launchd와 동일한 출력 디렉터리에 실행 파일 배치
- TCP IPv4 서버 및 DCU1 line-framed challenge-response 요청 처리
- DCU1 HELLO / DCU1 CHALLENGE / DCU1 AUTH 프레임 처리
- DIAGD_ALLOWED_CLIENT에 지정된 단일 IPv4 주소 allow-list (미설정 시 loopback만 허용)
- 고정 helper 경로 /usr/libexec/dcu-diagd-reboot-helper를 비대화형 sudo로 실행하고 helper의 challenge/result를 중계
- diagd는 root 전용 HMAC secret을 직접 읽거나 reboot syscall을 직접 호출하지 않음
- SIGTERM/SIGINT 정상 종료 및 프로토콜 self-test 지원
- helper의 HMAC-SHA-256 인증, challenge 만료, constant-time MAC 비교, nonce replay 방지
- helper의 실제 reboot syscall은 별도 CMake 옵션으로 컴파일 제어되며 기본값은 OFF

> **문서 적용 범위:** 아래 4~16절은 초기 제안 및 과거 구현 단계의 설계·검증 이력이다. 이 구간의 ASCII 단일 바이트 프로토콜, IP-only 인증, diagd 직접 reboot syscall, DIAGD_DRY_RUN 설명 및 이전 권한 모델은 현재 main의 동작 규격이 아니다. 현재 구현 기준은 23절이며, 과거 이력은 변경 경과를 보존하기 위해 남겨 둔다.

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

위 흐름은 설계 목표이며 현재 소스에 구현된 동작이 아니다.

## 5. 통신 및 메시지 설계 초안

아래 항목은 현재 논의 중인 설계안이며 확정된 프로토콜이 아니다.

- **네트워크 범위:** 초기에는 Windows 관리 클라이언트와 Ubuntu가 동일한 로컬 네트워크에 있는 환경을 대상으로 한다.
- **전송 방식:** Ethernet 네트워크 위의 TCP/IP 통신을 사용한다. Ethernet 프레임을 직접 파싱하는 raw Ethernet 방식이 아니라 일반적인 TCP 소켓을 사용한다.
- **초기 명령 형식:** 첫 기능은 JSON 대신 TCP 연결에서 ASCII 문자 `0` 한 바이트를 수신하는 단순 프로토콜로 시작한다. 수신한 값이 정확히 `0`일 때만 재부팅 요청으로 해석하며, 그 외 데이터는 거부한다.
- **요청 식별:** 초기 단일 바이트 명령에는 별도 요청 ID가 없다. 추후 여러 명령과 응답을 지원할 때 요청 ID를 포함하는 메시지 형식으로 확장한다.
- **응답:** 요청 ID, 성공·실패 상태, 결과 코드 및 필요한 결과 정보를 반환하는 형태를 검토한다.
- **기본 포트:** TCP 47000이며 `DIAGD_PORT` 환경변수로 변경할 수 있다.
- **바인딩 주소:** 기본값은 `0.0.0.0`이며 `DIAGD_BIND_ADDRESS`로 변경할 수 있다.
- **클라이언트 허용:** `DIAGD_ALLOWED_CLIENT`에 관리 클라이언트의 IPv4 주소를 지정한다. 미설정 시 안전 기본값으로 loopback 주소만 허용하고 데몬은 계속 실행한다. 현재 구현은 단일 IP allow-list이며 암호학적 인증이나 전송 암호화를 제공하지 않는다.
- **명령 프레이밍:** 클라이언트는 1바이트 명령 전송 후 TCP write half-close(`shutdown(SHUT_WR)`)를 수행해야 한다. 서버는 EOF까지 읽어 정확히 한 바이트인지 검증한다. 수신 타임아웃은 3초다.

초기 프로토타입은 명령 `0`을 통한 시스템 전체 재부팅 동작을 검증하는 데 초점을 둔다. 명령을 받을 네트워크 인터페이스와 클라이언트 접근 정책은 구현 시 명확히 설정하며, 의도하지 않은 외부 접근을 방치하지 않는다.

## 6. 인증 및 권한 모델 초안

- 현재 프로토타입은 `DIAGD_ALLOWED_CLIENT`의 IPv4 주소 비교로 단일 관리 클라이언트를 제한한다. 이는 초기 LAN 기능 검증용 접근 제어이며 강한 클라이언트 인증으로 간주하지 않는다.
- 운영 환경 적용 전에는 상호 인증 또는 메시지 인증 등 암호학적 인증과 전송 구간 보호를 추가로 설계해야 한다.
- 인증 정보는 소스 코드나 공개 저장소에 직접 포함하지 않는다.
- 인증 실패, 잘못된 요청 및 허용되지 않은 명령은 거부하고 감사 가능한 이벤트로 기록한다.
- 명령은 허용 목록 기반으로 제한한다. 임의의 셸 명령이나 임의 실행 파일 경로를 전달받아 실행하는 인터페이스는 제공하지 않는다.
- 시스템 권한이 필요한 작업은 일반 네트워크 처리 권한과 분리한다. 필요한 최소 권한만 별도 실행 경로에 부여하는 방식을 검토한다.
- 인증 방식, 자격 증명 저장·교체 절차, 암호화, 권한 분리 및 접근 제어 세부사항은 구현 전에 확정한다.

## 7. 초기 명령 체계 초안

초기 기능은 작게 시작하되 명령 체계는 향후 확장할 수 있도록 설계한다.

| 명령 | 목적 | 초기 범위 제안 |
|---|---|---|
| `ping` | diagd의 응답 여부 확인 | 초기 필수 |
| `status` | 시스템 및 데몬 상태 조회 | 초기 필수 |
| `reboot` | Ubuntu 시스템 재부팅 요청 | 핵심 목표 기능 |
| `shutdown` | 시스템 종료 | 후속 논의 |
| `restart_service` | 지정된 서비스 재시작 | 후속 논의 |

초기 구현의 첫 명령은 ASCII `0`이며 Ubuntu 재부팅을 요청한다. 이는 명령 코드와 동작을 연결하는 최소 프로토타입이다. `ping`, `status` 등 나머지 명령과 확장 가능한 명령 체계는 후속 단계에서 추가한다.

## 8. 위험 작업 및 재부팅 안전성

재부팅은 시스템 전체에 영향을 주는 작업이므로 다음 보호 조건을 설계·구현해야 한다.

- ASCII `0`은 DCU 임베디드 Linux의 시스템 리셋을 모사하며, diagd 프로세스 재시작이 아닌 Ubuntu 운영체제 전체 재부팅을 수행한다.
- 명령은 정확히 정의된 한 바이트 값만 허용하고, 그 외 데이터는 거부한다.
- 재부팅은 Linux `reboot(RB_AUTOBOOT)` syscall을 호출한다. 호출 프로세스에는 `CAP_SYS_BOOT` 등 시스템 재부팅 권한이 필요하며 권한이 없으면 오류를 기록한다.
- 현재는 별도 권한 helper가 구현되지 않았다. launchd/diagd 실행 계정에 재부팅 권한을 부여하는 방식은 후속 운영 설계에서 결정해야 한다.
- 요청 ID 또는 별도 중복 방지 수단으로 재전송에 따른 중복 실행을 방지한다.
- 요청 수신, 인증 결과, 승인·거부 및 작업 결과를 기록한다.
- 실제 재부팅 테스트는 별도의 명시적 승인과 안전한 테스트 조건을 확보한 뒤 수행한다.

임의 셸 명령 실행은 설계 범위에 포함하지 않는다. 초기 기능은 명시된 단일 명령 `0`과 전체 시스템 재부팅 동작으로 한정한다.

## 9. 로깅 및 진단

향후 다음 이벤트를 기록하는 방안을 검토한다.

- 데몬 시작 및 정상 종료
- 클라이언트 연결 처리 및 허용 목록 거부
- 명령 수신·파싱 성공 및 실패
- 재부팅 명령 수락, dry-run 처리 및 syscall 실패
- 데몬 시작 및 정상 종료

로그에는 비밀번호, 개인키, 토큰 등 인증 비밀값을 기록하지 않는다. 공개 저장소의 로그와 문서에는 실제 IP, 계정명, 호스트명 및 개인 환경 식별 정보를 구체적으로 남기지 않는다.

## 9.1 초기 TCP 명령 프로토콜

첫 번째 네트워크 기능은 Ethernet 기반 LAN에서 TCP/IP 소켓으로 명령을 받는 최소 기능으로 구현한다.

- Windows 관리 클라이언트가 Ubuntu의 diagd TCP 서버에 연결한다.
- 클라이언트는 ASCII 문자 `0`에 해당하는 1바이트를 전송한 뒤 송신 방향을 종료한다(`shutdown(SHUT_WR)`).
- diagd는 원격 IPv4 주소가 `DIAGD_ALLOWED_CLIENT`와 일치하는지 확인하고, EOF까지 수신한 데이터가 정확히 한 바이트 `0`인지 검사한다.
- 현재 IP allow-list는 인증을 대체하는 강한 보안 수단이 아니다. 실제 운영 환경에서는 별도 인증·암호화가 필요하다.
- 검증을 통과하면 Ubuntu 시스템 전체에 대해 `reboot(RB_AUTOBOOT)` syscall을 호출한다. 호출 권한이 없으면 오류를 로그로 남긴다.
- 그 외 바이트, 빈 요청, 잘못된 형식 또는 허용되지 않은 클라이언트의 요청은 거부한다.
- 재부팅 요청이 접수되면 가능한 범위에서 결과를 기록하고 연결을 정리한다. 재부팅이 시작된 뒤에는 연결이 끊길 수 있으므로 클라이언트는 연결 종료만으로 재부팅 성공을 단정하지 않는다.

여기서 Ethernet 통신은 Ethernet 링크 위의 일반 TCP/IP 통신을 뜻한다. Ethernet 프레임을 직접 읽는 raw socket 프로토콜은 사용하지 않는다.

초기 프로토콜은 단일 명령을 위한 최소 규약이다. 기본 TCP 포트는 47000, 기본 바인딩 주소는 `0.0.0.0`이다. 서버 시작 시 `DIAGD_ALLOWED_CLIENT`를 설정하면 해당 IPv4 클라이언트만 허용하며, 미설정 시 loopback만 허용한다. 허용 목록에 없는 IPv4 클라이언트는 명령 처리 전에 거부한다. 이 IP 기반 제한은 위조 가능성이 있으므로 운영 환경에 필요한 최종 인증으로 간주하지 않는다.

## 10. 실행 및 빌드

diagd는 launchd와 같은 디렉터리에 실행 파일을 생성한다. launchd는 자신의 실행 파일 위치를 기준으로 sibling executable인 diagd를 찾는다.

    cmake -S diagd -B diagd/build
    cmake --build diagd/build

빌드 결과는 `launchd/build/diagd`이며 launchd 실행 파일은 `launchd/build/launchd`에 둔다.

## 11. 설계 및 구현 원칙

- 초기 버전은 launchd에 의해 감독되는 포그라운드 프로세스다.
- 자체 데몬화하지 않는다.
- SIGTERM 및 SIGINT를 정상 처리한다.
- 네트워크 요청은 클라이언트 IP allow-list 및 입력 검증을 통과하기 전까지 시스템 작업을 실행하지 않는다.
- `DIAGD_DRY_RUN=1`이면 명령 수신·검증·응답 경로만 실행하고 재부팅 syscall은 호출하지 않는다.
- `DIAGD_BIND_ADDRESS`, `DIAGD_PORT`, `DIAGD_ALLOWED_CLIENT` 환경변수로 수신 인터페이스·포트·허용 클라이언트를 설정한다.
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

명령 `0`은 단순한 diagd 프로세스 재시작이나 launchd의 자식 프로세스 복구를 의미하지 않는다. DCU 임베디드 Linux 시스템에서 리셋 명령을 수신했을 때의 동작을 모사하기 위해 Ubuntu 운영체제 전체를 재부팅하는 기능이다.

- 재부팅 대상은 Ubuntu 시스템 전체다.
- diagd는 정확히 ASCII `0` 한 바이트로 정의된 명령을 수신하고 파싱한 경우 시스템 재부팅을 요청한다.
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
2. ASCII `0` 1바이트 전송
3. 송신 방향 half-close
4. 응답 수신(`REBOOTING`, `DRY-RUN`, `INVALID`, `REJECTED`)

실제 재부팅을 수행하려면 diagd 프로세스에 Linux 시스템 재부팅 권한이 있어야 한다. 현재 구현은 권한 helper를 포함하지 않으며, 권한이 없는 경우 syscall 실패를 로그로 남긴다. 실제 재부팅은 아직 실행 검증하지 않았다.


## 14. 인증된 원격 재부팅 및 최소 권한 운영 계획

현재 ASCII 단일 바이트 프로토콜과 IP allow-list는 개발용 프로토타입으로 한정한다. IP 주소 일치나 폐쇄 네트워크라는 사실만으로 재부팅 요청을 인증하지 않는다.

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

구현 순서:
1. 별도 작업 clone에서 인증 프레이밍과 HMAC 검증을 구현한다.
2. Windows BAT를 challenge-response 규약에 맞춰 함께 변경한다.
3. nonce 만료·재사용, 잘못된 MAC, IP 거부, 비밀 파일 권한, helper 부재 및 권한 거부 테스트를 추가한다.
4. 제한된 helper/service 및 설치·검증·복구 스크립트를 구현한다. 설치와 실제 운영 활성화는 분리한다.
5. Ubuntu에서 빌드와 DRY-RUN 통합 검증을 마친다.
6. 개발용 장비에서 별도 승인된 실제 재부팅 시험을 진행한다.

현 상태에서는 위 항목이 설계 계획이며 구현 완료가 아니다. 기존 TCP ASCII '0' 프로토콜, IP allow-list 및 DRY-RUN 실행 상태를 인증된 운영 구성으로 간주하지 않는다.


## 15. 실제 재부팅 비활성화 기본값 및 검증

- `diagd/src/main.c`는 기본 실행을 DRY-RUN으로 변경했다. `DIAGD_DRY_RUN` 미설정 또는 `1`이면 재부팅 syscall을 호출하지 않는다.
- `DIAGD_DRY_RUN=0`은 빌드 시 `DIAGD_ENABLE_REAL_REBOOT`가 명시적으로 정의되지 않은 경우 서버 시작 단계에서 거부한다. 현재 CMake 구성은 해당 매크로를 정의하지 않으므로 기본 빌드에서는 실제 재부팅 경로가 비활성화된다.
- Windows/Ubuntu 인증 프로토콜과 제한된 권한 helper는 아직 구현되지 않았다. 이 변경은 실제 재부팅 활성화가 아니라 인증·권한 설계가 완료되기 전 우발적인 재부팅을 차단하는 fail-closed 조치다.
- 별도 Ubuntu 작업 clone에서 CMake 빌드와 `--self-test`를 통과했다. `DIAGD_DRY_RUN=0` 실행이 실제 재부팅 모드 비활성화 메시지로 거부되는 것을 확인했다.
- 운영 중인 launchd/diagd 프로세스와 기존 작업 clone은 변경하지 않았다. 실제 재부팅은 실행하지 않았다.


## 9.3 단순 LAN 단일 클라이언트 방식 (별도 실험 브랜치)

이 절은 `feat/simple-lan-ip-reboot` 브랜치의 단순 LAN 실험 구성을 설명한다. 기존 HMAC 인증 브랜치와 main의 기본 fail-closed 동작은 변경하지 않는다.

- Windows BAT에서 Ubuntu의 IPv4 주소와 TCP 포트를 입력한다. 프로토콜은 ASCII `0` 1바이트 전송 후 TCP 송신 방향 half-close이며 기본 포트는 47000이다.
- Ubuntu의 `DIAGD_ALLOWED_CLIENT`에는 공유기에서 DHCP 예약한 Windows 관리 PC의 IPv4 주소를 지정한다. 현재 개발 설정에서 가정하는 주소는 공개 저장소에 기록하지 않는다.
- Ubuntu 측 `DIAGD_BIND_ADDRESS`는 LAN 연결을 받도록 `0.0.0.0`으로 설정한다. 방화벽은 TCP 47000을 해당 Windows 클라이언트에 한정해 허용하는 것이 권장된다.
- IP allow-list는 동일 LAN에서의 단순 접근 제한일 뿐 암호학적 인증이 아니며 IP 위조 및 같은 LAN의 다른 공격자에 대한 강한 방어를 제공하지 않는다. 신뢰할 수 있는 사설망에서만 사용한다.
- 기본 빌드는 실제 재부팅 경로를 컴파일하지 않는다. `DIAGD_ENABLE_REAL_REBOOT=ON`으로 명시적으로 빌드하고, 실행 시 `DIAGD_DRY_RUN=0`을 지정해야 실제 syscall 경로가 활성화된다.
- 실제 reboot syscall을 수행하는 프로세스에는 Linux `CAP_SYS_BOOT` 권한이 필요하다. daemon 전체를 root로 실행하는 대신, 검토된 실행 파일에 필요한 capability만 부여하는 방식을 사용한다. capability 부여·운영 서비스 환경 변경은 별도 승인 후 수행한다.
- 실제 재부팅 전에 기본 빌드의 dry-run, 허용 IP/비허용 IP, 잘못된 payload, capability 없는 실행 거부 및 응답 처리를 검증한다. 실제 시스템 재부팅은 별도의 명시적 승인 후 시험한다.

이 브랜치의 BAT는 공개 저장소 개인정보 규칙에 따라 실제 LAN 주소를 포함하지 않는다. 실행 시 Ubuntu 주소를 입력하고, Ubuntu daemon의 환경변수에는 사용자가 예약한 Windows 클라이언트 주소를 로컬 설정으로 지정한다.

### 실험 브랜치 빌드 결과

- Windows Local Commander → SSH → Ubuntu에서 새 별도 clone을 생성해 작업했다. 기존 작업 clone과 운영 서비스는 건드리지 않았다.
- 기본 설정(`DIAGD_ENABLE_REAL_REBOOT=OFF`)으로 CMake 빌드에 성공했고 parser self-test가 통과했다.
- 명시적 옵션(`DIAGD_ENABLE_REAL_REBOOT=ON`)으로도 CMake 빌드에 성공했고 parser self-test가 통과했다.
- 두 빌드 모두 컴파일만 수행했다. 실제 재부팅 요청, capability 부여, launchd 운영 환경 변경은 하지 않았다.
- TCP dry-run 통합 검증은 Local Commander의 실행 승인 상태가 완료되지 않아 아직 실행하지 않았다.

### TCP DRY-RUN 통합 테스트 결과

- 기존 Ubuntu 서비스가 TCP 47000을 이미 점유하고 있음을 확인했다. 해당 프로세스는 중단하거나 변경하지 않았다.
- 실험 브랜치에서 빌드한 diagd를 별도 TCP 47002, loopback bind로 임시 실행해 충돌 없이 검증했다.
- 정확한 ASCII `0` 요청은 `DRY-RUN` 응답을 반환했고 로그에서 reboot syscall을 생략했음을 확인했다.
- 추가 바이트가 포함된 `01` 요청은 `INVALID` 응답을 반환했다.
- 테스트용 임시 프로세스는 정상 종료했다. 실제 재부팅, 운영 서비스 변경, capability 부여는 수행하지 않았다.


## 실제 시스템 재부팅 시험 결과 (2026-12-13)

별도 실험 브랜치 `feat/simple-lan-ip-reboot`의 격리 clone에서 실제 Ubuntu 전체 재부팅을 수행했다.

- CMake `DIAGD_ENABLE_REAL_REBOOT=ON` 구성 빌드 및 `--self-test` 통과를 확인했다.
- 기존 47000 listener는 시험 준비 중 유지하고, 별도 포트 47002에서 시험 daemon을 실행했다. 단일 Windows 관리 클라이언트 IPv4 allow-list를 적용했다.
- 시험용 실행 파일에만 `CAP_SYS_BOOT` file capability를 임시 적용하고, 일반 사용자 권한으로 실행되는 프로세스의 effective capability를 확인했다.
- Windows에서 ASCII `0` 1바이트 전송 및 TCP 송신 half-close 후 `REBOOTING` 응답을 수신했다.
- 이후 SSH 재접속과 갱신된 Ubuntu 부팅 시각을 확인해 실제 전체 시스템 재부팅을 검증했다.
- 시험 후 시험용 실행 파일의 `CAP_SYS_BOOT` file capability를 제거했다. sudoers, systemd, 방화벽 및 기존 운영 설정은 변경하지 않았다.
- 재부팅 후 launchd와 diagd는 자동 실행되지 않았다. 부팅 자동 시작은 별도 systemd 연동/운영 구성 과제로 남아 있다.
- Windows 전송은 BAT 자체가 아니라 동일한 TCP 1바이트 및 half-close 규약을 사용하는 PowerShell TCP 클라이언트로 수행했다. BAT 자체의 대화형 실행 검증은 별도다.
- 이 시험은 실험 브랜치의 단순 IP allow-list 방식을 검증한 것이며 강한 클라이언트 인증이나 전송 암호화를 검증한 것은 아니다.


## 16. 실제 원격 재부팅 시험 및 현재 main 기준 (2026-12-13)

이 절은 앞선 설계 초안 및 당시 미검증 상태를 현재 결과로 갱신한다. 실제 재부팅은 개발용 Ubuntu의 별도 실험 clone과 격리된 시험 프로세스에서 성공적으로 검증했다. 운영 환경 설치 또는 상시 서비스 활성화가 완료된 것은 아니다.

### 실제 시험 절차

- `DIAGD_ENABLE_REAL_REBOOT=ON`으로 명시적 구성·빌드를 수행하고 parser self-test 통과를 확인했다. CMake 기본값은 OFF이며 기본 빌드는 실제 reboot 경로를 컴파일하지 않는다.
- 기존 TCP 기본 포트 listener가 사용 중임을 확인해 시험 전 수동 종료·재설정하지 않았다. 실제 시험은 격리된 diagd 프로세스를 별도 TCP 포트에서 실행해 진행했다.
- 단일 Windows 관리 클라이언트 IPv4 allow-list를 설정하고, 시험용 실행 파일에만 임시 `CAP_SYS_BOOT` file capability를 부여했다. daemon은 root가 아닌 일반 사용자로 실행했다.
- Windows TCP 클라이언트가 ASCII `0` 한 바이트를 보낸 뒤 송신 half-close를 수행했다. 서버는 `REBOOTING` 응답을 반환했다.
- 이후 SSH 재접속 성공 및 갱신된 Ubuntu 부팅 시각을 확인해 실제 전체 시스템 재부팅을 검증했다.
- 시험 후 시험 바이너리의 `CAP_SYS_BOOT`을 제거하고 capability가 남지 않은 것을 확인했다.
- sudoers, systemd, 방화벽 및 기존 운영 서비스 설정은 변경하지 않았다.

### 검증 결과의 정확한 범위

- **실제 Ubuntu 시스템 재부팅:** 성공 확인.
- **TCP DRY-RUN:** 정확한 ASCII `0` 요청에 `DRY-RUN`, 잘못된 `01` 요청에 `INVALID` 반환 확인.
- **실제 재부팅 응답:** `REBOOTING` 수신 후 SSH 복구 및 새 부팅 시각 확인.
- **Windows BAT:** 실제 재부팅 요청은 BAT가 아니라 동일 wire protocol을 구현한 PowerShell TCP 클라이언트로 수행했다. BAT 자체 대화형 실행은 별도 검증 대상이다.
- **자동 기동:** 재부팅 후 launchd/diagd가 자동으로 다시 실행되지 않았다. systemd 부팅 연동은 미완료다.
- **보안:** 단일 IP allow-list는 암호학적 클라이언트 인증이나 전송 암호화를 제공하지 않는다. 운영용 인증·권한 분리는 별도 작업이다.

### main 반영

이 구현과 검증 결과는 PR #1을 통해 main에 병합됐다. 병합 커밋은 `10d146fea86b3eaac7895a442721e2aaaf272f3a`이다. 기본 CMake 설정의 실제 재부팅 비활성화는 유지한다.


## 기본 CMake 구성의 실제 재부팅 코드 경로 활성화

- `DIAGD_ENABLE_REAL_REBOOT` CMake 옵션의 기본값을 `OFF`에서 `ON`으로 변경한다. 따라서 별도 `-DDIAGD_ENABLE_REAL_REBOOT=ON` 인수를 주지 않은 일반 CMake 구성에서도 Linux reboot syscall 코드 경로가 컴파일된다.
- 이 변경은 컴파일 경로 활성화이며, 실행 시 실제 재부팅을 자동 허용한다는 뜻은 아니다. `diagd/src/main.c`의 fail-closed 런타임 기본값은 계속 `DIAGD_DRY_RUN=1`과 동일하게 DRY-RUN이다.
- 실제 syscall 실행은 실행 환경에서 명시적으로 `DIAGD_DRY_RUN=0`을 설정해야 하며, 프로세스에는 OS가 요구하는 재부팅 권한이 별도로 있어야 한다. 권한이 없으면 syscall은 실패한다.
- 현재 프로토콜은 단일 IP allow-list만 사용하고 암호학적 인증·전송 암호화가 없다. 기본 빌드에 syscall 코드가 포함되는 만큼, daemon을 LAN에 노출하거나 DRY-RUN을 해제하기 전에 인증 및 최소 권한 경계를 별도로 검토해야 한다.


## 기본 CMake ON 빌드 및 Ubuntu 재부팅 재검증 (2026-12-13)

- GitHub main의 기본 CMake 설정을 별도 옵션 override 없이 Ubuntu에서 구성·빌드했다. `DIAGD_ENABLE_REAL_REBOOT:BOOL=ON`을 CMakeCache에서 확인했고 `diagd --self-test`가 통과했다.
- 기존 실험 clone에는 실행 가능한 diagd 바이너리가 없어 삭제하지 않았다. 신규 main clone의 격리 바이너리만 별도 TCP 포트 47002에서 시험했다.
- 시험 시 `DIAGD_DRY_RUN=0`과 단일 관리 클라이언트 allow-list를 설정하고, 시험 바이너리에만 `CAP_SYS_BOOT`을 임시 부여했다. daemon은 일반 사용자 권한으로 실행했다.
- Windows PowerShell TCP 클라이언트가 ASCII `0`을 보내고 송신 half-close를 수행했다. `REBOOTING` 응답, SSH 재접속, 새 커널 boot ID 및 부팅 시각으로 실제 Ubuntu 전체 재부팅을 확인했다.
- 재부팅 후 시험 바이너리의 임시 capability를 제거했으며 시험 프로세스와 TCP 47002 listener가 남아 있지 않음을 확인했다.
- Windows BAT 자체 대화형 실행, 부팅 후 launchd/diagd 자동 기동, 암호학적 인증 및 전송 암호화는 이번 시험에서 검증하지 않았다.
- 운영 launchd/systemd, sudoers 및 방화벽 설정은 변경하지 않았다. 이 시험은 개발용 격리 바이너리의 기능 검증이며 운영 배포 승인을 의미하지 않는다.

---

## HMAC 인증 구현 및 hardening 이력

## 17. 확정된 인증 프로토콜 및 최소 권한 경계 설계 (2026-12-13)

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

## 18. HMAC helper 최초 구현 이력 (2026-12-13; superseded by sections 19-21)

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


## 19. HMAC 구현 코드 및 Ubuntu 빌드 상태 (2026-12-13)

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


## 20. Replay DB 원자적 갱신 및 helper timeout 요구사항 (2026-12-13)

- replay DB는 안정된 별도 lock file을 대상으로 flock(LOCK_EX)를 수행해 동시 요청을 직렬화한다. DB 파일 자체를 잠금 대상으로 사용하면 atomic rename 이후 서로 다른 inode를 잠그는 경쟁이 생길 수 있으므로 사용하지 않는다.
- 기존 DB는 root 소유 regular file, 제한된 mode, 1 MiB 이하인지 검사한다. 모든 행은 정확한 decimal timestamp, 공백, 64자리 lowercase hex nonce, LF 형식이어야 한다. malformed/truncated 행, 미래 timestamp, 비정규 파일, 소유자·권한 오류는 모두 fail-closed 처리한다.
- 만료된 정상 nonce만 제거한다. 새 DB는 같은 root 전용 디렉터리에 O_EXCL|O_NOFOLLOW 임시 파일로 생성하고 mode 0600, fsync(file), renameat, fsync(directory) 순서로 원자 교체한다. stable lock은 교체 전후 동일 inode로 유지한다.
- diagd의 socket/pipe line read는 monotonic deadline을 사용해 byte trickle로 타임아웃을 무력화할 수 없게 한다. helper 응답 대기 및 child 종료 대기는 유한 시간으로 제한한다.
- helper가 시간 내 종료하지 않으면 해당 helper child에만 SIGKILL을 보내고 bounded waitpid(WNOHANG)로 회수를 시도한다. 아직 회수되지 않은 child는 pending으로 추적하고, 종료가 확인될 때까지 새 helper 요청을 거부하며 listener loop에서 주기적으로 회수한다. helper 결과 문자열뿐 아니라 child exit status가 0인지 확인한 후에만 DRY-RUN 또는 REBOOTING 응답을 전달한다.
- 위 보강 코드는 기능 브랜치에 반영되었으나 현재 Ubuntu 빌드/런타임 검증 전이다. 실제 운영 설치, secret provisioning, sudoers 변경 및 실제 reboot는 수행하지 않았다.


## 21. Current authoritative protocol and hardening status (2026-12-13)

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


## 22. resetreason 일회성 소비 및 메모리 적재 정책 (2026-12-14)

### 목적과 수명

- resetreason 파일은 직전 DCU 관리 reboot 결과를 다음 diagd 프로세스 시작에 전달하기 위한 일회성 marker다.
- diagd 프로세스는 시작 시 marker를 한 번 읽고, 유효한 값을 전역 메모리 reset_reason에 보관한다.
- **파일은 시작 시 소비하고, 이후 해당 diagd 프로세스의 진단 응답은 메모리 값만 사용한다.** 파일을 조회 요청마다 다시 읽지 않는다.
- 메모리 값의 수명은 해당 diagd 프로세스의 수명과 같다. diagd가 재시작되면 새 프로세스는 남아 있는 새 marker를 소비하거나, marker가 없으면 0으로 초기화한다.

### 시작 시 처리 순서

1. main()은 네트워크 listener 초기화보다 먼저 load_reset_reason()을 호출한다.
2. marker 경로는 /var/lib/dcu-resetreason/resetreason이다. 파일을 O_NOFOLLOW로 열고 root 소유 regular file, group/other 쓰기 금지, 정확히 2바이트인지 검사한다.
3. 내용이 정확히 0 + LF 또는 1 + LF이면 해당 값을 메모리 reset_reason에 저장한다.
4. 유효한 값을 메모리에 적재한 뒤 unlink()로 marker 파일을 삭제한다. 삭제 실패 시 메모리 값은 유지하고 오류를 기록한다.
5. 파일이 없으면 reset_reason=0으로 초기화한다.
6. 파일 열기·메타데이터·내용 검증에 실패하면 reset_reason=0으로 fail-closed 처리하고 오류를 기록한다. 잘못된 파일은 자동 삭제하지 않아 분석할 수 있게 보존한다.

### 이후 조회 규칙

- 인증된 DCU1 HELLO GET_RESET_REASON 요청에 대해 diagd는 시작 시 적재한 메모리 값으로 RESET_REASON 0 또는 RESET_REASON 1을 응답한다.
- 조회는 파일을 다시 열거나 읽거나 삭제하지 않는다. 메모리 값을 초기화하거나 변경하지도 않는다.
- 따라서 같은 diagd 실행 세션에서는 반복 조회 결과가 동일하다. 새로운 reboot marker가 기록되더라도 현재 실행 중인 diagd의 메모리 값은 바뀌지 않으며, 다음 diagd 시작에서만 반영된다.
- 진단 요청은 reboot action과 분리된 get_reset_reason HMAC action을 사용하고, DCU1 인증·nonce replay 방지·IP allow-list를 적용한다. 진단 action은 reboot syscall 경로에 진입하지 않는다.

### reboot marker 기록

- 실제 reboot helper는 인증 및 replay 검증 후 실제 reboot syscall 직전에 marker 1 + LF를 안전한 임시 파일에 기록하고 fsync 및 atomic rename, 디렉터리 fsync를 수행한다.
- marker 기록이 성공한 경우에만 실제 reboot syscall을 진행한다. DRY-RUN helper는 marker를 기록하지 않는다.
- marker 값의 현재 정의는 1이며, marker가 없는 시작은 0으로 해석한다.

### 실패 경계 및 주의사항

- 유효 marker의 unlink가 실패하면 현재 프로세스는 메모리 값을 정상 사용하지만 파일이 남는다. 이 경우 다음 diagd 시작에서 같은 marker가 다시 소비될 수 있으므로 로그의 unlink 오류는 운영 점검 대상이다.
- 잘못된 marker는 기본값 0으로 처리하고 보존한다. 운영자가 원인을 확인하기 전에 자동으로 지우지 않는다.
- 이 설계에서 마지막 resetreason만 기억한다는 의미는 각 diagd 실행 세션이 시작 시 발견한 유효 marker 하나만 메모리에 보관하며, 조회 과정에서 과거 파일 상태를 누적하거나 재조회하지 않는다는 것이다.
## 23. main 기준 현재 아키텍처 및 구현 기준 (2026-12-14)

이 절은 과거 프로토콜 설명과 구현 이력 중 현재 main과 충돌하는 내용을 정리하는 기준이다. 현재 구현의 판단은 이 절과 실제 main 소스를 우선한다.

### 23.1 요청 흐름과 책임 분리

1. Windows diagd-reboot.bat가 TCP 연결을 열고 DCU1 HELLO 프레임을 전송한다.
2. diagd는 DIAGD_ALLOWED_CLIENT IPv4 allow-list를 확인한 후 고정 helper /usr/libexec/dcu-diagd-reboot-helper를 sudo -n으로 실행한다.
3. helper는 root 전용 secret 및 replay 상태를 검증하고 256-bit nonce와 발급 시각을 포함한 DCU1 CHALLENGE를 생성한다. diagd는 helper의 challenge를 클라이언트로 중계한다.
4. Windows 클라이언트는 DPAPI CurrentUser 보호 자격 증명으로 HMAC-SHA-256을 계산해 DCU1 AUTH를 전송한다.
5. helper는 client ID, timestamp, nonce, 고정 reboot action 및 protocol version이 결합된 MAC을 검증하고 challenge 만료와 nonce replay를 검사한다.
6. helper는 구성된 빌드에 따라 DRY-RUN 또는 실제 reboot 경로의 REBOOTING 결과를 반환한다. diagd는 helper 결과와 종료 상태를 확인한 뒤 허용된 응답만 클라이언트에 전달한다.

### 23.2 인증 및 권한 경계

- diagd는 네트워크 연결과 프로토콜 중계만 담당하며 root secret을 직접 읽지 않는다.
- helper는 root 소유 secret /etc/dcu/diagd.key 및 root 전용 replay 저장소를 사용한다.
- diagd는 고정 helper 경로를 명시적 action 인자(`reboot` 또는 `get_reset_reason`)와 함께 sudo -n으로 실행한다. sudoers는 허용된 action 인자만 승인하며 임의 셸 명령이나 클라이언트 제공 경로를 helper 실행에 사용하지 않는다.
- HMAC 인증은 전송 암호화가 아니다. TCP 통신 자체의 기밀성은 별도 네트워크 보호에 의존한다.
- IP allow-list는 보조 접근 필터이며 HMAC 인증을 대체하지 않는다.
- 저장소의 systemd/dcu-launchd.service는 기본값으로 loopback bind/allow-list, DIAGD_DRY_RUN=1, NoNewPrivileges=true, 빈 capability bounding set을 선언한다. 실제 운영 환경의 drop-in/effective 설정은 별도 확인 대상이다.

### 23.3 현재 CMake 옵션의 정확한 의미

diagd/CMakeLists.txt에는 이름이 비슷하지만 서로 다른 두 옵션이 있다.

| 옵션 | 대상 타깃 | 기본값 | 실제 영향 |
|---|---|---:|---|
| DIAGD_ENABLE_REAL_REBOOT | diagd | ON | 현재 main의 diagd 소스에는 이 매크로를 사용하는 reboot syscall 경로가 없다. helper의 실제 재부팅 활성화 여부를 제어하지 않는다. |
| DIAGD_HELPER_ENABLE_REAL_REBOOT | dcu-diagd-reboot-helper | OFF | ON일 때 helper에 DCU_ENABLE_REAL_REBOOT을 정의하며 helper의 reboot syscall 코드가 컴파일된다. |

- 실제 시스템 재부팅 syscall은 diagd/src/reboot_helper.c의 DCU_ENABLE_REAL_REBOOT 조건부 경로에만 존재한다.
- helper 옵션 기본값은 OFF이므로 기본 helper 빌드는 reboot syscall 경로를 포함하지 않고 인증 성공 시 DRY-RUN을 반환한다.
- helper 옵션을 ON으로 빌드해도 실제 재부팅에는 helper 프로세스의 OS 권한과 운영 환경 설정이 별도로 필요하다.
- DIAGD_DRY_RUN은 현재 diagd/src/main.c에서 읽지 않는다. 과거 문서의 런타임 DRY-RUN 설명을 현재 helper 제어 방식으로 해석하면 안 된다. 현재 기준은 helper의 compile-time 옵션이다.

### 23.4 환경 설정과 기본값

| 설정 | 코드 기본값 | 설명 |
|---|---|---|
| DIAGD_BIND_ADDRESS | 0.0.0.0 | TCP IPv4 bind 주소 |
| DIAGD_PORT | 47000 | TCP listen 포트 |
| DIAGD_ALLOWED_CLIENT | 127.0.0.1 | 단일 허용 클라이언트 IPv4 주소 |
| helper 경로 | /usr/libexec/dcu-diagd-reboot-helper | diagd가 실행하는 고정 helper 경로 |
| secret 경로 | /etc/dcu/diagd.key | helper가 읽는 root 전용 secret |
| replay 경로 | /var/lib/dcu-diagd/nonces | helper의 nonce replay 상태 |

실행 환경변수는 systemd unit 또는 운영 drop-in에서 덮어쓸 수 있다. 위 표는 소스 기본값이며 운영 호스트의 effective 값과 동일하다고 단정하지 않는다.

### 23.5 이전 문서 및 이력의 적용 범위

- ASCII 단일 바이트 0 요청 규약은 이전 구현의 이력이다. 현재 Windows BAT 및 diagd는 DCU1 challenge-response를 사용한다.
- diagd/AUTHENTICATED-REBOOT.md와 topic/diagd-authenticated-reboot.md는 DCU-REBOOT-V1 및 이전 사용자 소유 key/systemd-unit 경로를 설명하는 LEGACY 문서다. 현재 운영·설치 절차로 사용하지 않는다.
- 섹션 17~20은 설계·구현 이력으로 유지한다. 섹션 21의 과거 검증 경계 및 상태는 해당 날짜의 스냅샷이며 현재 main의 구현 상태를 설명하는 기준으로 사용하지 않는다.
- 실제 운영 호스트의 설치 상태, systemd effective unit, secret 파일 메타데이터, Windows-서버 HMAC end-to-end 및 helper reboot 옵션으로 실제 재부팅 가능한 상태인지는 이 문서의 소스 확인만으로 확정하지 않는다. 각 항목은 운영 환경에서 별도 검증한다.


## 24. Resetreason consumption and authenticated query implementation

- diagd startup calls load_reset_reason() before opening the listener. A valid root-owned marker containing exactly 0 + LF or 1 + LF is copied into process memory and then unlinked. A missing or invalid marker results in the default value 0; invalid markers are preserved. If unlink fails, the in-memory value is retained and an error is logged.
- The client query frame is `DCU1 HELLO GET_RESET_REASON`. The helper receives the fixed `get_reset_reason` action and includes that action in the HMAC canonical payload. The reboot client continues to authenticate the `reboot` action.
- After successful helper authentication and replay recording, the query action returns `AUTH-OK` to diagd and exits without entering the reboot compile-time branch. diagd then responds from its startup-captured memory value as `RESET_REASON 0\n` or `RESET_REASON 1\n`.
- Query requests use the same IP allow-list, secret validation, challenge TTL, HMAC verification, and nonce replay store as reboot requests. Query does not reread, create, modify, or unlink the marker.
- Windows client: `diagd/tools/diagd-get-resetreason.bat`. It uses the existing DPAPI CurrentUser credential and action-specific HMAC.
- The daemon protocol self-test now includes acceptance of the query HELLO frame.
- Ubuntu verification: CMake configure/build passed with both real-reboot options OFF; `diagd --self-test` passed; helper without a provisioned secret returned `AUTH-FAILED` with exit code 2; default helper has no reboot symbol.
- Isolated resetreason tests passed for missing marker/default 0, valid `1\n` and `0\n` load-and-unlink, repeated in-memory value retention, and malformed marker preservation.
- Windows PowerShell parser accepted the embedded query-client script. `visudo -cf` accepted the updated exact-action rule in a temporary test file. The installer itself passed `bash -n`.
- Integration review found and fixed a sudoers mismatch: the installer now permits only the explicit `reboot` and `get_reset_reason` helper argument forms; it no longer permits argument-free helper invocation.
- Full isolated Ubuntu loopback integration passed using a temporary 32-byte test secret, temporary replay store, temporary marker, and a separately compiled diagd/helper pair. Wrong HMAC returned `AUTH-FAILED`; two valid authenticated queries both returned `RESET_REASON 1`; the marker was consumed at daemon startup and the second query returned the same in-memory value. Replay records were written for the two valid requests.
- The isolated daemon was stopped and its temporary files removed. Production service remained inactive and the pre-existing diagd process remained untouched. No production installation, service restart, or actual reboot was performed.
- Still not verified: actual Windows BAT execution with a DPAPI-provisioned test credential, and effective sudo authorization under the installed production service account. The Linux round-trip used the existing non-interactive sudo policy with an isolated test binary/path.


## 25. 2026-12-15 운영 resetreason 조회 검증

- 운영 `dcu-launchd.service`의 상태가 active/running이며 실행 계정이 `dcu-diagd`임을 확인했다.
- 설치된 서비스 계정의 effective sudo 정책에서 `/usr/libexec/dcu-diagd-reboot-helper get_reset_reason` 실행 권한을 확인했다. `visudo -c`도 통과했다.
- Windows DPAPI CurrentUser 자격 증명 파일의 존재와 파일 메타데이터를 확인했으며, 자격 증명 원문은 열거나 출력하지 않았다.
- main의 `diagd/tools/diagd-get-resetreason.bat`를 Windows에서 실제 실행했다. 운영 diagd와 helper를 거친 DCU1 HMAC challenge-response 조회가 성공했고 응답은 `RESET_REASON 1`, BAT 종료 코드는 0이었다.
- 조회는 `get_reset_reason` action만 사용했으며 reboot action을 보내지 않았다. 운영 서비스 재시작, 설정·파일 변경 및 실제 재부팅은 수행하지 않았다.
- 운영 systemd drop-in이 저장소 unit의 loopback 기본값과 다른 bind/allow-list 및 capability 설정을 적용 중임을 확인했다. 현재 동작은 조회 성공으로 확인했지만, 운영 네트워크 노출·권한 범위의 적정성은 별도 보안 검토 대상으로 남긴다.

- 추가 읽기 전용 확인: 설치된 root 소유 helper 바이너리에 reboot 심볼이 존재했고, `dcu-reboot.service`는 loaded/inactive 상태였다. 서비스 계정의 sudo 정책에는 reboot helper action 및 reboot systemd unit 시작 권한도 포함되어 있다. 실제 reboot action은 호출하지 않았다. 따라서 운영 환경은 단순 조회 전용이 아니라 승인된 경로로 실제 재부팅이 가능한 구성으로 취급해야 한다.


## 23. Root-helper-owned resetreason consumption (2026-12-15)

### Authority boundary

- The resetreason directory is root-owned and must not be writable by the diagd service group or other unprivileged users. Canonical directory metadata is root:root mode 0755.
- diagd MUST NOT open, unlink, or otherwise mutate the resetreason marker directly.
- At process startup, before opening the TCP listener, diagd invokes the fixed helper path through `sudo -n` with exactly one fixed action argument: `consume_reset_reason`.
- The helper opens the fixed directory with `O_DIRECTORY|O_NOFOLLOW`, verifies root ownership and absence of group/other write permission, then opens the fixed marker with `openat(O_NOFOLLOW)`.
- A missing marker returns `RESET_REASON 0`. A valid root-owned regular file with no group/other write permission and exact contents `0\\n` or `1\\n` is read, unlinked with `unlinkat`, and followed by directory `fsync`; the helper returns the corresponding `RESET_REASON 0/1`.
- Malformed or unsafe marker metadata/content fails closed to zero and is preserved for diagnosis. Operational I/O or unlink failures return a nonzero helper status; diagd logs the failure and retains zero.
- diagd stores only the validated helper result in process memory. Authenticated GET_RESET_REASON requests continue to return that memory value and never access the marker path.
- The helper's reboot action remains responsible for atomically writing root-owned marker `1\\n` immediately before the reboot syscall. The same root-only directory policy is required for both write and consume paths.
- The sudoers policy grants only the exact helper action `consume_reset_reason` in addition to the already authorized `reboot` and `get_reset_reason` actions. No root daemon, broad shell command, or additional Linux capability is granted.

### Required verification

- Helper tests cover absent marker, valid zero, valid one, malformed contents, symlink rejection, unsafe owner/mode, successful unlink, and repeat consumption returning zero.
- Startup integration verifies diagd consumes through the helper before binding the listener and then serves the in-memory value repeatedly.
- The operational resetreason directory must be migrated to root:root 0755 only after the new helper and exact sudoers action are installed and validated.
- The real reboot test is performed only after isolated tests pass and the running service is confirmed to use the new binaries and policy. After reboot, verify boot-time change, service recovery, first authenticated query returning one, repeat query remaining one, and marker absence.


## 24. 통합 /opt/dcu 운영 배치 기준

현재 운영 배치의 기준은 `topic/opt-dcu-runtime.md`다. Ubuntu의 DCU 관련 실행 파일·설정·상태·빌드 산출물은 `/opt/dcu` 아래에 모으며, systemd는 `dcu.service` 하나만 유지한다.

- systemd는 `/opt/dcu/bin/launchd`를 시작한다.
- launchd는 자신의 실행 파일과 같은 디렉터리의 `diagd`를 정적 registry의 유일한 관리 대상으로 실행한다.
- helper 경로, secret 파일, replay 디렉터리, resetreason 디렉터리는 diagd CMake cache 변수로 지정한다.
- helper는 root 소유 실행 파일이며 `sudo -n`으로 고정 action만 실행한다.
- 서비스 계정은 기존 `dcu-diagd`를 유지한다. `NoNewPrivileges=no`는 sudo setuid 실행을 위해 필요하며, CapabilityBoundingSet은 helper에 필요한 `CAP_SYS_BOOT`, `CAP_SETUID`, `CAP_SETGID`, `CAP_CHOWN`으로 제한한다. `CAP_CHOWN`은 replay nonce 및 resetreason 임시 파일의 root 소유권을 정규화하는 atomic write에 필요하다.
- secret 경로는 `/opt/dcu/config/diagd.key`, replay 및 resetreason 상태는 `/opt/dcu/state` 아래로 둔다.
- resetreason은 diagd 시작 시 root helper가 읽고 일회성 소비하며, diagd는 반환값을 메모리에 보관한다. GET_RESET_REASON은 메모리 값만 반환한다.
- 운영 secret과 replay nonce를 이전하기 전에 대상 파일의 소유권·모드·크기를 검증한다. secret 내용은 절대 출력하지 않는다.
- 기존 서비스 정지, legacy 파일 삭제 및 실제 reboot는 새 구성의 격리 빌드·테스트·unit 검증이 끝난 뒤 수행한다. 실제 reboot는 별도 사용자 승인 없이는 실행하지 않는다.



## 26. 통합 /opt/dcu 배포의 현재 권한·경로 기준 (2026-12-15)

이 절은 기존 23절의 sudo 실행 방식 및 24절의 고정 legacy 경로 설명을 통합 배포 환경에 한해 대체한다. 이전 절은 구현 이력으로 보존한다.

- 단일 systemd unit은 `dcu.service`이며 `/opt/dcu/bin/launchd`를 실행한다. launchd는 sibling 경로의 `/opt/dcu/bin/diagd` 하나만 관리한다.
- diagd는 `HELPER_PATH` compile definition으로 지정된 helper를 직접 실행한다. sudoers 파일은 사용하지 않는다.
- helper는 root 소유, group `dcu-diagd`, mode 4750으로 설치한다. helper의 고정 action은 `consume_reset_reason`, `get_reset_reason`, `reboot`뿐이며 임의 명령 실행 인터페이스를 제공하지 않는다.
- helper는 secret `/opt/dcu/config/diagd.key`, replay store `/opt/dcu/state/replay`, resetreason directory `/opt/dcu/state/resetreason`를 사용한다. 해당 경로는 CMake cache compile definitions로 고정한다.
- helper의 replay/marker 임시 파일을 root:root로 정규화하기 위해 systemd CapabilityBoundingSet에 `CAP_CHOWN`이 필요하다. 최종 제한 집합은 `CAP_SYS_BOOT CAP_SETUID CAP_SETGID CAP_CHOWN`이다. `NoNewPrivileges=no`는 setuid helper 실행에 필요하다.
- systemd unit의 writable path는 `/opt/dcu/state`만 허용한다. host-specific bind/allow-list 설정은 공개 저장소에 포함하지 않고 단일 unit의 로컬 drop-in에서 유지한다.
- 기존 secret 및 replay store는 새 경로와 byte-for-byte 동일성을 확인한 뒤 이전 대상으로 인정한다. secret 원문은 출력하지 않는다.
- 운영 GET_RESET_REASON은 Windows DPAPI CurrentUser BAT를 통해 실제 수행해 `RESET_REASON 0`을 확인했다. 이 요청은 reboot action을 호출하지 않는다.
- 실제 reboot syscall은 이 통합 검증에서 호출하지 않았다. 재부팅 테스트는 별도 명시적 승인 후 진행한다.


### 24.1 Resetreason consumption before listener initialization (2026-12-16)

- Startup order is: validate command-line/environment configuration, install signal handling, invoke the fixed resetreason-consumption helper, retain the validated result in process memory, then create/bind/listen on the TCP socket and enter the accept loop.
- Resetreason consumption intentionally occurs before socket(), bind(), and listen(). A later listener setup failure does not restore the already-consumed one-shot marker; launchd may restart diagd, but the consumed value is not persisted across processes.
- diagd invokes the compile-time fixed HELPER_PATH directly with the fixed consume_reset_reason action. The current /opt/dcu runtime privilege model remains unchanged: helper is root-owned, group dcu-diagd, mode 4750, and diagd does not use sudoers or sudo -n.
- The helper remains the sole authority for resetreason directory/marker access, metadata validation, reading, unlinking, and directory fsync. diagd MUST NOT access the marker path directly.
- On a valid RESET_REASON 0 or RESET_REASON 1 response with successful helper exit, diagd stores the value and marks the in-memory result valid. Authenticated GET_RESET_REASON requests return only this cached value.
- If helper execution, I/O, exit status, or response validation fails, diagd retains the safe default value 0, marks the cached result invalid for internal diagnostics, logs the fallback, and continues startup to create the listener. This failure does not prevent other diagd functionality from becoming available.
- The helper's root-owned setuid/capability model and the current /opt/dcu paths/capabilities are not changed by this startup-order update. No sudoers rule, Linux capability, helper installation mode, or service unit change is part of this change.
- Regression tests verify that a valid marker is consumed before a deliberately unavailable bind address fails, and that an unsafe resetreason directory causes helper failure while diagd still opens its listener with default 0 and leaves the marker untouched.
- Do not add retries, marker restoration, direct file access in diagd, or a different privilege-escalation mechanism as part of this behavior.
- Ubuntu isolated verification: CMake configure/build passed with both real-reboot options OFF; diagd --self-test passed; bash -n passed for the startup regression script; root-run CTest passed 2/2 (helper marker validation and startup ordering/fallback). The test build used a temporary source/build/output tree and test-only state paths. No production binary, service, helper permission, state, or reboot operation was changed.


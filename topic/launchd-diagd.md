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

현재 diagd는 후속 원격 관리 기능을 개발하기 위한 최소 실행 가능한 데몬 골격이다.

- Linux C11 실행 파일
- GUI 없이 포그라운드 실행
- SIGTERM 및 SIGINT 수신 시 정상 종료
- 자체 daemonize 하지 않으며 launchd가 감독
- 네트워크 수신, 인증, 권한 검증, 재부팅 명령은 아직 구현하지 않음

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

## 7. diagd 원격 관리 기능의 다음 설계

사용자와 합의한 초기 사용 시나리오는 Windows PC와 Ubuntu가 동일한 로컬 Wi-Fi 네트워크에 연결된 상태에서 Windows가 Ubuntu의 diagd에 명령을 보내는 것이다.

목표 기능은 인증된 원격 명령을 받아 Ubuntu 시스템 자체를 재부팅하는 것이다. 이를 위해 다음 항목을 별도로 설계해야 한다.

- Windows 측 명령 전송 방식
- Ubuntu 측 수신 인터페이스 및 통신 프로토콜
- 클라이언트 인증과 명령 무결성
- 허용 명령과 입력 검증
- 재부팅 권한 및 실행 방식
- 명령 수신·승인·실행 결과 로깅
- 연결 실패, 중복 요청 및 비정상 종료 처리

같은 로컬 네트워크를 사용한다는 점 외의 포트, 프로토콜, 인증 방식, 권한 모델은 아직 확정하지 않았다. 보안 설계가 확정되기 전에는 네트워크 요청으로 시스템 명령을 실행하지 않는다.

## 8. 관련 파일

- `launchd/src/main.c`: 기본 관리 대상 및 sibling 실행 파일 경로 계산
- `launchd/SPEC.md`: launchd 설계 명세
- `diagd/src/main.c`: 현재 데몬 골격
- `diagd/CMakeLists.txt`: diagd 빌드 및 출력 위치
- `diagd/spec.md`: diagd 기능 범위와 후속 설계 항목
- `logs/YYYY-MM-DD.md`: 날짜별 작업·빌드·검증 이력

# diagd Specification

## 1. 목적

diagd는 Linux Ubuntu 시스템에서 실행되는 진단 및 원격 관리 데몬이다. 초기 구현은 launchd의 관리 대상이 되는 실행 가능한 데몬 골격을 제공한다.

## 2. 현재 구현 범위

- Linux용 C11 실행 파일
- GUI 없이 포그라운드에서 실행
- SIGTERM 및 SIGINT를 받아 정상 종료
- launchd가 실행 파일을 감시하고 중복 실행을 복구
- launchd와 동일한 출력 디렉터리에 실행 파일 배치

## 3. 향후 설계 범위

- 동일 로컬 네트워크의 외부 장치에서 명령 수신
- 인증 및 명령 유효성 검증
- 승인된 시스템 관리 명령 수행
- 시스템 재부팅 요청 처리
- 명령 결과와 진단 이벤트 로깅

네트워크 프로토콜, 인증 방식, 권한 모델, 재부팅 승인 절차는 후속 설계 논의에서 결정한다. 현재 소스에는 네트워크 수신이나 재부팅 기능을 구현하지 않는다.

## 4. 실행 및 빌드

diagd는 launchd와 같은 디렉터리에 실행 파일을 생성한다. launchd는 자신의 실행 파일 위치를 기준으로 sibling executable인 diagd를 찾는다.

    cmake -S diagd -B diagd/build
    cmake --build diagd/build

빌드 결과는 launchd/build/diagd이며 launchd 실행 파일은 launchd/build/launchd에 둔다.

## 5. 설계 원칙

- 초기 버전은 launchd에 의해 감독되는 포그라운드 프로세스다.
- 자체 데몬화하지 않는다.
- 종료 시그널을 정상 처리한다.
- 네트워크 명령은 인증·권한·입력 검증 설계가 확정되기 전까지 실행하지 않는다.
- 구현되지 않은 기능을 완료된 것으로 기술하지 않는다.

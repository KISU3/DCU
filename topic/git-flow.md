# DCU Git Flow

## 브랜치 역할

- `main`: 운영 배포 기준. 검증된 릴리스와 긴급 수정만 반영한다.
- `develop`: 다음 릴리스의 통합 개발 기준.
- `feature/<short-name>`: `develop`에서 분기하는 기능 개발 브랜치.
- `release/<version>`: `develop`에서 분기하는 릴리스 안정화 브랜치.
- `hotfix/<short-name>`: `main`에서 분기하는 운영 긴급 수정 브랜치.

## 병합 흐름

1. 기능 작업은 `feature/*`에서 진행하고 Pull Request로 `develop`에 병합한다.
2. 릴리스 준비가 되면 `develop`에서 `release/*`를 만들고 검증한다. 완료 후 Pull Request로 `main`에 병합하고, 릴리스 변경을 `develop`에도 반영한다.
3. 운영 긴급 수정은 `main`에서 `hotfix/*`를 만들고 검증한다. 완료 후 Pull Request로 `main`에 병합하고 `develop`에도 반영한다.
4. 일반 기능 작업은 `main`에 직접 커밋하지 않는다.

## 운영 원칙

- `main`과 `develop`은 장기 브랜치로 유지한다.
- 작업 브랜치는 병합 후 삭제할 수 있다.
- 병합은 Pull Request를 기본으로 하며 테스트와 검토를 거친다.
- 커밋 이력은 정상적인 다중 커밋 이력으로 보존한다. 단일 루트 커밋으로 강제 재작성하지 않는다.
- 릴리스 태그는 `v<MAJOR>.<MINOR>.<PATCH>` 형식을 사용한다.
- 현재 Git Flow 도입 시점에는 `develop`만 생성했다. 실제 feature/release/hotfix 브랜치는 해당 작업이 발생할 때 생성한다.

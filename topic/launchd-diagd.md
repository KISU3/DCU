

## 2026-12-15 운영 reboot 통합 테스트에서 확인된 marker 권한 충돌

- Windows의 기존 DPAPI 자격 증명을 사용한 DCU1 reboot 요청이 diagd 인증을 통과하고 서비스 계정의 sudo를 통해 설치 helper 실행까지 도달했다.
- helper는 `resetreason write failed; reboot cancelled: Operation not permitted`를 기록하고 `REBOOT-FAILED` 경로로 종료했다. diagd는 클라이언트에 `AUTH-FAILED`를 반환했고 Ubuntu 부팅 시각은 바뀌지 않았다. 실제 reboot syscall은 실행되지 않았다.
- 운영 `/var/lib/dcu-resetreason` 디렉터리는 root 소유, `dcu-diagd` 그룹, mode 0770이다. diagd 서비스 계정이 시작 시 marker를 읽고 unlink할 수 있도록 그룹 쓰기가 허용된 구성이다.
- 현재 `diagd/src/reboot_helper.c::write_reset_reason()`는 같은 디렉터리에 대해 `(st_mode & 022) != 0`이면 거부한다. mode 0770의 group-write 비트가 이 검사에 걸려 helper가 marker를 기록하지 못한다.
- 이는 helper의 root-owned/비그룹쓰기 보안 조건과 diagd의 비특권 marker 소비 권한 요구가 운영 권한 모델에서 충돌하는 것이다. 단순히 디렉터리 권한을 넓히거나 diagd에 CAP_DAC_OVERRIDE를 추가해 해결하지 않는다.
- 해결 방향은 root helper에 별도 고정 action(예: marker consume/read)을 추가해 marker 검증·읽기·삭제를 root 권한으로 수행하고, diagd는 helper의 검증된 결과를 메모리에 적재하는 방식이다. sudoers는 정확한 인자 조합만 허용해야 한다. 대안 설계 검토와 테스트를 거쳐 구현한다.
- 실제 운영 reboot는 이 충돌을 수정하고 격리 테스트 및 운영 설정 검증을 마칠 때까지 보류한다.

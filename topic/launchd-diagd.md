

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

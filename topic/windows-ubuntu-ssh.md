# Windows에서 Ubuntu 개발 환경으로 SSH 접속

## 목적

Windows PC에서 SSH를 통해 Ubuntu 개발 환경에 접속하고, DCU의 원격 빌드 및 실행 작업을 수행하기 위한 접속 절차를 정리한다.

## 접속 구조

```text
ChatGPT
  └── Local Commander
       └── Windows PC
            └── Windows OpenSSH
                 └── Ubuntu development host
```

## 인증 방식

- Windows 사용자 프로필의 OpenSSH 디렉터리에 보관된 기존 개인키를 사용한다.
- SSH 명령에서 `-i` 옵션으로 해당 개인키를 지정한다.
- `IdentitiesOnly=yes`를 설정해 명시한 키만 인증에 사용한다.
- 실제 개인키 파일명과 사용자별 전체 경로는 공개 문서에서 생략한다.
- 개인키 내용은 출력·복사·기록하지 않으며 저장소에 업로드하지 않는다.
- SSH 호스트 키 검증은 유지한다. 검증 오류가 발생하면 신뢰할 수 있는 호스트 키 지문을 별도로 확인한다.

## 접속 명령 템플릿

실제 주소, 계정 및 키 파일명 대신 자리표시자를 사용한다.

```powershell
ssh -i "$env:USERPROFILE\\.ssh\\<SSH_PRIVATE_KEY_FILE>" -o IdentitiesOnly=yes <LINUX_USER>@<UBUNTU_HOST>
```

원격 명령 실행 예시:

```powershell
ssh -i "$env:USERPROFILE\\.ssh\\<SSH_PRIVATE_KEY_FILE>" -o IdentitiesOnly=yes <LINUX_USER>@<UBUNTU_HOST> "hostname && id -un && . /etc/os-release && echo \`$PRETTY_NAME"
```

## 접속 검증

접속 후 다음 명령으로 대상을 확인한다.

- `hostname`: 원격 호스트 확인
- `id -un`: 로그인 계정 확인
- `. /etc/os-release && echo "$PRETTY_NAME"`: 운영체제 확인

Windows에서 Local Commander를 통해 SSH 명령을 실행했고, 실제 Ubuntu 응답과 종료 코드 0을 확인했다.

## 공개 저장소 기록 원칙

다음 정보는 환경 식별 또는 인증 보안에 영향을 줄 수 있으므로 이 토픽과 날짜별 로그에 구체적인 값으로 남기지 않는다.

- 실제 IP 주소 또는 DNS 이름
- 실제 Linux 계정명 및 호스트명
- 개인키의 파일명과 사용자별 전체 경로
- 개인키, 비밀번호, 토큰 및 기타 인증 비밀값

접속 방식과 검증 절차는 재현 가능한 일반 템플릿으로 기록하되, 실제 환경 값은 해당 Windows PC의 로컬 SSH 설정에서 관리한다.

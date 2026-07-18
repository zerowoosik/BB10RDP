# BB10RDP 오디오(rdpsnd) 작업 기록 — 2026-07-17 ~ 07-18 (해결 완료)

## 현재 상태 (한 줄)

**해결 완료.** b52 Debug에서 XPS(Win10 19045)의 `AUDIO_PLAYBACK_DVC` 오디오를
QNX QSA로 재생했고, 2026-07-18 사용자가 실제 소리 출력을 확인했다. 같은 수정이 들어간
**b53 Device-Release(1.0.0.53)**를 빌드해 현재 기기에 설치했다.

최종 원인은 두 개였다. FreeRDP 빌드/앱 채널 목록에 rdpsnd의 필수 선행 채널인 `rdpdr`가
빠져 서버가 오디오 DVC를 열지 않았고, 이를 해결한 뒤에는 앱의 `TS_SND_FORMATS` 파서가
포맷 수와 버전을 4바이트 뒤에서 읽어 포맷을 0개로 응답하고 있었다.

---

## 0. 최종 해결 및 실기 검증 (b51~b52)

### 원인 1: rdpsnd 필수 선행 채널 rdpdr 누락

FreeRDP의 공식 클라이언트 채널 등록 코드는 rdpsnd를 사용할 때
`FreeRDP_DeviceRedirection=TRUE`를 설정하며, 소스 주석에도 **rdpsnd requires rdpdr to be
registered**라고 명시한다. 기존 BB10용 FreeRDP는 `CHANNEL_RDPDR=OFF`였고 앱도
`rdpdr`를 등록하지 않아 MCS에는 rdpsnd와 drdynvc만 올라갔다.

b51에서 다음을 적용했다.

- BB10용 FreeRDP를 `CHANNEL_RDPDR=ON`, `CHANNEL_RDPDR_CLIENT=ON`,
  `CHANNEL_RDPDR_SERVER=OFF`로 재빌드
- 기존 크래시를 막기 위해 모든 새 FreeRDP 라이브러리의 C++ 런타임을 `libcpp.so.4`로 유지
- 앱에서 `rdpdr`를 rdpsnd보다 먼저 등록하고 `DeviceRedirection=TRUE` 설정
- 새 `libfreerdp-client3.so.3`와 `libwinpr3.so.3`를 `native/lib`에 반영

b51 로그에서 처음으로 다음 단계가 모두 열렸다.

```text
rdpdr_channel_loaded required_by=rdpsnd mcs_channel_count=1
post_connect mcs_channel_count=3 audio_playback=true
channel_connected name="rdpdr"
rdpsnd_dvc_accept
channel_connected name="AUDIO_PLAYBACK_DVC"
rdpsnd_dvc_open
rdpsnd_dvc_data length=772
```

### 원인 2: TS_SND_FORMATS body 오프셋 오류

b51은 서버 포맷 PDU를 받았지만 다음처럼 잘못 해석했다.

```text
rdpsnd_pdu type=0x07 body_size=768 length=772
rdpsnd_server_formats total=0 accepted=0 version=673
rdpsnd_client_formats_sent count=0 server_version=673
```

`bb_rdpsnd_process_server_formats()`에 전달되는 포인터는 이미 4바이트 `SNDPROLOG`를
제외한 body인데, 기존 코드는 전체 PDU 기준 오프셋인 `body+18`/`body+21`을 사용했다.
FreeRDP 정본과 MS-RDPEA 구조에 맞춰 b52에서 다음처럼 수정했다.

```text
wNumberOfFormats: body + 14
wVersion:         body + 17
format array:     body + 20
```

### b52 최종 로그와 사용자 확인

```text
rdpsnd_server_formats total=26 accepted=1 version=8
rdpsnd_client_formats_sent count=1 server_version=8
rdpsnd_training_confirm timestamp=28269 pack_size=1024
rdpsnd_pdu type=0x02 body_size=32776 length=16
rdpsnd_qsa_opened format=0 rate=44100 voices=2 bits=16
rdpsnd_dvc_data length=32768
```

이후 `SNDC_WAVE` 헤더와 32,768바이트 PCM 블록이 연속 수신됐으며, 사용자가 기기에서
실제 소리가 난다고 확인했다. 설치 기록도 `actual_app_version::1.0.0.52`,
`progress::100`, `result::success`로 확인했다.

이후 같은 소스의 b53 `Device-Release` BAR를 최적화 빌드해 설치했으며,
`actual_app_version::1.0.0.53`, `progress::100`, `result::success`를 확인했다.
BlackBerry 서명 서버 종료 때문에 BAR 패키징은 `-devMode`지만 실행 바이너리는 Release 구성이다.

최종 관련 커밋:

| 커밋 | 내용 |
|---|---|
| `ccdc70f` | rdpsnd보다 먼저 rdpdr 등록, DeviceRedirection 활성화 |
| `75da543` | rdpdr 포함 FreeRDP 런타임 라이브러리 반영 |
| `abc6e24` | TS_SND_FORMATS 포맷 수/버전 body 오프셋 수정 (b52) |
| `4346c42` | 검증된 오디오 수정의 b53 Device-Release 준비 |

---

## 1. 이번에 들어간 코드 (커밋 순)

| 커밋 | buildId | 내용 |
|---|---|---|
| 009da1c | 39 | 전체 리팩토링: ScreenInputRouter/debuglog 공용 모듈 신설(중복 ~450줄 제거), rdp_client.c TCP 연결 루프·status 설정 통합, bbutil 미사용 스톡 코드 ~540줄 제거, updateFrame QByteArray 공유(프레임당 memcpy 1회 절감), 죽은 코드 제거(mapViewPoint, keyPressed/keyReleased 등). 순감 약 1,075줄 |
| 11e88ba | 39 | package-release에 `-devMode` 추가(서명 서버 사망으로 unsigned BAR 설치 불가) |
| a77f82d | 39 | Makefile OUTPUT_DIR 기본값을 프로젝트 루트로 (기존 `../../../outputs`는 win 노드에 없는 경로) |
| f6164a5 | 40 | **rdpsnd 오디오 구현** (아래 2절) + `-lasound` 링크 |
| (b41) | 41 | buildId만 (debug 진단 빌드) |
| (b42) | 42 | rdpsnd 이벤트 계측 로그 (init/open 이벤트, PDU 헤더, ChannelCount) |
| (b43) | 43 | **drdynvc 상시 로드** + SupportDynamicChannels 상시 TRUE (DVC 미지원 클라이언트에 서버가 오디오 폴백을 안 해준다는 가설) |
| (b44) | 44 | **SupportGraphicsPipeline 상시 TRUE** (GFX early cap 플래그로 서버의 "RDP 7.1 이하" 분류를 바꾸려는 시도) |
| ccdc70f | 51 | **rdpdr 정적 채널 선등록** + DeviceRedirection 활성화. 서버가 AUDIO_PLAYBACK_DVC를 처음 개통 |
| 75da543 | 51 | rdpdr 포함 FreeRDP 런타임 라이브러리 반영 |
| abc6e24 | 52 | **TS_SND_FORMATS body 오프셋 수정**. 포맷 협상·QSA 재생·실청 성공 |
| 4346c42 | 53 | 검증된 수정으로 **Device-Release** 빌드·기기 설치 성공 |

## 2. rdpsnd 구현 아키텍처 (f6164a5)

초기 b40 FreeRDP 프리빌트(`native/lib/libfreerdp-client3.so.3`)의 정적 채널 테이블에는
**rail/drdynvc/rdpgfx만 있고 rdpsnd 플러그인이 없다** (strings/nm으로 확인).
그래서 MS-RDPEA 클라이언트는 앱 안에 직접 구현했고, b51에서는 같은 런타임에 rdpdr만 추가했다.

- `src/rdpsnd_channel.c/.h`: `VirtualChannelEntryEx`를 직접 만들어
  `freerdp_channels_client_load_ex()`로 등록하는 정적 가상채널 "rdpsnd".
  - 서버 포맷 협상: PCM 8/16bit, 1–2ch, 8–48kHz 수락, 서버 WAVEFORMATEX 원본 바이트를 에코
  - Training 에코, WaveInfo+Wave(2단 PDU), Wave2, Close, 재협상 처리. 클라이언트 버전 6 공지
  - 재생: 전용 스레드 + 큐(최대 48블록, 초과 시 oldest drop+confirm). QNX QSA
    (`snd_pcm_plugin_*`, frag 4KB×8, `SND_PCM_START_FULL`, 언더런 시 prepare 복구)
  - WaveConfirm은 블로킹 write 완료 후 전송 (서버 페이싱). 채널 write 버퍼는 WRITE_COMPLETE에서 free
- `rdp_client.c`: `instance->LoadChannels`를 상시 설치(기존엔 RemoteApp만),
  rdpsnd 상시 로드(실패해도 세션 유지), `AudioPlayback=TRUE`/`RemoteConsoleAudio=FALSE`.
  b43부터 drdynvc, b44부터 SupportGraphicsPipeline, b50부터 rdpgfx DVC를 데스크톱 세션에도
  활성화했고, b51부터 rdpdr를 rdpsnd보다 먼저 로드한다.
- **최종 검증**: b52에서 `rdpsnd_qsa_opened format=0 rate=44100 voices=2 bits=16`과
  연속 PCM 블록 수신을 확인했고, 사용자 실청도 성공했다.

## 3. 빌드/설치 절차 (재현용)

```
# Mac에서: 커밋 후 win 노드 동기화 (origin push 금지)
git push win master        # win = WOOSIK@100.120.185.56:C:/bb10dev/BB10RDP (updateInstead)

# win 노드에서 빌드 (ssh WOOSIK@100.120.185.56, 키: dev/bb10_build_ed25519)
set QNX_HOST=C:\bbndk_api\host_10_3_1_12\win32\x86&& set QNX_TARGET=C:\bbndk_api\target_10_3_1_995\qnx6&& ^
set PATH=%PATH%;C:\bbndk_api\host_10_3_1_12\win32\x86\usr\bin&& cd /d C:\bb10dev\BB10RDP&& ^
make.exe package-release OUTPUT_DIR=.     (또는 package-debug)

# 기기 설치 (win 노드에서, PuTTY는 C:\bb10dev\bb10ssh\putty\)
C:\bb10dev\bb10ssh\putty\pscp.exe -batch -i C:\bb10dev\bb10ssh\private.ppk <bar> root@169.254.0.1:/var/android/
C:\bb10dev\bb10ssh\putty\plink.exe -batch -i C:\bb10dev\bb10ssh\private.ppk root@169.254.0.1 ^
  ". /base/scripts/sudtools.sh; sud_install_package_2 -T 90 /var/android/<bar>"
```

- 빌드 전 bar-descriptor.xml `<buildId>` +1 (실청 검증 Debug는 52, 현재 설치 Release는 53)
- debug BAR = `BB10RDP-device-debug-devmode.bar`(D 아이콘), release = `BB10RDP-device-release.bar`

## 4. 로그 위치

| 무엇 | 어디 |
|---|---|
| 앱 C측 디버그 로그 (debug 빌드만 기록) | 기기 `/accounts/1000/shared/misc/BB10RDP/BB10RDP-rdp-debug.log` |
| Qt측 로그 (항상 기록) | 기기 `/accounts/1000/shared/misc/BB10RDP/BB10RDP-debug.log` |
| FreeRDP wlog TRACE (debug 빌드만) | 기기 `/accounts/1000/appdata/com.example.BB10RDP.testDev_ple_BB10RDP11c302ae/logs/BB10RDP-freerdp-wlog.log` |
| 서버(XPS) RDP 진단 이벤트 | `Microsoft-Windows-RemoteDesktopServices-RdpCoreTS/Operational` (PowerShell Get-WinEvent) |
| FreeRDP 소스 (프리빌트와 동일 리비전) | win 노드 `C:\Users\WOOSIK\Documents\Codex\2026-06-17\freerdp-freerdp-...\work\FreeRDP\` |

## 5. b44까지 검증했던 사실 (과거 진단 기록)

클라이언트 쪽 — 전부 정상:
- 채널 등록/로드 rc=0, `settings ChannelCount`가 접속 내내 1(b42)→2(b43, +drdynvc) 유지
- MCS 채널 조인 정상 (b41 세션 wlog에서 조인 4회 = user + IO + 메시지채널 + 정적채널)
- `CHANNEL_EVENT_INITIALIZED/CONNECTED` 수신, `VirtualChannelOpenEx` 성공(open_handle=2)
- **open 이벤트(DATA_RECEIVED 포함) 0건** — 서버가 rdpsnd로 1바이트도 안 보냄 (b42 계측으로 확정)
- Client Info PDU 와이어 플래그 확인 (wlog `rdp_write_info_packet`):
  `INFO_NOAUDIOPLAYBACK` **없음**(=오디오 켜달라는 뜻), REMOTECONSOLEAUDIO 없음 — 정상
- CS_CORE 버전은 FreeRDP 기본 `RDP_VERSION_10_12` 송신 (소스 확인, 낮추는 코드 없음)
- 채널 선언(이름/옵션 `INITIALIZED|ENCRYPT_RDP`)은 FreeRDP 정본 rdpsnd_main.c와 동일
- `instance->ReceiveChannelData`는 core가 자동 배선 (freerdp.c:1266) — 수신 경로 정상

서버 쪽 (XPS = 192.168.0.9, Win10 19045, DESKTOP-P26F5NT):
- Windows Audio 서비스 RUNNING, `fDisableCam=0`, `fDisableAudioCapture=0` (리다이렉션 허용)
- RdpCoreTS 이벤트: 우리 연결에서 Telemetry/ECHO/Video/Geometry/Input/DisplayControl/Camera 등
  **온갖 DVC는 열면서 오디오(AUDIO_PLAYBACK_DVC)는 시도 자체를 안 함**, 정적 rdpsnd에도 무송신
- **이벤트 163: "클라이언트는 RDP 7.1 이하 프로토콜을 지원합니다"** — 서버가 우리를 구형으로 분류
- 이벤트 169: 클라이언트 OS 유형 (4,7) = 우리가 보내는 OSMAJORTYPE_UNIX/NATIVE_XSERVER
- macOS Windows App 접속은 같은 서버에서 소리 정상 (2026-07-18 사용자 실측)

## 6. 기각된 가설들

| 가설 | 기각 근거 |
|---|---|
| rdpsnd 채널이 MCS에 공지 안 됨 | ChannelCount 계측 + 조인 카운트로 공지·조인 확인 |
| NLA 재시도 시 settings 백업 복원으로 채널 소실 | 해당 세션 조인/NEGO 카운트 = 단일 접속 |
| INFO_NOAUDIOPLAYBACK 플래그 송신 | wlog에서 실제 플래그 덤프 확인 — 없음 |
| 서버 정책/서비스 문제 | 레지스트리·서비스 확인 + Windows App 정상으로 이중 확인 |
| DVC 미지원이라 서버가 폴백 안 함 | b43에서 drdynvc 상시 로드 — 무변화 (단, 서버가 DVC들을 열기 시작한 변화는 있었음) |
| GFX early cap 없어서 "7.1 이하" 분류 | b44에서 SupportGraphicsPipeline TRUE — 분류 문구 그대로, 무변화 (서버가 Graphics DVC를 열려고 시도하는 변화는 있었음) |
| 서버 오디오 스택 고장 | macOS Windows App으로 오늘 정상 재생 (사용자 확인) |

참고: "서버 Audio/Operational 로그가 조용하니 Windows App 테스트가 오래된 것"이라는 중간 추정은
**오판**이었음 — 해당 로그는 세션 스코프 Remote Audio 엔드포인트 이벤트를 남기지 않는 것으로 결론.

## 7. 과거 남은 가설 / 다음 단계 (b52에서 종료)

아래 목록은 해결 전 기록이다. 실제 해답은 4번의 `AUDIO_PLAYBACK_DVC` 구현만으로는
충분하지 않았고, `rdpdr` 선등록과 TS_SND_FORMATS 오프셋 수정까지 함께 필요했다.

1. **성공 세션과의 서버 이벤트 diff (가장 확실)**: macOS Windows App으로 접속·재생하는 동안
   RdpCoreTS 이벤트를 떠서 우리 세션과 비교. 특히
   - 이벤트 163 문구가 무엇인지 (분류가 정말 다른지)
   - 오디오가 어떤 채널로 열리는지 (132 이벤트에 `rdpsnd`가 뜨는지, `AUDIO_PLAYBACK_DVC`인지)
   - 이 결과가 다음 수를 결정함: 분류가 같은데 오디오만 다르면 분류 가설 폐기.
2. **이벤트 163 분류 근거 규명**: CS_CORE 버전(10.12)과 GFX 플래그가 아니라면 남는 후보는
   Confirm Active의 캡셋 차이 — SurfaceCommands, Bitmap Codecs(RemoteFX/NSCodec), 
   MultifragmentUpdate, LargePointer 등. FreeRDP가 어떤 조건에서 이 캡들을 빼는지 역추적
   (`libfreerdp/core/capabilities.c`), mstsc 기본과 diff.
3. **OS 유형 실험**: bb_pre_connect의 `OsMajorType UNIX(4)/OsMinorType(7)`을
   WINDOWS(1)/WINDOWS_NT(3)로 바꿔 서버의 경로 선택이 달라지는지 확인 (한 줄 실험).
4. **AUDIO_PLAYBACK_DVC 리스너 구현**: 서버가 최신 클라이언트에게 DVC로만 오디오를 주는
   경우의 정공법. drdynvc의 DVC 플러그인(IWTSPlugin)을 custom addin provider로 주입,
   기존 rdpsnd_channel.c의 프로토콜 파서+QSA 재생부 재사용. (규모 ~200줄 글루)
5. 협상이 뚫린 뒤: QSA 실재생 검증 (안 나오면 `audio_manager_snd_pcm_open` 계열로 교체,
   `SND_PCM_START_FULL`→`START_DATA` 검토).

## 8. 리팩토링에서 발견한 별건 (미수정)

- `rdp_thread_proc` 종료부가 state==DISCONNECTED면 status를 "Disconnected"로 덮어써서
  "RemoteApp closed" 문자열이 재접속 판정에 도달 못할 수 있음 (현재 UI는 RemoteApp 미사용이라 도달 불가 경로).

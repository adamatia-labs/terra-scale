# TERRA SCALE (Small Earth v2.3) — Project Agent Guidelines (`AGENTS.md`)

## 1. 프로젝트 정체성 및 최우선 개발 철학
- **프로젝트 / 모듈 규격:**
  - 프로젝트 파일: `terrascale.uproject` (`EngineAssociation: "5.9"`, 로컬 엔진 루트 `/Users/Shared/Epic Games/UE_5.9`, C++20 `BuildSettingsVersion.V8`)
  - 기본 런타임 모듈: `terrascale` (`TERRASCALE_API`), 에디터 빌드 타깃: `terrascaleEditor`
  - 장르: 1인칭 심리스 다중 스케일 생태 스캔 비전투 생존 & 문명식 연구 테크 트리 · 거점 비바리움 제작 (PC 싱글플레이)
- **Top-Down 최고 품질 원칙 (Ground-Truth Fidelity):**
  - 상용 저사양 타협보다 다큐멘터리 수준의 물리적·광학적 진실성을 최우선으로 둔다.
  - 원천 실스캔 에셋(`4K~8K` 텍스처, 고밀도 메쉬, `16-bit _H` 변위 높이맵)은 임포트 시 해상도 축소나 폴리곤 감축 없이 **Streaming Virtual Texturing(SVT)**, **풀 Nanite**(`FallbackRelativeError = 0.0`, `KeepPercentTriangles = 1.0`, 고정밀 UV/명시적 탄젠트 보존, 변위 지원), **다층 Substrate(`r.Substrate=True`) 슬랩**으로 원본 그대로 반입한다.
  - 개발 중 뷰포트 프레임 제어가 필요할 때는 `.uasset` 원본을 훼손하지 않고, `Config/DefaultScalability.ini`, 머티리얼 `QualitySwitch`, 런타임 단축키/콘솔 명령(`terra.Quality Cine` ↔ `terra.Quality Dev`)만으로 마스터 최고 화질(`Cine`)과 Apple Silicon 통합 메모리 개발용 경량 뷰포트(`Dev`)를 비파괴 전환한다.
- **크로스 플랫폼 호환 (macOS Apple Silicon Metal SM6 메인 + Windows MSVC/DX12 SM6 연동):**
  - 대소문자 구분(Case-Sensitive) C++ 헤더 `#include` 경로, UTF-8(BOM 없음) 인코딩, 플랫폼별 Config 분리(`Config/Mac/MacEngine.ini`, `Config/Windows/WindowsEngine.ini`)를 엄수한다.
  - `Binaries/`, `Intermediate/`, `Saved/`, `DerivedDataCache/`, `.vs/`, `.vscode/`, `*.xcworkspace`, `*.xcodeproj` 및 원격 반입 폴더 `Content/TerraScale/Specimens/`는 `.gitignore`로 Git 추적에서 제외한다.

---

## 2. 필수 참조 레퍼런스 (Reference Anchors — 추측 코딩 금지)
1. **로컬 UE 엔진 소스 선참조:**
   - 구버전(UE 5.3~5.4) 기억에 의존해 존재하지 않는 API, 모듈명, CVar, Interchange 파이프라인 프로퍼티를 추측하지 않는다.
   - 구현 전 반드시 로컬 설치 엔진(`/Users/Shared/Epic Games/UE_5.9/Engine/Source/`, `Engine/Plugins/`, `Engine/Config/`)의 실제 헤더(`.h`)와 `.ini`, Python API 스텁을 먼저 조회해 정식 문법을 확인한다.
2. **시각·광학·물리 실측 레퍼런스:**
   - **톤 & 노출:** BBC 《The Green Planet》, 《Life in the Undergrowth》의 자연광 다큐멘터리 룩. 과장된 블룸·채도를 배제하고 물리 기반 노출(EV100)과 동굴 진입 시 자연스러운 암순응을 적용한다.
   - **미시 렌즈 광학 (`Notch 3~4`):** `Laowa 24mm f/14 2x Macro Probe` 프로브 매크로 렌즈의 광학 특성(근접 광각 원근감 + 얕은 물리 피사계 심도와 부드러운 보케)을 `UCineCameraComponent` 물리 센서·초점거리·조리개로 재현한다.
   - **물리 재질 상수:**
     - 순수 물(`MM_Terra_WaterDroplet`): `IOR 1.333`
     - 방해석 결정(`MM_Terra_CalciteCrystal`): 복굴절 평균 `IOR 1.486 ~ 1.658`
     - 곤충 키틴 외골격(`MM_Terra_ChitinIridescent`): 다층 키틴질 박막 간섭(Iridescence / Specular Profile)
     - 식물 잎(`MM_Terra_BotanicalSSS`): 엽록소 역광 투과(Subsurface Scattering) + 표면 수막 코팅 + 탄성 Pivot/WPO 반응
     - 발광 애주름버섯 `Mycena chlorophos`(`MM_Terra_BiolumFungi`): `520~530nm` 청록색 루시페린 자연 발광(동굴 Lumen 간접광원)
     - 암석·변위(`MM_Terra_LithicDisp`): `16-bit _H` 기반 Nanite 변위 슬랩
3. **데이터 단일 정본 (Single Source of Truth):**
   - 원격 릴리스(`latest-specimens`)에서 내려받은 `specimen_manifest.json`(`v2.2.0` 스키마 + `v2.3.0` 게임플레이 확장 기본값 하위 호환)을 단일 정본으로 삼는다.

---

## 3. 원격 실스캔 에셋 파이프라인 규칙 (`Tools/UE5/ue5_remote_pull.py` — 기본 `4K` 무감축 직반입 모드)
- 에이전트가 임의의 더미 도형(Cube/Sphere 조합)이나 웹용 `1K`·로우폴리 감축본으로 자연물 환경을 구성하는 것을 금지한다.
- **기본 동작(`4K_UNDECIMATED_DIRECT`):** `Tools/UE5/ue5_remote_pull.py` 실행 시 기본적으로 아래 두 소스를 OS 임시 폴더(`tempfile.TemporaryDirectory()`)에 병렬 스트리밍해 `/Game/TerraScale/Specimens/`에 무손실 반입한 뒤 임시 파일을 즉시 삭제한다:
  1. `adamatia-labs/terra-scale-modelling`의 `latest-specimens` 릴리스: 정본 `specimen_manifest.json`, 박물관·Micro-CT 동물/광물 스캔(`CR_01~16`, `MN_01~04`, `FG_01` 및 `1:1 cm` 소켓), `16-bit` 수계 보정 GIS 하이트맵(`heightmap_hydro_16bit.png`).
  2. **Poly Haven `4K` 무감축 원천 포토그래메트리 직반입 (`https://api.polyhaven.com`):** 식생·암석(`FL_01~05`, `RK_01~02`)의 웹용 `1K` 감축본을 원본 무감축 하이폴리 메쉬(`41K ~ 4.65M tris`) + `4K` DirectX 노멀(`nor_dx_4k`) + **`4K` 비-VT 상주 원본 PNG 알파 컷아웃(`alpha_4k.png`)** + `16-bit` 변위맵(`disp_4k.png`)으로 자동 승격하고, **수관 교목(`TR_01` 신갈나무 `tree_small_02`, `TR_02` 적송 `398K tris`) · 노출 뿌리 아치(`TR_03` `225K tris`) · 고사목 통나무(`TR_04` `155K tris`) · 관목(`FL_06`) · 암벽(`RK_03`)** 및 **3대 바이옴 지면 전용 `4K` 심리스 PBR Surface(`forrest_ground_01`, `mossy_rock`, `brown_mud_leaves_01` + `16-bit` Nanite 지면 변위맵)**를 기본 세트로 반입·도감 바인딩한다.
- `Saved/RemotePullLedger.json`의 SHA-256 해시 및 `qualityTier` 원장으로 변경·누락 에셋만 증분 동기화하며, 런타임 `USpecimenRegistrySubsystem`이 즉시 읽을 수 있는 정본 매니페스트 스냅샷(`specimen_manifest.terramanifest`)을 동기화한다.
- **단위 중복 변환 엄금 (`×100` 금지):**
  - `.glb` 메쉬 버텍스는 미터(`m`) 단위이므로 UE Interchange 반입 시 자동 `×100(cm)` 변환된다.
  - 반면 매니페스트의 `outputs.socketsCm`(`ue5ZUpCentimeters`) 좌표는 **이미 센티미터(`1 UU = 1 cm`) 단위**이므로 `UStaticMeshSocket::RelativeLocation` 생성 시 절대 `100`을 중복해서 곱하지 않고 `1:1` 그대로 `FVector`에 대입한다.

---

## 4. 코어 게임플레이 루프 및 `WS_01` 수직 단면 기준 (`Small Earth v2.3`)
1. **구면 중력 & 4단계 지상 스케일 + 성층권 궤도 뷰:**
   - 행성 중심 `(0, 0, 0)`, 해수면 반지름 `R = 10,000.0 m`(`1,000,000 cm`) 구심 중력(`UTerraGravityMovementComponent::SetGravityDirection`) 및 쿼터니언 동적 업벡터 정렬, 미시 이동 시 LWC 64-bit 로컬 기준점(`LocalMicroReferenceOriginCm`) 앵커링(`SetNewWorldOrigin` 미사용으로 `GPUScene` 광원 충돌 원천 차단) 지원.
   - `Alt + 휠` 및 숫자키 `1~4` / 넘패드 `1~4` (`0.45초` 발바닥 지면 고정 연속 눈높이 스냅 보간) 지상 4단계 눈높이(`UTerraScaleManager`):
     - `Notch 1`: `1.70 m` (`S = 1.000000`, `X` 키 직행, 인간 거시 탐험)
     - `Notch 2`: `18.0 cm` (`S = 0.105882`, 소동물·수풀·나비·수련)
     - `Notch 3`: `3.5 cm` (`S = 0.020588`, 청개구리·발광 버섯·방해석·석영 결정 클러스터)
     - `Notch 4`: `7.0 mm` (`S = 0.004118`, `Z` 키 직행, 왕개미·딱정벌레·솔이끼·`5~8 mm` 물방울, 360도 표면 법선 접착 보행)
   - `M` 키: 캐릭터 스케일 변경 없이 고도 `+15,000 m` 성층권 지구본 궤도 카메라 전환(지하 동굴 내부에서는 상부 지각 단면 디졸브 투시).
   - 웨버 수(`We = \rho v^2 d / \sigma`) 기반 `5~8 mm` 물방울 표면장력 물리: `Notch 4`에서 일반 접촉(`We < 10`) 시 탄성 반발(`e = 0.65`), `Shift` 가속 다이빙(`We >= 50`) 시 내부 굴절 액체 공간(`IOR 1.333`) 진입.
2. **비전투 생존(`SuitIntegrityHP`), 거인화 치트키 차단(`EC-01`) & 광학 뷰파인더 스캔:**
   - 직접 공격 무기 없음. `UTerraSurvivalComponent`가 슈트 내구도(`SuitIntegrityHP`)와 7대 생체 모방 슈트 슬롯(표면장력 탄성 실드, 광학 위장, 페로몬 미끼, 습윤 점착, 수상 부력, 생체 발광, 인분 활강익)을 관리한다.
   - 상위 노치 확대 시도 시 목표 캡슐 `SphereSweep` 사전 검사로 천장 차폐 미시 던전(수피 틈, 솔이끼 수관, 방해석 균열) 내부 확대를 관통 `0.0 m`에서 물리 차단하며, 적대 생물 교전·피격 직후/차징 중 피격 시 확대를 즉시 취소한다. HP `0` 도달 시 건면(Tun) 비상 캡슐 귀환을 발동한다.
   - 평상시 Zero-HUD(화면 점유율 0%)를 유지하며, 우클릭 시 단일 중앙 초점 링과 물리 DoF가 켜지고 우클릭+휠 `1.0x ~ 2.5x` 무단계 광학 줌, 우클릭+휠 클릭 수동 초점면 전환(Manual Rack Focus), `1.0초` 정지 응시 다큐 자막 및 기기록 정적 표본 침묵 필터가 작동한다(`USpecimenRegistrySubsystem` O(1) `Mesh -> SpecimenID` 역추적 + `UTerraSpecimenFocusSubsystem`).
3. **문명식 연구 테크 트리(`UTerraTechTreeSubsystem`) & 거점 비바리움(`UTerraVivariumSubsystem`):**
   - 좌클릭(`1.2초` 포커스 스캔) 완료 시 정적 표본 최초 1회 소량 보상(무한 파밍 차단), 위험 생물 근접·심층 표본 고밀도 보상, 종간 공생·특수 거동 포착 시 **유레카(Eureka)** 대량 에너지 및 연구 가속을 지급한다.
   - `Locked -> Unlocked -> EurekaBoosted -> Researched` 상태 머신과 분리된 **바이옴 탐사록(`30% / 60% / 100%` 영구 내실 보상)** 리스너를 제공한다.
   - 거점 볼륨 내 `B` 키로 에너지를 소비해 기능성 설비(이슬 회복 포드, 방해석 에너지 응축기, 미소 기후 코어, 파노라마 돔)를 배치하고 해금 생물을 복원·방사한다.
   - 모든 생물 액터는 `ITerraCreatureRoleInterface`를 통해 1차 거점 정주·자동 에너지 순환(`ECreatureRole::Sanctuary`)과 2차 확장 예약 인터페이스(`ECreatureRole::Companion`, `ECreatureRole::Mount`)를 분리 유지하며, 모든 진행 상태는 `v2.3.0-SmallEarth-TechVivarium` JSON 스키마로 직렬화된다.

---

## 5. 빌드 및 헤드리스 검증 명령 규약 (macOS)
- **에디터 C++20 빌드:**
  ```bash
  "/Users/Shared/Epic Games/UE_5.9/Engine/Build/BatchFiles/Mac/Build.sh" terrascaleEditor Mac Development -Project="/Users/adamatia123/Documents/Unreal Projects/terrascale/terrascale.uproject" -WaitMutex
  ```
- **원격 실스캔 에셋 헤드리스 반입:**
  ```bash
  "/Users/Shared/Epic Games/UE_5.9/Engine/Binaries/Mac/UnrealEditor-Cmd" "/Users/adamatia123/Documents/Unreal Projects/terrascale/terrascale.uproject" -run=pythonscript -script="/Users/adamatia123/Documents/Unreal Projects/terrascale/Tools/UE5/ue5_remote_pull.py" -unattended -nop4 -nosplash
  ```
- **헤드리스 자동화 검증 스위트 실행:**
  ```bash
  "/Users/Shared/Epic Games/UE_5.9/Engine/Binaries/Mac/UnrealEditor-Cmd" "/Users/adamatia123/Documents/Unreal Projects/terrascale/terrascale.uproject" -ExecCmds="Automation RunTests TerraScale; Quit" -unattended -nop4 -nosplash -NullRHI
  ```

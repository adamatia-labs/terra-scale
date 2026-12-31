# TERRA SCALE (Small Earth v2.4 — Default 4K Ground-Truth Edition)

**1st-Person Seamless Multi-Scale Ecology Scan Survival, Civilization Tech Tree & Base Vivarium Sandbox**  
*Engine: Unreal Engine 5.9 (macOS Apple Silicon Metal SM6 + Windows 11 MSVC DX12 SM6 Cross-Platform)*

---

## 핵심 아키텍처 (Stateless Git + Default 4K Un-Decimated Photogrammetry Pull)
- 이 저장소에는 대용량 실스캔 바이너리(`Content/TerraScale/Specimens/`)를 직접 커밋하지 않습니다(`max tracked file < 2 MB`).
- 새 PC(Windows 데스크탑 또는 MacBook)에서 클론한 뒤 아래 **부트스트랩 스크립트 1줄**만 실행하면 **기본값(`4K_UNDECIMATED_DIRECT`)**으로 최고 화질 에셋과 월드가 자동 세팅됩니다:
  1. C++20 에디터 모듈(`terrascaleEditor`) 자동 빌드
  2. **23종 무감축 `4K` 실스캔 표본 + 수관 교목 + 3종 지면 전용 `4K` 16-bit PBR Surface** 자동 증분 스트리밍 반입:
     - `adamatia-labs/terra-scale-modelling` (`latest-specimens`): 정본 `specimen_manifest.json`, 박물관·Micro-CT 동물/광물 스캔(`CR_01~16`, `MN_01~04`, `FG_01` 및 `1:1 cm` 소켓), `16-bit` 수계 보정 GIS DEM 하이트맵
     - Poly Haven REST 직반입 (`4K_UNDECIMATED_CENTERED_V24`): 무감축 원본 하이폴리 식생·암석(`41K ~ 4.65M tris`), 수관 교목(`TR_01` 신갈나무 `tree_small_02`, `TR_02` 적송, `TR_03` 뿌리 아치, `TR_04` 이끼 고사목, `FL_06` 관목, `RK_03` 카르스트 절벽), Unreal 전용 `4K` DirectX 노멀(`nor_dx_4k`), **`4K` 상주 PNG 알파 컷아웃(`alpha_4k.png` + Nanite `PreserveArea`)**, 그리고 지면 Nanite 테셀레이션용 **3대 바이옴 `4K` 심리스 PBR Surface + `16-bit` 변위맵(`forrest_ground_01`, `mossy_rock`, `brown_mud_leaves_01`)**
  3. 7종 물리 기반 마스터 Substrate 머티리얼(`MM_Terra_*`), `16-bit` Nanite 테셀레이션이 적용된 연속 구면 GIS 지형(`SM_WS01_SphericalTerrainCrust`)·굴절 수면(`SM_WS01_WetlandWaterSurface`), 볼류메트릭 포그(`ExponentialHeightFog`) 수관 채광이 결합된 `L_WS01_VerticalSlice` · `L_Dev_Sandbox` 맵 구성
  4. 6대 헤드리스 자동화 게이트(`TerraScale.Gate1 ~ Gate4`, `Gate4b`, `Gate5`) 검증 및 `Saved/Reports/WS01_Verification_Report.md` 생성까지 한 번에 완료됩니다.

---

## 새 PC에서 클론 후 원클릭 빌드 & 세팅

### 1) Windows 11 (Visual Studio 2022 + UE 5.9 DX12)
```powershell
git clone https://github.com/adamatia-labs/terra-scale.git
cd terra-scale

# 에디터 빌드 + 23종 4K 무감축 실스캔/수관 교목/지면 PBR 반입 + Substrate 바인딩 + 6대 게이트 검증
.\Tools\bootstrap_win.ps1

# (선택) 단독 실행용 Game 타깃(WITH_EDITOR=0)까지 함께 빌드할 때
.\Tools\bootstrap_win.ps1 -WithGame
```
> UE 5.9가 기본 경로(`C:\Program Files\Epic Games\UE_5.9` 또는 Epic Games Launcher 레지스트리)가 아닌 커스텀 경로에 설치되어 있다면 `$env:UE_ROOT = "D:\Custom\UE_5.9"` 지정 후 실행하세요.

### 2) macOS (Apple Silicon + Xcode + UE 5.9 Metal SM6)
> **주의:** macOS에서 단독 `.app` 코드서명(`codesign`)까지 수행하려면 iCloud Drive가 확장 속성을 붙이는 `~/Documents`나 `~/Desktop` 대신 `~/dev/terra-scale` 등 일반 로컬 디렉터리에 클론하는 것을 권장합니다.

```bash
git clone https://github.com/adamatia-labs/terra-scale.git ~/dev/terra-scale
cd ~/dev/terra-scale

# 에디터 빌드 + 23종 4K 무감축 실스캔/수관 교목/지면 PBR 반입 + Substrate 바인딩 + 6대 게이트 검증
./Tools/bootstrap_mac.sh

# (선택) 단독 실행용 Game 타깃(WITH_EDITOR=0)까지 함께 빌드할 때
./Tools/bootstrap_mac.sh --with-game
```

---

## 주요 조작키 (마우스 및 맥북 트랙패드 동시 지원)
- **`W / A / S / D` + `마우스 이동` + `Space`**: 구면 행성(`R = 10 km`) 표면 이동·시선 회전·점프
- **`Alt + 마우스 휠` 또는 숫자키 `1 / 2 / 3 / 4` (넘패드 `1~4` 포함)**: 발바닥 지면 고정 기반 지상 4단계 눈높이·스케일 연속 전환 (`1: 1.7m` ↔ `2: 18cm` ↔ `3: 3.5cm` ↔ `4: 7mm`)
- **`X` / `Z`**: `Notch 1 (1.7m)` 직행 / `Notch 4 (7mm, 360도 표면 법선 접착 보행)` 직행
- **`M`**: 캐릭터 스케일 유지 상태 `+15 km` 성층권 구면 지구본 뷰 (지하 카르스트 동굴 내 상부 지각 투시)
- **`우클릭 (유지)` 또는 `V` (토글)**: 단일 중앙 초점 링 + `Laowa 24mm f/14` 물리 DoF (`우클릭 + 휠` 또는 `[` / `]`: `1.0x~2.5x` 광학 줌, `우클릭 + 휠클릭` 또는 `R`: 수동 초점면 전환 Rack Focus)
- **`좌클릭 (1.2초 유지)`**: 정밀 광학 스캔 및 차등 생태 에너지·유레카 정산
- **`Shift` (달리기 / Notch 4 물방울 접촉 시)**: 일반 이동 시 가속 이동, `Notch 4`에서 `5~8mm` 물방울 접촉 시 웨버 수($\mathrm{We} \ge 50$) 표면장력 돌파 및 `IOR 1.333` 물방울 내부 굴절 진입 (미입력 일반 접촉 시 $e = 0.65$ 탄성 바운스)
- **`H`**: 하단 한 줄 조작키 가이드 바 표시/숨김 토글
- **`Tab` + `E`**: 3탭 지식 오버레이(문명식 테크 트리 · 성좌도 도감 · 바이옴 탐사록) 열기/전환 및 해금된 테크 연구·슈트 모듈 자동 장착
- **`B` + `[` / `]` + `E` / `G`**: 거점 비바리움 설비 선택·3D 실물 건설(`E`) 및 발견 생물 복원 방사(`G`)
- **`F9` 또는 콘솔 `terra.Quality Cine` / `terra.Quality Dev`**: 원본 `.uasset` 훼손 없는 마스터 다큐 화질 ↔ 개발용 경량 뷰포트 즉시 전환

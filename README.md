# TERRA SCALE (Small Earth v2.3)

**1st-Person Seamless Multi-Scale Ecology Scan Survival, Civilization Tech Tree & Base Vivarium Sandbox**  
*Engine: Unreal Engine 5.9 (macOS Apple Silicon Metal SM6 + Windows 11 MSVC DX12 SM6 Cross-Platform)*

---

## 핵심 아키텍처 (Stateless Git + Remote Real-Scan Pull)
- 이 저장소에는 대용량 실스캔 바이너리(`Content/TerraScale/Specimens/`)를 직접 커밋하지 않습니다.
- 새 PC(Windows 데스크탑 또는 MacBook)에서 클론한 뒤 아래 **부트스트랩 스크립트 1줄**만 실행하면:
  1. C++20 에디터 모듈(`terrascaleEditor`) 자동 빌드
  2. `adamatia-labs/terra-scale-modelling`의 `latest-specimens` 릴리스에서 **17종 실스캔 에셋(4K~8K SVT + 16-bit 변위맵 + 무손실 Nanite + 1:1 cm 소켓) 및 16-bit GIS 수계 보정 하이트맵** 증분 스트리밍 반입 (`Content/TerraScale/Specimens/` 및 패키징용 `Content/TerraScale/Data/specimen_manifest.terramanifest` 자동 동기화)
  3. 7종 물리 기반 마스터 Substrate 머티리얼(`MM_Terra_*`), 연속 구면 GIS 지형(`SM_WS01_SphericalTerrainCrust`)·굴절 수면(`SM_WS01_WetlandWaterSurface`) 생성 및 2,392개 실스캔 인스턴스가 배치된 `L_WS01_VerticalSlice` · `L_Dev_Sandbox` 맵 구성
  4. 5대 헤드리스 자동화 게이트(`TerraScale.Gate1 ~ Gate5`) 검증 및 `Saved/Reports/WS01_Verification_Report.md` 생성까지 한 번에 완료됩니다.

---

## 새 PC에서 클론 후 원클릭 빌드 & 세팅

### 1) Windows 11 (Visual Studio 2022 + UE 5.9 DX12)
```powershell
git clone https://github.com/adamatia-labs/terra-scale.git
cd terra-scale

# 에디터 빌드 + 17종 실스캔 에셋 반입 + Substrate 바인딩 + 5대 게이트 검증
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

# 에디터 빌드 + 17종 실스캔 에셋 반입 + Substrate 바인딩 + 5대 게이트 검증
./Tools/bootstrap_mac.sh

# (선택) 단독 실행용 Game 타깃(WITH_EDITOR=0)까지 함께 빌드할 때
./Tools/bootstrap_mac.sh --with-game
```

---

## 주요 조작키 (마우스 및 맥북 트랙패드 동시 지원)
- **`W / A / S / D` + `마우스 이동` + `Space`**: 구면 행성(`R = 10 km`) 표면 이동·시선 회전·점프
- **`Alt + 마우스 휠` 또는 숫자키 `1 / 2 / 3 / 4`**: 지상 4단계 스케일 전환 (`1: 1.7m` ↔ `2: 18cm` ↔ `3: 3.5cm` ↔ `4: 7mm`)
- **`X` / `Z`**: `Notch 1 (1.7m)` 직행 / `Notch 4 (7mm, 360도 표면 법선 접착 보행)` 직행
- **`M`**: 캐릭터 스케일 유지 상태 `+15 km` 성층권 구면 지구본 뷰 (지하 카르스트 동굴 내 상부 지각 투시)
- **`우클릭 (유지)` 또는 `V` (토글)**: 단일 중앙 초점 링 + `Laowa 24mm f/14` 물리 DoF (`우클릭 + 휠` 또는 `[` / `]`: `1.0x~2.5x` 광학 줌, `우클릭 + 휠클릭` 또는 `R`: 수동 초점면 전환 Rack Focus)
- **`좌클릭 (1.2초 유지)`**: 정밀 광학 스캔 및 차등 생태 에너지·유레카 정산
- **`Shift` (Notch 4 물방울 접촉 시)**: 웨버 수($\mathrm{We} \ge 50$) 표면장력 돌파 및 `IOR 1.333` 물방울 내부 굴절 진입 (미입력 일반 접촉 시 $e = 0.65$ 탄성 바운스)
- **`Tab` + `E`**: 3탭 지식 오버레이(문명식 테크 트리 · 성좌도 도감 · 바이옴 탐사록) 열기/전환 및 해금된 테크 연구·슈트 모듈 자동 장착
- **`B` + `[` / `]` + `E` / `G`**: 거점 비바리움 설비 선택·3D 실물 건설(`E`) 및 발견 생물 복원 방사(`G`)
- **`F9` 또는 콘솔 `terra.Quality Cine` / `terra.Quality Dev`**: 원본 `.uasset` 훼손 없는 마스터 다큐 화질 ↔ 개발용 경량 뷰포트 즉시 전환

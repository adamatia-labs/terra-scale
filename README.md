# TERRA SCALE (Small Earth v2.3)

**1st-Person Seamless Multi-Scale Ecology Scan Survival, Civilization Tech Tree & Base Vivarium Sandbox**  
*Engine: Unreal Engine 5.9 (macOS Apple Silicon Metal SM6 + Windows 11 MSVC DX12 SM6 Cross-Platform)*

---

## 핵심 아키텍처 (Stateless Git + Remote Real-Scan Pull)
- 이 저장소에는 대용량 실스캔 바이너리(`Content/TerraScale/Specimens/`)를 직접 커밋하지 않습니다.
- 새 PC(Windows 데스크탑 또는 MacBook)에서 클론한 뒤 아래 **부트스트랩 스크립트 1줄**만 실행하면:
  1. C++20 에디터 모듈(`terrascaleEditor`) 자동 빌드
  2. `adamatia-labs/terra-scale-modelling`의 `latest-specimens` 릴리스에서 **17종 실스캔 에셋(4K~8K SVT + 16-bit 변위맵 + 무손실 Nanite + 1:1 cm 소켓)** 증분 스트리밍 반입 (`Content/TerraScale/Specimens/` 및 패키징용 `Content/TerraScale/Data/specimen_manifest.json` 자동 동기화)
  3. 6종 물리 기반 마스터 Substrate 머티리얼(`MM_Terra_*`) 및 표본 인스턴스(`MI_*`) 바인딩, `L_WS01_VerticalSlice` · `L_Dev_Sandbox` 맵 검증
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

## 주요 단축키 및 런타임 검증 명령
- **`Alt + 마우스 휠`**: 지상 4단계 스케일 전환 (`Notch 1: 1.7m` ↔ `Notch 2: 18cm` ↔ `Notch 3: 3.5cm` ↔ `Notch 4: 7mm`)
- **`X` / `Z`**: `Notch 1 (1.7m)` 직행 / `Notch 4 (7mm, 360도 표면 법선 접착 보행)` 직행
- **`M`**: 캐릭터 스케일 유지 상태 `+15 km` 성층권 구면 지구본 뷰 (지하 카르스트 동굴 내 상부 지각 투시)
- **`우클릭 (유지)`**: 단일 중앙 초점 링 + `Laowa 24mm f/14` 물리 DoF (`우클릭 + 휠`: `1.0x~2.5x` 광학 줌, `우클릭 + 휠클릭`: 수동 초점면 전환 Rack Focus)
- **`좌클릭 (1.2초 유지)`**: 정밀 광학 스캔 및 차등 생태 에너지·유레카 정산
- **`Shift` (Notch 4 물방울 접촉 시)**: 웨버 수($\mathrm{We} \ge 50$) 표면장력 돌파 및 `IOR 1.333` 물방울 내부 굴절 진입 (미입력 일반 접촉 시 $e = 0.65$ 탄성 바운스)
- **`Tab` / `B`**: 3탭 지식 오버레이(문명식 테크 트리 · 성좌도 도감 · 바이옴 탐사록) / 거점 비바리움 설비·복원 생물 배치
- **`F9` 또는 콘솔 `terra.Quality Cine` / `terra.Quality Dev`**: 원본 `.uasset` 훼손 없는 마스터 다큐 화질 ↔ 개발용 경량 뷰포트 즉시 전환

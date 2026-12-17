# Sponza 렌더링 개선 및 샘플 통합 계획

> **상태: 첫 번째 목표 구현 완료.** [기본 Sponza 구현과 검증 결과](base-sponza.md)가 현재 동작의 기준이다. 아래 주제별 설계안에는 후속 후보도 포함한다. 빌드 및 조작은 [프로젝트 README](../README.md)를 참고한다.

먼저 **촛불·Flood·Explosion을 모두 끈 상태에서** Sponza의 재질과 조명을 개선한다. 이후 같은 HDR 색상과 깊이 버퍼를 활용해 세 효과를 독립적으로 제어한다. 원본 에셋을 하나의 glTF로 합치거나 수정하지 않는다.

## 문서 지도

| 읽고 싶은 내용 | 문서 |
|---|---|
| 무엇부터 만들고 어떻게 검증할까? | [단계별 로드맵](roadmap.md) |
| 기존 Forward 렌더러를 어떻게 확장할까? | [렌더링 구조와 패스](rendering/architecture.md) |
| 돌벽·바닥·금속의 재질을 어떻게 살릴까? | [PBR과 텍스처](rendering/materials.md) |
| 중정과 회랑의 밝기 차이를 어떻게 표현할까? | [조명·그림자·간접광](rendering/lighting.md) |
| 촛불을 숨기고 효과를 재생하는 방법은? | [UI와 재생 규칙](ui.md) |
| 8 GB GPU에서 무엇을 측정하고 줄여야 할까? | [성능과 메모리 예산](performance.md) |
| 1만 개 광원과 거대한 메시를 어떻게 처리할까? | [Candles](effects/candles.md) |
| 토폴로지가 바뀌는 물을 어떻게 재생할까? | [Flood](effects/flood.md) |
| 건물 뒤의 연기와 불꽃을 어떻게 가릴까? | [Explosion](effects/explosion.md) |

## 비교 기준

[실행 프리셋](../scripts/view-sponza.sh)의 본체·커튼·아이비·사이프러스 두 그루를 유지한다. 지상 `PhysCamera001`과 상층 `PhysCamera002`에서 해상도, 카메라, 조명 설정과 노출을 기록하고 비교한다. 새 효과를 껐을 때 이 구도로 돌아와야 한다.

| `samples/sponza_samples/` 하위 패키지 | 로컬 디스크 사용량(약) | 역할 |
|---|---:|---|
| `main_sponza` | 6.3 GB | 건물과 기준 카메라 |
| `pkg_a_curtains` | 1.5 GB | 커튼 |
| `pkg_b_ivy` | 5.7 GB | 아이비 |
| `pkg_c_trees` | 3.5 GB | 사이프러스, 잎은 알파 마스크 근사 |
| `pkg_d_10k_candles` | 9.3 GB | 선택형 메시와 광원 |
| `pkg_f_flood` | 5.5 GB | 선택형 Alembic 물 시퀀스 |
| `pkg_g_explosion` | 12 GB | 선택형 VDB 두 시퀀스 |

패키지 용량은 여러 소스 포맷을 포함한 디스크 사용량이며 GPU 메모리 요구량이 아니다. 전처리 결과는 별도 캐시에 두고 일반 glTF 뷰어가 Sponza 전용 에셋에 의존하지 않도록 한다. 재배포·출판 시 각 패키지의 `credits_license.txt`를 확인한다.

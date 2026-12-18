# 04 · 모델 종류별 제어

[통합 작업](README.md) · [씬 설치](../sponza.md) · [비교 실험](05-benchmark.md)

## 제어 단위

`src/scene.cpp`의 `registerModels()`는 `ModelRegistry`에 그룹별 상태와 배치별 월드 경계를 등록한다. 하나의 배치(레이어)가 가진 모든 Mesh Node·Primitive와 같은 종류의 모든 배치가 하나의 Show 및 Polygon/Gaussian 상태를 참조한다. 원본 메시·텍스처·Gaussian 버퍼를 공유하되 Transform, 프러스텀 검사와 거리 LOD는 공유하지 않는다.

| 범위 | 그룹 ID | 배치 수 |
|---|---|---:|
| Environment | `building`, `curtains`, `ivy`, `cypress` | 1, 1, 1, 2 |
| Test Models | `brass`, `camera`, `crate`, `bermuda`, `cake`, `medium-grass` | 각각 10 |
| Test Models | `cart`, `statue`, `island-tree`, `television`, `chair`, `cliff` | 각각 6 |

ID는 배치 순서가 아니라 [TSV](../../scripts/sponza-assets.tsv)와 [실행 스크립트](../../scripts/view-sponza.sh)에서 정한다. 예전 `layer:nodeGroup` 번호는 사용하지 않는다. 일반 glTF에서 `--model ID NAME`은 직전 애드온을 테스트 그룹으로, `--environment ID NAME`은 베이스 또는 직전 애드온을 환경으로 등록한다. 태그가 없는 씬과 애드온은 환경으로 취급한다.

## F1 → Scene Objects

- 섹션별 Show All / Hide All 및 Polygon / Gaussian은 다른 섹션에 영향을 주지 않는다. 숨겨도 모드는 보존한다.
- Focus는 월드 원점에서 가장 가까운 해당 종류의 대표 배치로 이동한다. Solo는 해당 종류만 남기고 나머지 테스트 모델만 숨긴다. 환경 가시성은 유지한다.
- Restore는 여러 번 Solo를 바꿔도 처음 Solo 직전의 가시성을 복원한다. 바꾼 렌더링 모드는 유지한다. Reset Defaults는 전부 표시·Polygon으로 되돌리고 시작 카메라를 복원한다.
- `--hide`, `--gaussian` 대상은 그룹 ID 또는 `tests`, `environment`, `all`이다. `--focus`, `--solo`에는 한 그룹 ID를 준다.

```sh
scripts/view-sponza.sh --focus camera --gaussian camera --hide bermuda
scripts/view-sponza.sh --solo chair --hide environment --gaussian chair
scripts/view-sponza.sh --gaussian tests
scripts/view-sponza.sh --gaussian environment
```

## 출력 검증

`--sweep DIR`은 환경을 숨기고 12개 테스트 그룹을 순회한다. 모든 배치의 합산 경계를 카메라에 넣고 최대 네 방향에서 전면 Gaussian 마스크를 확인한다. 일반 glTF에 테스트 모델이 없는 경우에는 메시가 있는 환경 그룹을 검사한다.

`coverage.csv`와 `<ID>.bmp`를 저장한다. 기대 draw 전부를 Gaussian으로 제출하고 메인 Polygon 삼각형이 0이며 픽셀이 있을 때만 `ok`다. 누락 시 `missing_draws` 또는 `no_pixels`를 기록하고 비정상 종료한다. 그룹 단위 출력 확인이지 가려진 각 배치의 모든 픽셀이나 화질 동등성을 검증한 것은 아니다.

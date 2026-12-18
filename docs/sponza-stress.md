# Sponza 1층 스트레스 프리셋

[목차](README.md) · [기본 Sponza](base-sponza.md) · [공통 측정 방법](performance.md#공통-측정-방법)

기본 Sponza에 소품·식생을 추가해 draw·삼각형·텍스처 부하를 비교한다. [에셋 목록](../scripts/sponza-stress-assets.tsv)에서 소품·식생 ZIP을 골라 `samples/sponza_samples/stress_assets/<id>/`에 푼다. glTF와 버퍼·이미지의 상대 경로를 유지하고, 재배포 전 출처의 이용 조건을 확인한다.

- `repeat-24`, `repeat-64`, `repeat-96`: 동일한 상자를 공유해 배치 수에 따른 비용을 비교한다.
- `mixed-24`, `mixed-64`, `mixed-96`: 소품·식생 12종을 섞는다. 기본값은 `mixed-96`이다.

```sh
export GLTF_VIEWER="$PWD/build-release/gltf_viewer"
./scripts/view-sponza-stress.sh mixed-64 --camera PhysCamera003
```

## 비교 기록

같은 `--benchmark --camera PhysCamera001 --preset Daylight --size 1280x720` 옵션을 기본 스크립트와 스트레스 스크립트에 전달한다. 아래는 RTX 4060, Release, 2K 텍스처 제한, 기본 Sponza KTX2 캐시를 사용한 프리셋별 1회 결과다.

| 프리셋 | GPU 중앙값 / p99 (ms) | 제출 draw | 제출 삼각형 | 맵 (MiB) |
|---|---:|---:|---:|---:|
| 기본 | 5.29 / 6.02 | 305 | 13,517,099 | 464 |
| `repeat-96` | 6.33 / 7.83 | 397 | 15,517,179 | 528 |
| `mixed-24` | 6.37 / 7.80 | 385 | 16,306,080 | 1,616 |
| `mixed-64` | 7.12 / 8.53 | 540 | 18,146,713 | 1,616 |
| `mixed-96` | 8.64 / 8.85 | 676 | 22,268,344 | 1,616 |

제출량은 마지막 메인 패스, 맵 크기는 GPU에 업로드한 데이터 기준이다. `mixed-*`는 같은 모델을 공유하므로 배치 수가 늘어도 맵 용량은 같다. `mixed-96`은 Debug 동기화 검증에서도 5프레임을 확인했다.
